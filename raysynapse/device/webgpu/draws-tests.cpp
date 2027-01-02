// SPDX-License-Identifier: MIT
#include "draws.hpp"
#include <array>
#include <iostream>

// Counts the calls of SceneRecorder without a browser. A stub header replaces the WebGPU header.
namespace {
using namespace raysynapse::gpu;
using raysynapse::webgpu::SceneRecorder;
using test::require;

const auto made = [] {
    std::array<wgpu::Buffer, wgpu::ahead + 1> all;
    for (unsigned id = 0; id < all.size(); ++id)
        all[id].id = id;
    return all;
}();
const wgpu::BindGroup ends{{wgpu::corners}};
const raysynapse::webgpu::DrawSources buffers{&made[wgpu::vertices], &made[wgpu::triangles], &made[wgpu::numbers], &made[wgpu::baked],
                                          &made[wgpu::expected], &made[wgpu::counted], &made[wgpu::tested],
                                          &made[wgpu::collected], &made[wgpu::gathered], &ends};

bool dressed = false; // A bind group in addition to the maps is required.

rhi::Surface<SceneRecorder> surface(unsigned material, bool gathers) {
    using test::DrawLists;
    struct Bound {
        std::array<wgpu::RenderPipeline, 2 * DrawLists::collects> programs;
        std::array<wgpu::BindGroup, 2 * DrawLists::collects> tables;
        std::array<wgpu::BindGroup, 6> beside;
        Bound() {
            for (unsigned id = 0; id < beside.size(); ++id)
                beside[id].id = DrawLists::beside(id);
            for (unsigned id = 0; id < programs.size(); ++id)
                programs[id].id = tables[id].id = id;
        }
    };
    static const Bound bound;
    if (material == DrawLists::missing)
        return {};
    const bool terrain = DrawLists::beside(material) != DrawLists::beside(0); // All others share one group.
    return {&bound.programs[DrawLists::program(material, gathers)], {&bound.tables[DrawLists::table(material, gathers)],
                                                                        !dressed ? nullptr : &bound.beside[terrain ? material : 0]}};
}

wgpu::RenderPassEncoder::State count(test::DrawLists& lists, std::span<const unsigned> ids, bool tests, bool collects) {
    const wgpu::RenderPassEncoder pass{lists};
    SceneRecorder to(pass, buffers);
    lists.record(to, ids, surface, tests, collects);
    pass.done();
    return pass.now;
}
} // namespace

int main() try {
    test::DrawLists lists;
    auto now = count(lists, lists.all, false, false);
    require(now.calls == test::Calls{.programs = 2, .tables = 3, .indices = 1, .numbers = 1, .draws = 5} && now.meshes == 2,
            "Direct draws");
    lists.test(hidden::FIRST, 0b0100'0101);
    now = count(lists, lists.all, true, false);
    require(now.calls == test::Calls{.programs = 2, .tables = 3, .indices = 1, .numbers = 2, .draws = 2} && now.meshes == 2,
            "The first round of the object test");
    lists.plan.enter(hidden::SECOND);
    now = count(lists, lists.all, true, false);
    require(now.calls == test::Calls{.programs = 2, .tables = 3, .indices = 1, .numbers = 4, .indirect = 4} && now.meshes == 2,
            "Each counted draw brings its numbers");
    lists.test(hidden::BOTH, 0b0100'0101);
    now = count(lists, lists.all, true, false);
    require(now.calls == test::Calls{.programs = 2, .tables = 3, .indices = 1, .numbers = 5, .draws = 1, .indirect = 4} && now.meshes == 2,
            "Both rounds at once");
    lists.test(hidden::NONE, 0);
    lists.collect(clusters::Current::Rounds::both);
    now = count(lists, lists.with(), false, true);
    require(now.calls == test::Calls{.programs = 4, .tables = 6, .indices = 2, .numbers = 1, .draws = 5, .indirect = 4} && now.meshes == 2,
            "Clusters");
    // Config::gpuCulling: each command names its first copy, so nothing binds numbers.
    cull::Plan culled;
    require(culled.build(lists.scene.draws, lists.all, true, lists.scene.draws.size()), "A list to cull");
    const raysynapse::webgpu::DrawSources named{.vertices = &made[wgpu::vertices], .triangles = &made[wgpu::triangles], .numbers = nullptr,
                                            .tested = &made[wgpu::ahead]};
    const wgpu::RenderPassEncoder pass{lists};
    SceneRecorder ahead(pass, named);
    passes::record(ahead, culled, [](unsigned material, bool, auto& next) { next = surface(material, false); });
    require(pass.now.calls == test::Calls{.programs = 2, .tables = 3, .indices = 1, .indirect = 5} && pass.now.meshes == 1,
            "Commands that were counted ahead of the pass");
    // Materials with the same maps hold one group, each in its own place.
    const wgpu::BindGroup first{{1}}, same{{1}}, other{{2}};
    const wgpu::RenderPassEncoder together{lists};
    SceneRecorder shared(together, buffers);
    for (const auto* maps : {&first, &same, &other, &same})
        shared.table({maps, nullptr});
    require(together.now.calls.tables == 3, "A group that is bound already was bound again");
    now = count(lists, {}, false, false);
    require(now.calls == test::Calls{} && !now.meshes, "An empty list costs nothing");
    // Terrain between surfaces that read the host pictures.
    dressed = true;
    const wgpu::RenderPassEncoder each{.lists = lists, .dressed = true}, whole{.lists = lists, .dressed = true};
    for (const auto& run : lists.runs) {
        SceneRecorder to(each, buffers);
        lists.record(to, run, surface, false, true);
    }
    require(each.now.calls == test::Calls{.programs = 4, .tables = 7, .beside = 4, .indices = 4, .numbers = 2, .draws = 5, .indirect = 4},
            "A recorder for each run");
    SceneRecorder to(whole, buffers);
    for (const auto& run : lists.runs)
        lists.record(to, run, surface, false, true);
    require(whole.now.calls == test::Calls{.programs = 4, .tables = 6, .beside = 4, .indices = 2, .numbers = 1, .draws = 5, .indirect = 4} &&
                whole.now.meshes == 2,
            "One recorder for all runs of a pass");
    std::cout << "WebGPU scene draws: calls and state\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
