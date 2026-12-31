// SPDX-License-Identifier: MIT
#include "draws.hpp"
#include <array>
#include <iostream>

// Counts the calls of SceneRecorder without a browser. The header of the stand-in takes the place of the browser's.
namespace {
using namespace engine::gpu;
using engine::webgpu::SceneRecorder;
using test::require;

const auto made = [] {
    std::array<wgpu::Buffer, wgpu::corners> all;
    for (unsigned id = 0; id < all.size(); ++id)
        all[id].id = id;
    return all;
}();
const wgpu::BindGroup ends{{wgpu::corners}};
const engine::webgpu::DrawSources buffers{&made[wgpu::vertices], &made[wgpu::triangles], &made[wgpu::numbers], &made[wgpu::baked],
                                          &made[wgpu::expected], &made[wgpu::counted], &made[wgpu::tested],
                                          &made[wgpu::collected], &made[wgpu::gathered], &ends};

rhi::Surface<SceneRecorder> surface(unsigned material, bool gathers) {
    using test::DrawLists;
    struct Bound {
        std::array<wgpu::RenderPipeline, 2 * DrawLists::collects> programs;
        std::array<wgpu::BindGroup, 2 * DrawLists::collects> tables;
        Bound() {
            for (unsigned id = 0; id < programs.size(); ++id)
                programs[id].id = tables[id].id = id;
        }
    };
    static const Bound bound;
    if (material == DrawLists::missing)
        return {};
    return {&bound.programs[DrawLists::program(material, gathers)], {&bound.tables[DrawLists::table(material, gathers)]}};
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
    now = count(lists, {}, false, false);
    require(now.calls == test::Calls{} && !now.meshes, "An empty list costs nothing");
    std::cout << "WebGPU scene draws: calls and state\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
