// SPDX-License-Identifier: MIT
#pragma once

#include "mixed.hpp"
#include "../volume.hpp"
#include <bit>
#include <limits>
#include <utility>
#include <vector>

namespace engine::gpu::passes::transparency {

using Draws = std::span<const unsigned>;

// Only a single split is possible with one snapshot. Keep the two sorted
// streams together, including ordinary surfaces farther than the last plume.
struct Prefix {
    std::uint32_t jobs = 0; // Bit per visible job, independent of disjoint windows.
    std::size_t surfaces = 0;

    template<class Distance, class Blend, class Smoke>
    void draw(Draws ids, const detail::VolumeFrame& frame, Distance distance, Blend blend, Smoke smoke) const {
        if (jobs)
            detail::interleave(ids.first(surfaces), frame, 0, distance, blend, smoke, jobs);
    }

    template<class Distance, class Blend, class Smoke>
    void finish(Draws ids, const detail::VolumeFrame& frame, Distance distance, Blend blend, Smoke smoke) const {
        detail::interleave(ids.subspan(surfaces), frame, 0, distance, blend, smoke, ~jobs);
    }
};

// A pane on the other side of the screen must not pull a plume in front of
// a distant window into that window's snapshot. Project the deformed draw
// bounds using the scene's actual viewport and jittered camera matrix.
struct Projection {
    const render::Scene& scene;
    std::span<const render::Instance> instances;
    glm::mat4 vp;
    glm::uvec2 size;

    [[nodiscard]] detail::VolumeRect project(unsigned id) const {
        const auto& bounds = scene.draws.at(id);
        const auto clip = vp * instances[id].world;
        glm::vec2 low(size), high(0);
        for (unsigned k = 0; k < 8; ++k) {
            const auto corner = glm::mix(bounds.minimum, bounds.maximum, glm::bvec3(k & 1, k & 2, k & 4));
            const auto p = clip * glm::vec4(corner, 1);
            if (p.w <= 0)
                return {{0, 0}, glm::ivec2(size)}; // A box crossing the eye can span the view.
            const auto pixel = glm::vec2(size) * (glm::vec2(.5f) + glm::vec2(.5f, -.5f) * glm::vec2(p) / p.w);
            low = glm::min(low, pixel);
            high = glm::max(high, pixel);
        }
        return {glm::ivec2(glm::floor(glm::clamp(low, glm::vec2(0), glm::vec2(size)))),
                glm::ivec2(glm::ceil(glm::clamp(high, glm::vec2(0), glm::vec2(size))))};
    }

    [[nodiscard]] static bool overlap(detail::VolumeRect a, detail::VolumeRect b) {
        return !a.empty() && !b.empty() && glm::all(glm::lessThan(a.low, b.high)) &&
               glm::all(glm::lessThan(b.low, a.high));
    }

    [[nodiscard]] bool overlaps(unsigned id, detail::VolumeRect box) const {
        return overlap(project(id), box);
    }
};

// Scratch capacity survives a retry. The contents belong to exactly one view,
// even if recording that view throws before the last transparent draw.
struct Lists {
    std::vector<unsigned> glass, readers, skin;
    std::uint64_t turn = 0;

    void begin() {
        glass.clear();
        readers.clear();
        skin.clear();
        ++turn;
    }

    // Opaque draws after the snapshot invalidate any smoke depth layer.
    // A copy requested by blended surfaces alone does not.
    [[nodiscard]] bool writesDepth() const noexcept { return !readers.empty() || !glass.empty(); }

    // An opaque host shader reading the background draws after the first
    // snapshot. A transmissive variant belongs with the later glass instead.
    bool holdReader(Draws run, int shader, const render::Scene& scene, const detail::LobeRoute& route,
                    std::span<const std::uint8_t> seeing) {
        if (!detail::seesBehind(seeing, route.host(shader)))
            return false;
        detail::holdLobes(run, scene, route.lobed(shader) ? &glass : nullptr, nullptr,
                          [&](Draws ids) { readers.insert(readers.end(), ids.begin(), ids.end()); });
        return true;
    }

    // For a backend that prepares complete lists before opening the camera
    // pass, retain the same priority and the original order within each list.
    Draws partition(Draws opaque, std::vector<unsigned>& solids, const render::Scene& scene,
                    const detail::LobeRoute& route, std::span<const std::uint8_t> seeing,
                    bool lobes, bool copy, bool blur) {
        if (!copy && !blur)
            return opaque;
        solids.clear();
        for (auto id : opaque) {
            const auto& m = scene.materials.at(scene.draws.at(id).material);
            if (lobes && detail::transmissive(m, route))
                glass.push_back(id);
            else if (detail::seesBehind(seeing, m.shader))
                readers.push_back(id);
            else if (blur && m.shader < 0 && m.lobes.scatter > 0)
                skin.push_back(id);
            else
                solids.push_back(id);
        }
        return solids;
    }

    // A copy cannot depend on its own readers. Leave such blends, and
    // blends in front of opaque glass, in the late stream. A frozen blend
    // or plume only constrains a nearer plume if their screen boxes touch.
    template<class Distance>
    [[nodiscard]] Prefix beforeCopy(mixed::Copies copies, const detail::VolumeFrame& frame, Draws blended,
                                    const Projection& view, std::span<const std::uint8_t> seeing,
                                    const detail::LobeRoute& route, Distance distance) const {
        Prefix prefix;
        if (!copies.first)
            return prefix;
        const auto samplesCopy = [&](unsigned id) {
            const auto& material = view.scene.materials.at(view.scene.draws.at(id).material);
            return (copies.blendedDistance && detail::seesBehind(seeing, material.shader)) ||
                   (copies.blendedGlass && detail::transmissive(material, route));
        };
        if (frame.jobs.size() > maxVolumes)
            throw std::invalid_argument("Too many smoke layers");
        const auto panes = [&](auto match) {
            return std::ranges::any_of(glass, match) || std::ranges::any_of(readers, match);
        };
        // A farther layer may be safe to move even without a reader.
        // Commit the safe prefix only when a reader actually needs it.
        std::uint32_t ready = 0;
        const auto crossesLateSmoke = [&](std::size_t end, detail::VolumeRect box) {
            for (std::size_t j = 0; j < end; ++j)
                if (frame.jobs[j].visible && !(ready & (1u << j)) &&
                    Projection::overlap(frame.jobs[j].rect, box))
                    return true;
            return false;
        };
        std::size_t at = 0, movable = 0;
        for (std::size_t i = 0; i < frame.jobs.size(); ++i) {
            const auto& job = frame.jobs[i];
            if (!job.visible)
                continue;
            while (at < blended.size() && distance(blended[at]) > job.distance) {
                const auto id = blended[at];
                if (at == movable && !samplesCopy(id)) {
                    const auto box = view.project(id);
                    const auto depth = distance(id);
                    if (!crossesLateSmoke(i, box) &&
                        !panes([&](unsigned pane) { return distance(pane) >= depth && view.overlaps(pane, box); }))
                        ++movable;
                }
                ++at;
            }
            const auto touches = [&](unsigned id) { return view.overlaps(id, job.rect); };
            if (std::ranges::any_of(blended.subspan(movable, at - movable), touches))
                continue;
            if (crossesLateSmoke(i, job.rect))
                continue;
            bool behind = false;
            const auto blocked = [&](unsigned id) {
                if (!view.overlaps(id, job.rect))
                    return false;
                if (distance(id) >= job.distance)
                    return true;
                behind = true;
                return false;
            };
            if (panes(blocked))
                continue;
            ready |= 1u << i;
            if (!behind && (copies.blendedDistance || copies.blendedGlass)) {
                for (auto id : blended.subspan(at))
                    if (samplesCopy(id) && distance(id) < job.distance && view.overlaps(id, job.rect)) {
                        behind = true;
                        break;
                    }
            }
            if (behind)
                prefix = {ready, movable};
        }
        return prefix;
    }
};

// The first draw resolves the opaque scene. Every reduction reads the
// preceding level only up to the last texel the camera actually wrote.
// On a sub-viewport, round up at odd edges but never exceed mip storage.
struct Level {
    unsigned index;
    rhi::Extent extent;
    std::uint32_t last;
    bool paired;
};

class Pyramid {
    rhi::Extent storage;
    std::size_t count;

  public:
    const rhi::Extent viewport;
    const bool paired;

    Pyramid(rhi::Extent allocation, rhi::Extent active, std::size_t levels, rhi::Extent motion = {})
        : storage(allocation), count(levels), viewport(active), paired(motion == storage) {
        const auto largest = (std::max)(storage.width, storage.height);
        if (!active.width || !active.height || active.width > storage.width || active.height > storage.height ||
            largest > 65536 || count != std::size_t(std::bit_width(largest)))
            throw std::invalid_argument("Invalid scene copy viewport or mip chain");
        if (motion != rhi::Extent{} && !paired && motion != viewport)
            throw std::invalid_argument("Mismatched transmission motion extent");
    }

    template<class Run>
    void record(Run run) const {
        auto source = viewport;
        for (unsigned i = 0; i < count; ++i) {
            const auto next = [&](unsigned size, unsigned full) {
                return i ? (std::min)((size + 1) / 2, (std::max)(1u, full >> i)) : size;
            };
            const rhi::Extent output{next(source.width, storage.width), next(source.height, storage.height)};
            const auto last = (source.width - 1) | ((source.height - 1) << 16);
            run(Level{i, output, last, !i && paired});
            source = output;
        }
    }
};

struct Binding {
    unsigned slot;
    mixed::Image source, color, distance;
    bool operator==(const Binding&) const = default;
};

enum class Version { opaque, afterReaders };

// A copy ends a writable scene scope. Each later draw names the version it
// consumes. Never reuse the first version after a background reader wrote
// opaque color if glass or blended readers follow.
class Sequence {
    const Lists& lists;
    std::uint64_t turn;
    mixed::Copies copies;
    bool started = false;

  public:
    const bool twice;
    Sequence(const Sequence&) = delete;
    Sequence& operator=(const Sequence&) = delete;

    Sequence(mixed::Copies work, const Lists& held)
        : lists(held), turn(lists.turn), copies(work),
          twice(work.again(!held.readers.empty(), !held.glass.empty())) {
        if (!turn || (!work.first && (!held.glass.empty() || !held.readers.empty())) ||
            (!work.distance && !held.readers.empty()))
            throw std::invalid_argument("Opaque readers require a scene snapshot");
    }

    template<class Current, class Copy, class Readers, class Glass>
    void record(const mixed::Camera& camera, Current current, Copy copy, Readers readers, Glass glass) {
        if (std::exchange(started, true) || turn != lists.turn)
            throw std::logic_error("Stale transmission attempt");
        if (!copies.first)
            return;
        const Binding first = current();
        camera.checkSnapshot(first.slot, first.source, first.color, first.distance);
        if (copies.distance && !first.distance)
            throw std::invalid_argument("Missing background distance image");
        const auto check = [&] {
            if (lists.turn != turn || current() != first)
                throw std::logic_error("Transmission bindings changed during recording");
        };
        copy(Version::opaque, copies.distance);
        if (!lists.readers.empty()) {
            check();
            readers(Draws(lists.readers), Version::opaque);
        }
        if (twice) {
            check();
            copy(Version::afterReaders, copies.distance);
        }
        if (!lists.glass.empty()) {
            check();
            glass(Draws(lists.glass), twice ? Version::afterReaders : Version::opaque);
        }
        check();
    }

    // Everything in front of the solid scene, from back to front. The copy takes the smoke and the blended surfaces that
    // stand behind whatever looks through it. Copy, readers and glass work as in record().
    //   blend(ids), gas(first, last)  a run of blended surfaces or of smoke. It opens what it draws into
    //   moved()                       surfaces drew over the depth that the smoke has read
    //   rest()                        nothing draws from the copy as glass any more. Always called, once
    template<class Distance, class Current, class Copy, class Readers, class Glass, class Blend, class Gas, class Moved, class Rest>
    void layers(const mixed::Camera& camera, const Projection& view, Draws blended, const detail::VolumeFrame* smoke,
                std::span<const std::uint8_t> seeing, const detail::LobeRoute& route, Distance distance, Current current, Copy copy,
                Readers readers, Glass glass, Blend blend, Gas gas, Moved moved, Rest rest) {
        Prefix prefix;
        if (smoke) {
            prefix = lists.beforeCopy(copies, *smoke, blended, view, seeing, route, distance);
            prefix.draw(blended, *smoke, distance, blend, gas);
        }
        record(camera, current, copy, readers, glass);
        if (prefix.jobs && lists.writesDepth())
            moved();
        rest();
        if (smoke)
            prefix.finish(blended, *smoke, distance, blend, gas);
        else if (!blended.empty())
            blend(blended);
    }
};
} // namespace engine::gpu::passes::transparency
