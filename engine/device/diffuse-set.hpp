// SPDX-License-Identifier: MIT
#pragma once
// Which draws live light sees when a scene has more than Quality::diffuseDraws of them. Large ones near the camera
// come first, and a light keeps the walls around it or stays dark. See docs/indirect-light.md.
#include "diffuse-mesh.hpp"

#include <bit>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace engine::gpu::detail {
struct DiffuseCandidate {
    unsigned draw = 0;
    bool blocks = true; // Light does not pass it. False for glass, and for a character, which probes do not see.
    bool bounces = true; // DrawStyle::bounces. Without it the draw is here to receive light.
    glm::vec3 low{0}, high{0};
    float glow = 0; // Brightness of its own light.
    DiffuseDetail detail{};
};

// The part of the sphere around `from` that a box fills, seen from its nearest point. Too much rather than too little.
inline float diffuseShare(const DiffuseCandidate& box, glm::vec3 from) {
    const auto size = box.high - box.low, middle = (box.high + box.low) * .5f - from;
    const auto gap = glm::clamp(from, box.low, box.high) - from;
    const float d2 = glm::dot(gap, gap), far2 = glm::dot(middle, middle);
    const glm::vec3 faces(size.y * size.z, size.z * size.x, size.x * size.y);
    if (d2 < 1e-4f || far2 < 1e-4f)
        return .5f;
    return std::min(.5f, glm::dot(glm::abs(middle), faces) / (std::sqrt(far2) * 12.5663706f * d2));
}

// The draws of one view. It keeps its choice while the camera and the scene stand still, and prefers what it had, so
// a slow camera does not make the light flicker.
class DiffuseSet {
  public:
    // What stands around a light: all within REACH that fills at least RING of the sphere around it. LEAK of the
    // sphere may be missing. Past REACH less than a hundredth of the light is left that falls on a wall one metre
    // from the lamp.
    static constexpr float REACH = 12, RING = .0002f, LEAK = .02f;
    static constexpr std::size_t LIGHTS = 32;
    static constexpr float STEP = 1.5f;   // Metres of travel before it chooses again.

    // Candidates come in the order of their draws. `lamps` are lights without a mesh, whose walls matter too.
    void choose(std::span<const DiffuseCandidate> all, std::span<const glm::vec3> lamps, glm::vec3 eye, std::size_t slots) {
        limited_ = all.size() > slots;
        if (!limited_) {
            taken_.resize(all.size());
            for (std::size_t i = 0; i < all.size(); ++i)
                taken_[i] = unsigned(i);
            order_ = taken_;
            dark_.assign(all.size(), 0);
            had_.clear();
            shone_.clear();
            state_ = 0;
            return;
        }
        const auto now = state(all, lamps, slots);
        if (now == state_ && glm::distance(eye, eye_) < STEP)
            return;
        state_ = now;
        eye_ = eye;
        pick(all, lamps, slots);
    }
    // Places in the candidates, in the order of their draws.
    [[nodiscard]] std::span<const unsigned> taken() const { return taken_; }
    // Places in taken(), what matters most first.
    [[nodiscard]] std::span<const unsigned> order() const { return order_; }
    // Whether the walls of this one did not fit. Its own light then stays out.
    [[nodiscard]] bool dark(std::size_t i) const { return dark_[i] != 0; }
    [[nodiscard]] bool limited() const { return limited_; }

    // Whether a light still has its walls when the blockers in `missing` have no triangles.
    [[nodiscard]] static bool walled(std::span<const DiffuseCandidate> missing, const DiffuseCandidate& light) {
        float open = 0;
        for (const auto& wall : missing)
            if (wall.blocks && wall.draw != light.draw)
                open += around(wall, (light.low + light.high) * .5f, reach(light));
        return open <= LEAK;
    }

  private:
    static float reach(const DiffuseCandidate& light) { return std::max(REACH, 2 * glm::distance(light.low, light.high)); }
    // The share that a draw fills around a light, or zero where it does not count.
    static float around(const DiffuseCandidate& c, glm::vec3 from, float reach) {
        // No box of this size fills enough of the view from so far away.
        const auto size = c.high - c.low, gap = glm::max(glm::max(c.low - from, from - c.high), glm::vec3(0));
        const float d2 = glm::dot(gap, gap);
        if (d2 > reach * reach || d2 * (12.5663706f * RING) > glm::dot(size, size))
            return 0;
        const float share = diffuseShare(c, from);
        return share >= RING ? share : 0;
    }
    static std::uint64_t state(std::span<const DiffuseCandidate> all, std::span<const glm::vec3> lamps, std::size_t slots) {
        std::uint64_t hash = 14695981039346656037ull ^ slots;
        const auto mix = [&hash](std::uint64_t word) { hash = (hash ^ word) * 1099511628211ull; };
        // Half a metre, so that a door that swings does not choose anew on every frame.
        const auto place = [&mix](glm::vec3 p) {
            const glm::ivec3 cell(glm::floor(glm::clamp(p, -1e8f, 1e8f) * 2.f));
            mix(std::uint64_t(std::uint32_t(cell.x)) << 32 | std::uint32_t(cell.y));
            mix(std::uint32_t(cell.z));
        };
        for (const auto& c : all) {
            mix(std::uint64_t(c.draw) << 32 | std::uint64_t(c.blocks) << 31 |
                std::uint32_t(c.glow > 0 ? int(std::floor(std::log2(c.glow))) + 1000 : 0));
            place(c.low);
            place(c.high);
        }
        for (const auto& lamp : lamps)
            place(lamp);
        return hash;
    }
    // Take what fills most of the view of a light. False if too much of it does not fit.
    bool surround(std::span<const DiffuseCandidate> all, glm::vec3 from, float within, unsigned self, std::size_t slots, bool partly) {
        ring_.clear();
        for (unsigned i = 0; i < all.size(); ++i)
            if (all[i].blocks && i != self)
                if (const float share = around(all[i], from, within); share > 0)
                    ring_.push_back({-share, i});
        std::ranges::sort(ring_);
        const auto before = marked_.size();
        // One that shone may lose a little more before it goes out.
        const float leak = self != NONE && std::ranges::binary_search(shone_, all[self].draw) ? 1.5f * LEAK : LEAK;
        float open = 0;
        for (const auto& [share, i] : ring_) {
            if (mark_[i])
                continue;
            if (marked_.size() + (self != NONE && !mark_[self]) < slots)
                take(i);
            else
                open -= share;
        }
        if (open <= leak || partly) {
            if (self != NONE && !mark_[self])
                take(self);
            return true;
        }
        while (marked_.size() > before) {
            mark_[marked_.back()] = 0;
            marked_.pop_back();
        }
        return false;
    }
    void take(unsigned i) {
        mark_[i] = 1;
        marked_.push_back(i);
    }
    void pick(std::span<const DiffuseCandidate> all, std::span<const glm::vec3> lamps, std::size_t slots) {
        const auto area = [](const DiffuseCandidate& c) {
            const auto s = c.high - c.low;
            return s.x * s.y + s.y * s.z + s.z * s.x;
        };
        const auto apart = [this](const DiffuseCandidate& c) {
            const auto gap = glm::clamp(eye_, c.low, c.high) - eye_;
            return glm::dot(gap, gap) + 1;
        };
        rank_.clear();
        lights_.clear();
        for (unsigned i = 0; i < all.size(); ++i) {
            const auto& c = all[i];
            const float had = std::ranges::binary_search(had_, c.draw) ? 1.3f : 1.f;
            rank_.push_back({-had * area(c) / apart(c), i});
            if (c.glow > 0)
                lights_.push_back({-had * c.glow * area(c) / apart(c), i});
        }
        std::ranges::partial_sort(rank_, rank_.begin() + std::ptrdiff_t(slots));
        rank_.resize(slots);
        const auto most = std::min(LIGHTS, lights_.size());
        std::ranges::partial_sort(lights_, lights_.begin() + std::ptrdiff_t(most));
        lights_.resize(most);

        mark_.assign(all.size(), 0);
        marked_.clear();
        const auto fill = [&](std::size_t upTo) {
            for (const auto& [score, i] : rank_) {
                if (marked_.size() >= upTo)
                    break;
                if (!mark_[i])
                    take(i);
            }
        };
        // A third for what stands around the camera, then the lights with their walls, then the rest.
        fill(slots / 3);
        for (const auto& lamp : lamps)
            surround(all, lamp, REACH, NONE, slots, true);
        lit_.assign(all.size(), 0);
        for (const auto& [score, i] : lights_)
            lit_[i] = surround(all, (all[i].low + all[i].high) * .5f, reach(all[i]), i, slots, false);
        fill(slots);

        taken_ = marked_;
        std::ranges::sort(taken_);
        order_.clear();
        for (const auto i : marked_)
            order_.push_back(unsigned(std::ranges::lower_bound(taken_, i) - taken_.begin()));
        dark_.clear();
        had_.clear();
        shone_.clear();
        for (const auto i : taken_) {
            dark_.push_back(all[i].glow > 0 && !lit_[i]);
            had_.push_back(all[i].draw);
            if (lit_[i])
                shone_.push_back(all[i].draw);
        }
    }
    static constexpr unsigned NONE = UINT32_MAX;
    bool limited_ = false;
    std::uint64_t state_ = 0;
    glm::vec3 eye_{0};
    std::vector<unsigned> taken_, order_, marked_;
    std::vector<unsigned> had_, shone_; // Draws of the last choice, and those that gave light.
    std::vector<std::uint8_t> dark_, mark_, lit_;
    std::vector<std::pair<float, unsigned>> rank_, lights_, ring_;
};
} // namespace engine::gpu::detail
