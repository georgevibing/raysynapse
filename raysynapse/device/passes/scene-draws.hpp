// SPDX-License-Identifier: MIT
#pragma once

#include "../cull.hpp"
#include "../frame-stats.hpp"
#include "../hidden.hpp"
#include "../rhi/draws.hpp"
#include "cluster-walk.hpp"
#include "draw-order.hpp"
#include <cstdint>
#include <vector>

// The loop over the draws of a scene. A pass selects the draws and their programs, and the recorder of a backend writes the
// commands.
namespace raysynapse::gpu::passes {

// Quality::virtualGeometry: cluster draws of a view that replace the mesh draws of a list.
struct GatheredDraws {
    const clusters::Current& now;
    unsigned cameraBins;          // Offset of the second round, in commands.
    std::uint64_t argumentBytes;  // Size of their buffer.
    std::vector<unsigned> &own, &stand; // Scratch memory for sorting a list, reused between frames.
};
// Passes that can each draw all solid surfaces: depth and surfaces of a reflection capture, depth and light of the camera.
inline constexpr std::size_t solidPasses = 4;
// Borrowed for one call.
struct SceneDraws {
    std::span<const render::Draw> draws; // By draw index: those of the scene, or the triangles that a view selected.
    bool runs = false;                   // Merges consecutive instances of a mesh into one call.
    hidden::Plan* plan = nullptr;        // Quality::occlusionCulling: the objects that the view tests.
    FrameStats::Pass* counts = nullptr;
    const GatheredDraws* gathered = nullptr;
    DrawOrder* order = nullptr; // For depth-only passes, one per recording thread. Null keeps the order.
};

// Caches the surfaces of materials during one recording. The layers of the shadow pages use the same few materials
// thousands of times. The cache is cleared for each recording, so edits of a material or a program take effect.
template<rhi::DrawRecorder To>
class SurfaceTable {
    std::vector<rhi::Surface<To>> kept;
    std::vector<std::uint8_t> known;

  public:
    // Call before the first list. Allocates only if the number of materials has grown.
    void begin(std::size_t materials) {
        known.assign(materials, 0);
        if (kept.size() < materials)
            kept.resize(materials);
    }
    // Calls `fill(surface)` with an empty surface on the first use of a material.
    template<class Fill>
    const rhi::Surface<To>& get(unsigned material, Fill&& fill) {
        if (!known.at(material)) {
            kept[material] = {};
            fill(kept[material]);
            known[material] = 1;
        }
        return kept[material];
    }
};

// `select(material, gathered, surface)` fills an empty rhi::Surface, once per run of a material. It is an output argument
// to avoid a copy per run. `gathered` requests the program for collected triangles.
template<rhi::DrawRecorder To, class Select>
void record(To& to, const SceneDraws& list, std::span<const unsigned> ids, Select&& select) {
    const auto ordinary = [&](std::span<const unsigned> some) {
        bool drawing = false;
        FrameStats::encode(list.draws, some, list.runs, list.counts, [&](unsigned, unsigned material) {
            rhi::Surface<To> surface;
            select(material, false, surface);
            if ((drawing = to.program(surface.program)))
                to.table(surface.table);
        }, [&](unsigned id, unsigned first, unsigned count, unsigned copies) {
            if (!drawing)
                return;
            if (!list.plan) // The common case for shadow layers, which have thousands of draws.
                return to.draw({id, first, count, id, copies}, rhi::Numbers::scene);
            hidden::encode(list.plan, id, first, count, copies, [&](hidden::Plan::Way way, unsigned base, unsigned many) {
                to.draw({id, first, count, base, many},
                        way == hidden::Plan::Way::listed ? rhi::Numbers::expected : rhi::Numbers::scene);
            }, [&](unsigned command, std::uint64_t offset, std::uint64_t bytes) {
                to.counted(command, {offset, bytes});
            });
        });
    };
    if (!list.gathered || !list.gathered->now.any()) {
        ordinary(ids);
        return to.end();
    }
    const auto& [now, bins, bytes, own, stand] = *list.gathered;
    if (selection::split(now, ids, list.plan && list.plan->active(), own, stand))
        ordinary(own);
    for (const auto id : stand) {
        rhi::Surface<To> surface;
        select(list.draws[id].material, true, surface);
        if (!to.program(surface.program))
            continue;
        to.table(surface.table);
        selection::draw(now.bin(id), bins, now.rounds, bytes, [&](std::uint64_t at) { to.gathered(at); });
    }
    to.end();
}

// The same for a list whose instances were counted on the GPU before the pass, as with Config::gpuCulling. Each command
// draws a run of instances and contains its first instance.
template<rhi::DrawRecorder To, class Select>
void record(To& to, const cull::Plan& plan, Select&& select) {
    for (const auto& run : plan.runs) {
        rhi::Surface<To> surface;
        select(run.material, false, surface);
        if (!to.program(surface.program))
            continue;
        to.table(surface.table);
        for (unsigned i = 0; i < run.count; ++i)
            to.counted(run.first + i, {});
    }
    to.end();
}

} // namespace raysynapse::gpu::passes
