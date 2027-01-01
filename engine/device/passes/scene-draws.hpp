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

// The loop over the draws of a scene. A pass says which draws and with what programs, and the recorder of an adapter
// writes the commands.
namespace engine::gpu::passes {

// Quality::virtualGeometry: draws of a view that stand for the others of their kind.
struct GatheredDraws {
    const clusters::Current& now;
    unsigned cameraBins;          // The second round has its commands behind so many of the first.
    std::uint64_t argumentBytes;  // Of the buffer that holds them.
    std::vector<unsigned> &own, &stand; // Memory to sort a list in, kept from frame to frame.
};
// Each can draw all solid surfaces: depth and surfaces of a capture for reflections, depth and light of the camera.
inline constexpr std::size_t solidPasses = 4;
// Borrowed for one call.
struct SceneDraws {
    std::span<const render::Draw> draws; // By their number: those of the scene, or the triangles that a view chose.
    bool runs = false;                   // One call for copies of a mesh that follow each other.
    hidden::Plan* plan = nullptr;        // Quality::occlusionCulling: the objects that the view tests.
    FrameStats::Pass* counts = nullptr;
    const GatheredDraws* gathered = nullptr;
    DrawOrder* order = nullptr; // For a pass that keeps the nearest depth alone. Of the thread that records. Null: no groups.
};

// The surfaces of the materials while one recording lasts. The layers of the shadow pages take turns with the same few
// materials thousands of times. Nothing stays for the next recording, so it sees each edit of a material or a program.
template<rhi::DrawRecorder To>
class SurfaceTable {
    std::vector<rhi::Surface<To>> kept;
    std::vector<std::uint8_t> known;

  public:
    // Before the first list. Only a scene with more materials than before allocates.
    void begin(std::size_t materials) {
        known.assign(materials, 0);
        if (kept.size() < materials)
            kept.resize(materials);
    }
    // `fill(surface)` runs at the first use of a material and gets an empty one.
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

// `select(material, gathered, surface)` fills the empty rhi::Surface of a material, once for each run of it. A returned one
// would be copied, thousands of times in the shadow layers of a large scene. `gathered` asks for the program that draws
// collected triangles.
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
            if (!list.plan) // Thousands of draws of the shadow layers.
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

// The same for a list that the graphics card counted ahead of the pass, as Config::gpuCulling does. Each command stands for a
// run of copies and names its first one.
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

} // namespace engine::gpu::passes
