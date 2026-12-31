// SPDX-License-Identifier: MIT
#include "../../passes/scene-steps.hpp"
#include "draw-lists.hpp"
#include "recorded-scene.hpp"
#include <iostream>

namespace {
using namespace engine::gpu;
using test::RecordedScene;
using test::require;
namespace steps = passes::scene;
using Call = test::RecordedDraws::Call;
using Kind = test::RecordedDraws::Kind;
using rhi::Look;
using Asked = std::vector<std::pair<rhi::Look, int>>;

template<class Test>
void refuse(std::string_view reason, Test check) {
    try {
        check();
    } catch (const std::logic_error& issue) {
        if (issue.what() == reason)
            return;
        throw;
    }
    throw std::runtime_error("The stand-in took a wrong step");
}

// Object 0 is stock, 1 and 2 belong to host shader 0, of which 2 is two-sided. 3 is stock and has lobes, 4 is stock.
struct Lists {
    engine::render::Scene scene;
    std::vector<unsigned> all{0, 1, 2, 3, 4};
    FrameStats::Pass counts;
    Lists() {
        scene.materials.resize(4);
        scene.materials[1].shader = scene.materials[2].shader = 0;
        scene.materials[2].doubleSided = true;
        scene.materials[3].lobes.transmission = 1;
        for (const unsigned material : {0u, 1u, 2u, 3u, 0u})
            scene.draws.push_back({.material = material, .firstIndex = 0, .indexCount = 30});
    }
    [[nodiscard]] passes::SceneDraws draws() const { return {.draws = scene.draws}; }
};

void sunMap() {
    const Lists lists;
    const steps::Shaders shaders{lists.scene, true, 1}; // The lobes have the program behind that of the host shader.
    RecordedScene view(shaders, lists.draws());
    steps::sun(view, shaders, lists.all);
    view.done();
    require(view.passes.size() == 1, "The map is one pass");
    const auto& [opening, on, calls] = view.passes.front();
    require(opening.place == rhi::Place::sun && !opening.colour.before && !opening.depth.before, "The map starts empty");
    require(opening.colour.after && !opening.depth.after, "Later steps read its light alone");
    require(view.asked == Asked{{Look::sun, -1}, {Look::sun, 0}, {Look::sun, 1}, {Look::sun, -1}},
            "Each run asks once for its programs");
    const auto of = [](int shader, bool both = false) { return std::uint64_t(RecordedScene::program(Look::sun, shader, both)); };
    require(calls == std::vector<Call>{{Kind::program, of(-1)}, {Kind::table, 1}, {Kind::scene, 0, 1}, {Kind::end},
                                       {Kind::program, of(0)}, {Kind::table, 2}, {Kind::scene, 1, 1},
                                       {Kind::program, of(0, true)}, {Kind::table, 3}, {Kind::scene, 2, 1}, {Kind::end},
                                       {Kind::program, of(1)}, {Kind::table, 4}, {Kind::scene, 3, 1}, {Kind::end},
                                       {Kind::program, of(-1)}, {Kind::table, 1}, {Kind::scene, 4, 1}, {Kind::end}},
            "Each caster draws once, in its order and with its own program");
}

void noCasters() {
    const Lists lists;
    const steps::Shaders shaders{lists.scene, true, 1};
    RecordedScene view(shaders, lists.draws());
    steps::sun(view, shaders, {});
    view.done();
    require(view.passes.size() == 1 && view.passes[0].calls.empty() && view.asked.empty(), "Without a caster the map is only cleared");
}

// An adapter whose programs hold every shader gets the list as it is.
void wholeList() {
    const Lists lists;
    const steps::Shaders shaders{lists.scene, false, 1};
    RecordedScene view(shaders, lists.draws());
    steps::sun(view, shaders, lists.all);
    const auto& calls = view.passes.at(0).calls;
    require(view.asked == Asked{{Look::sun, -1}} && calls.size() == 16 && std::ranges::count(calls, Kind::end, &Call::kind) == 1,
            "A list that stays whole asks once and ends once");
    require(calls[3].what == std::uint64_t(RecordedScene::program(Look::sun, 0)), "Its materials still find their own programs");
}

void absentProgram() {
    Lists lists;
    const steps::Shaders shaders{lists.scene, true, 1};
    RecordedScene view(shaders, lists.draws());
    view.absent = {{Look::whole, 0}};
    auto& to = view.open({.label = "Test", .place = rhi::Place::camera});
    const auto one = std::span(lists.all).subspan(1, 1), stock = std::span(lists.all).first(1);
    require(!steps::draw(view, to, Look::whole, {0, 0, false}, one, &lists.counts) && lists.counts == FrameStats::Pass{},
            "Without a program nothing draws or counts, and the step hears of it");
    require(steps::draw(view, to, Look::whole, {-1, -1, false}, stock, &lists.counts) && lists.counts.triangles == 10, "The others draw");
    view.close();
    require(view.passes[0].calls.size() == 4, "One object drew");
}

// Steps that follow each other share a pass.
void oneCamera() {
    Lists lists;
    const steps::Shaders shaders{lists.scene, true, 1};
    RecordedScene view(shaders, lists.draws());
    constexpr rhi::Keep on{.before = true};
    const auto part = [&](const rhi::Opening& opening, unsigned id) {
        steps::draw(view, view.open(opening), Look::whole, {-1, -1, false}, std::span(lists.all).subspan(id, 1));
    };
    part({.label = "Opaque", .place = rhi::Place::camera, .depth = {.after = false}}, 0);
    part({.label = "Transparent", .place = rhi::Place::camera, .colour = on, .depth = {true, false}}, 4);
    refuse("A later part of a pass keeps what its start drops", [&] { part({.label = "Glass", .place = rhi::Place::camera, .colour = on, .depth = on}, 0); });
    view.close();
    require(view.passes.size() == 2 && !view.passes[0].on && view.passes[1].on && view.passes[1].calls.size() == 4,
            "The second part goes on, and binds its own");
    refuse("A pass goes on with what no pass has kept", [&] { part({.label = "Skin", .place = rhi::Place::skin, .colour = on, .depth = on}, 0); });
    part({.label = "Depth", .place = rhi::Place::depth, .colour = {.after = false}}, 0);
    part({.label = "Capture", .place = rhi::Place::capture, .depth = on}, 0);
    require(!view.passes.back().on && view.passes[2].calls.size() == 4, "Another place ends the pass, and has one of its own");
    part({.label = "Again", .place = rhi::Place::capture}, 0);
    require(!view.passes.back().on, "What clears its images starts again");
    view.close();
    view.done();
}

void refusals() {
    const Lists lists;
    const steps::Shaders shaders{lists.scene, true, 1};
    RecordedScene view(shaders, lists.draws());
    view.close(); // Nothing is open.
    refuse("A pass without a name", [&] { view.open({.label = "", .place = rhi::Place::camera}); });
    refuse("Only the shadow pages have layers", [&] { view.open({.label = "Test", .place = rhi::Place::camera, .layer = 1}); });
    auto& to = view.open({.label = "Test", .place = rhi::Place::camera});
    refuse("A place stays open", [&] { view.done(); });
    refuse("The program of another shader", [&] { steps::draw(view, to, Look::whole, {-1, -1, false}, std::span(lists.all).subspan(1, 1)); });
    refuse("A program for nothing", [&] { steps::draw(view, to, Look::whole, {-1, -1, false}, {}); });
}
} // namespace

int main() try {
    sunMap();
    noCasters();
    wholeList();
    absentProgram();
    oneCamera();
    refusals();
    std::cout << "Scene step tests passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
