// SPDX-License-Identifier: MIT
#pragma once
// The host depth kernels of shaders/occlusion.slang against the reference in occlusion.hpp and against rays
// through every sample. A wrong token, a caster and an empty depth must hide nothing.
#include "host.hpp"
#include "../../occlusion.hpp"
#include <cmath>
#include <cstdio>

namespace kernels {
namespace oc = raysynapse::gpu::visibility;

class HostDepth {
    static constexpr uint32_t width = 37, height = 23, count = 130; // Odd, so the last tiles are incomplete.
    static constexpr float focal = 40, nearest = .1f, farthest = 100;
    struct Wall {
        float left, top, right, bottom, z;
    };
    Host& host;
    Path output;
    uint32_t samples;
    unsigned reduce, query, depth, boxes, pyramid, flags, levels = 0;
    std::vector<float> picture;
    std::vector<oc::OcclusionBox> tested;
    oc::OcclusionParams params;

    static float reversed(float z) { return nearest * (farthest - z) / (z * (farthest - nearest)); }
    static std::array<float, 2> place(uint32_t x, uint32_t y, uint32_t s, uint32_t n) {
        constexpr float four[4][2]{{.375f, .125f}, {.875f, .375f}, {.125f, .625f}, {.625f, .875f}};
        return n == 1 ? std::array{x + .5f, y + .5f} : std::array{x + four[s][0], y + four[s][1]};
    }
    // The right wall covers its edge of the picture, where the last column of tiles is incomplete.
    void see(float shift) {
        const Wall walls[]{{3 + shift, 2, 19 + shift, 19, 6}, {20 + shift, 3, 30 + shift, 21, 14}, {31, 0, width, height, 4}};
        picture.assign(size_t(width) * height * samples, 0);
        for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = 0; x < width; ++x)
                for (uint32_t s = 0; s < samples; ++s) {
                    const auto [u, v] = place(x, y, s, samples);
                    for (const auto& w : walls)
                        if (u >= w.left && u < w.right && v >= w.top && v < w.bottom) {
                            auto& at = picture[(size_t(y) * width + x) * samples + s];
                            at = std::max(at, reversed(w.z));
                        }
                }
    }
    // Boxes around points of the picture at many depths, then cases that must stay visible.
    void place(uint32_t seed) {
        tested.clear();
        const auto next = [&](float low, float high) {
            seed = seed * 1664525u + 1013904223u;
            return low + (high - low) * float(seed >> 8) / 16777216.f;
        };
        while (tested.size() < count - 5) {
            const float z = next(3, 60), x = (next(1, width - 1) - params.guard[0]) / focal * z,
                        y = (params.guard[1] - next(1, height - 1)) / focal * z, r = next(.005f, .04f) * z;
            tested.push_back({{x - r, y - r, z - r}, {x + r, y + r, z + r}});
        }
        const float edge = (36.5f - params.guard[0]) / focal * 20;
        tested.push_back({{edge - .1f, -.1f, 20}, {edge + .1f, .1f, 21}});  // Behind the wall, in a tile that the picture covers in part.
        tested.push_back({{-1, -1, .05f}, {1, 1, 30}});                     // Through the near plane.
        tested.push_back({{-.1f, -.1f, 50}, {.1f, .1f, 200}});              // Beyond the far plane.
        tested.push_back({{-60, -.1f, 20}, {-59, .1f, 21}});                // Outside the picture.
        tested.push_back({{.1f, 0, 20}, {-.1f, .1f, 21}});                  // Not a box.
    }
    // Whether any sample sees the box before the depth that is there.
    [[nodiscard]] bool seen(const oc::OcclusionBox& box) const {
        for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = 0; x < width; ++x)
                for (uint32_t s = 0; s < samples; ++s) {
                    const auto [u, v] = place(x, y, s, samples);
                    const float ray[2]{(u - params.guard[0]) / focal, (params.guard[1] - v) / focal};
                    float in = box.minimum[2], out = box.maximum[2];
                    for (int i = 0; i < 2; ++i) {
                        if (ray[i] == 0) {
                            if (box.minimum[i] > 0 || box.maximum[i] < 0)
                                out = -1;
                            continue;
                        }
                        const float a = box.minimum[i] / ray[i], b = box.maximum[i] / ray[i];
                        in = std::max(in, std::min(a, b));
                        out = std::min(out, std::max(a, b));
                    }
                    if (in <= out && reversed(in) >= picture[(size_t(y) * width + x) * samples + s])
                        return true;
                }
        return false;
    }
    // One submission. Levels are made again only for new depth, the boxes are asked every time.
    std::vector<uint32_t> run(bool fresh, bool again = true) {
        host.begin();
        if (fresh) {
            host.write(depth, bytes(picture));
            host.write(pyramid, bytes(std::vector<float>(cells(), -1.f)));
            for (uint32_t level = 0; level < levels; ++level) {
                auto block = params;
                block.target[3] = level;
                const auto size = oc::occlusionLevel(params, level);
                host.dispatch(reduce, bytes(block), std::array{depth, pyramid}, {(size.width + 7) / 8, (size.height + 7) / 8, 1});
            }
            host.read(pyramid);
        }
        if (again) {
            host.write(boxes, bytes(tested));
            host.write(flags, bytes(std::vector<uint32_t>(count, 7)));
            host.dispatch(query, bytes(params), std::array{boxes, pyramid, flags}, {(count + 63) / 64, 1, 1});
        }
        host.read(flags);
        host.submit();
        return host.result<uint32_t>(flags);
    }
    [[nodiscard]] uint32_t cells() const { return oc::occlusionLevel(params, levels - 1).offset + 1; }
    // The kernels and the reference must agree in every level and for every box.
    uint32_t agree(const std::vector<uint32_t>& got, const oc::OcclusionPyramid& reference, bool fresh) const {
        if (fresh) {
            const auto made = host.result<float>(pyramid);
            require(made.size() == reference.data().size() && !std::memcmp(made.data(), reference.data().data(), made.size() * sizeof(float)),
                    "A level of the depth differs from the reference");
        }
        uint32_t hidden = 0;
        for (uint32_t i = 0; i < count; ++i) {
            require(got[i] == uint32_t(reference.occluded(params, tested[i])), "Box " + std::to_string(i) + " differs from the reference");
            require(!got[i] || !seen(tested[i]), "Box " + std::to_string(i) + " is hidden and seen");
            hidden += got[i];
        }
        return hidden;
    }
    void save(const std::string& name, const std::vector<uint32_t>& got) const {
        constexpr int scale = 16;
        Picture image{width * scale, height * scale};
        for (uint32_t y = 0; y < height * scale; ++y)
            for (uint32_t x = 0; x < width * scale; ++x) {
                const uint32_t s = samples == 1 ? 0 : (y % scale * 4 / scale);
                const auto v = uint8_t(std::min(255.f, 9000 * picture[(size_t(y / scale) * width + x / scale) * samples + s]));
                image.set(int(x), int(y), {v, v, v});
            }
        for (uint32_t i = 0; i < count; ++i) {
            const auto& b = tested[i];
            if (b.minimum[2] <= nearest)
                continue;
            const float z = b.minimum[2];
            const auto across = [&](float x) { return int(scale * (params.guard[0] + x / z * focal)); };
            const auto down = [&](float y) { return int(scale * (params.guard[1] - y / z * focal)); };
            image.frame(across(b.minimum[0]), down(b.maximum[1]), across(b.maximum[0]), down(b.minimum[1]),
                        got[i] ? std::array<uint8_t, 3>{255, 64, 48} : std::array<uint8_t, 3>{64, 224, 96});
        }
        image.save(output / (name + ".png"));
    }

  public:
    HostDepth(Host& owner, const Path& folder, uint32_t n) : host(owner), output(folder), samples(n) {
        params = {{width, height, n, 0}, {count, 1, 1, 0}, {focal, focal, nearest, farthest}, {width / 2.f, height / 2.f, 0, 0}};
        for (auto size = oc::occlusionLevel(params, 0);; size = oc::occlusionLevel(params, levels)) {
            ++levels;
            if (size.width == 1 && size.height == 1)
                break;
        }
        reduce = host.program("occlusion-reduce", {{1, false, 0}, {3, true, 0}});
        query = host.program("occlusion-query", {{2, false, 1}, {3, true, 0}, {4, true, 1}});
        depth = host.buffer(size_t(width) * height * n * sizeof(float), L"Host depth");
        boxes = host.buffer(count * sizeof(oc::OcclusionBox), L"Host boxes");
        pyramid = host.buffer(cells() * sizeof(float), L"Host depth levels");
        flags = host.buffer(count * sizeof(uint32_t), L"Host box flags");
    }
    void check() {
        const auto name = [&](const char* state) { return "depth-" + std::to_string(samples) + "-" + state; };
        oc::OcclusionPyramid reference;
        see(0);
        place(7);
        reference.build(params, picture);
        require(reference.levels() == levels, "The reference has another number of levels");
        const auto on = run(true);
        const auto hidden = agree(on, reference, true);
        require(hidden >= 12 && hidden <= count - 12, "Expected boxes on both sides");
        for (uint32_t i = count - 5; i < count; ++i)
            require(!on[i], "A box that cannot be tested is hidden");
        require(!seen(tested[count - 5]), "The box at the edge must be behind the wall");
        save(name("on"), on);

        // Wrong layouts are refused before anything is recorded. The last flags stay.
        auto wrong = params;
        wrong.target[2] = 2;
        refused("two samples", [&] { (void)oc::occlusionLevel(wrong, 0); });
        wrong = params;
        wrong.target[0] = 0;
        refused("an empty target", [&] { (void)oc::occlusionLevel(wrong, 0); });
        refused<std::out_of_range>("a level after the last", [&] { (void)oc::occlusionLevel(params, levels); });
        auto old = reference;
        refused("a short depth", [&] { old.build(params, std::span(picture).first(picture.size() - 1)); });
        require(!old.levels() && !old.occluded(params, tested[0]), "A refused depth still hides boxes");
        const auto kept = run(false, false);
        require(kept == on, "A refusal changed the flags");
        save(name("refused"), kept);

        const auto none = [&](const char* state, bool fresh) {
            if (fresh)
                reference.build(params, picture);
            const auto got = run(fresh);
            require(!agree(got, reference, fresh), std::string("Boxes are hidden with ") + state);
            save(name(state), got);
        };
        params.control[1] = 2; // The camera is newer than its depth.
        none("stale", false);
        params.control[1] = 1;
        params.control[3] = 1; // A caster of a shadow, which the camera does not see.
        none("caster", false);
        params.control[3] = 0;
        std::fill(picture.begin(), picture.end(), 0.f);
        params.control[1] = params.control[2] = 3;
        none("clear", true);

        see(1.5f);
        place(11);
        params.control[1] = params.control[2] = 4;
        reference.build(params, picture);
        const auto again = run(true);
        const auto back = agree(again, reference, true);
        require(back >= 12 && back <= count - 12, "Expected boxes on both sides again");
        save(name("again"), again);
        std::printf("depth with %u samples, %u levels: %u of %u boxes hidden, %u after new depth, none with a stale, caster or empty depth, 4 refusals\n",
                    samples, levels, hidden, count, back);
    }
};
} // namespace kernels
