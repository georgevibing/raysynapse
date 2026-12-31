// SPDX-License-Identifier: MIT
#pragma once

#include "../frame-stats.hpp"
#include "../hidden.hpp"
#include "../rhi/draws.hpp"
#include "cluster-walk.hpp"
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
// Borrowed for one call.
struct SceneDraws {
    std::span<const render::Draw> draws; // By their number: those of the scene, or the triangles that a view chose.
    bool runs = false;                   // One call for copies of a mesh that follow each other.
    hidden::Plan* plan = nullptr;        // Quality::occlusionCulling: the objects that the view tests.
    FrameStats::Pass* counts = nullptr;
    const GatheredDraws* gathered = nullptr;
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

} // namespace engine::gpu::passes
