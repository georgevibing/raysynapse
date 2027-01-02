// SPDX-License-Identifier: MIT
#include "../../passes/page-steps.hpp"
#include "draw-lists.hpp"
#include "recorded-scene.hpp"
#include <iostream>
#include <iterator>

namespace {
using namespace raysynapse::gpu;
using raysynapse::render::shadows::Still;
using raysynapse::render::shadows::Update;
using test::require;
namespace steps = passes::scene;
using Kind = test::RecordedDraws::Kind;
using rhi::Look;
using Asked = std::vector<std::pair<rhi::Look, int>>;
using Together = test::RecordedPages<false>;
using Apart = test::RecordedPages<true>;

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

// 0 and 1 are stock with one material, 2 is of host shader 0, 3 is stock with a material of its own.
struct World {
    raysynapse::render::Scene scene;
    std::vector<Update> changes;
    std::array<std::uint32_t, 4> words{256};
    World() {
        scene.materials.resize(3);
        scene.materials[1].shader = 0;
        for (const unsigned material : {0u, 0u, 1u, 2u})
            scene.draws.push_back({.material = material, .firstIndex = 0, .indexCount = 30});
        // An empty page, one that gets its first moving caster, one that stood still until now, and one whose last moving caster left.
        changes = {{.slot = 3},
                   {.slot = 0, .draws = {0, 2}, .still = Still::draw, .movers = {1}},
                   {.slot = 2, .still = Still::save, .movers = {3}},
                   {.slot = 1, .still = Still::load}};
    }
    [[nodiscard]] passes::pages::Batch batch() const { return {words, changes, 256, 4, true}; }
    [[nodiscard]] passes::SceneDraws draws() const { return {.draws = scene.draws}; }
    [[nodiscard]] steps::Shaders shaders(bool apart = true) const { return {scene, apart, {}}; }
};

template<class View>
void record(View& view, const World& world, const steps::Shaders& shaders) {
    steps::shadowPages(view, shaders, world.batch(), nullptr, nullptr);
    view.done();
}
unsigned count(const auto& view, Kind kind) {
    unsigned all = 0;
    for (const auto& pass : view.passes)
        all += unsigned(std::ranges::count(pass.calls, kind, &test::RecordedDraws::Call::kind));
    return all;
}

void order() {
    const World world;
    const auto shaders = world.shaders();
    Together all(shaders, world.draws(), 4);
    record(all, world, shaders);
    require(all.events == "C3C0S0S2L1G0G2", "Copies stand between what stands still and what moves");
    Apart each(shaders, world.draws(), 4);
    record(each, world, shaders);
    require(each.events == "C3E3C0S0G0E0S2G2E2L1E1", "Each layer ends before the next one begins");
    // The constants belong to the change and the depth to the layer.
    for (const auto& pass : each.passes)
        require(world.changes.at(pass.opening.change).slot == pass.opening.layer, "A layer with the constants of another one");
    require(each.passes.size() == all.passes.size() && all.asked.size() == each.asked.size(), "The two orders draw something else");
}

void still() {
    World world;
    const auto shaders = world.shaders();
    world.changes = {{.slot = 1, .draws = {0, 1, 2, 3}}};
    Together view(shaders, world.draws(), 4);
    record(view, world, shaders);
    require(view.events == "C1" && view.asked == Asked{{Look::page, -1}, {Look::page, 0}, {Look::page, -1}}, "One ask for each shader that follows another");
    require(count(view, Kind::program) == 3 && count(view, Kind::table) == 3 && count(view, Kind::scene) == 4, "Casters of one material bind it once");
    world.changes = {{.slot = 1}};
    Together empty(shaders, world.draws(), 4);
    record(empty, world, shaders);
    require(empty.events == "C1" && empty.asked.empty() && empty.passes.at(0).calls.empty(), "An empty page is only cleared");
}

void solidCasters() {
    World world;
    const auto shaders = world.shaders();
    world.changes = {{.slot = 0, .draws = {0, 1, 2, 3}}};
    test::RecordedPages<false, true> view(shaders, world.draws(), 4);
    view.cutouts.cut = {false, true, false, false};
    record(view, world, shaders);
    require(view.asked == Asked{{Look::solidPage, -1}, {Look::page, -1}, {Look::page, 0}, {Look::solidPage, -1}},
            "Only a caster with holes and those of a host shader test their alpha");
}

void triangles() {
    World world;
    const auto shaders = world.shaders();
    std::vector<raysynapse::render::Draw> own(4, {.material = 0, .firstIndex = 0, .indexCount = 3});
    own[0].indexCount = 0; // A stand-in refuses this one.
    world.changes = {{.slot = 0, .draws = {0}, .ranges = own}};
    refuse("An empty draw", [&] {
        Together view(shaders, world.draws(), 4);
        record(view, world, shaders);
    });
    // The object test of the camera hides no caster.
    test::DrawLists lists;
    lists.test(hidden::SECOND, 0);
    world.changes = {{.slot = 0, .draws = {0, 1}}};
    Together view(shaders, {.draws = world.scene.draws, .plan = &lists.plan}, 4);
    record(view, world, shaders);
    require(count(view, Kind::scene) == 2 && !count(view, Kind::counted), "The object test of the camera reached a shadow");
}

// The step leaves the object test of the camera out. In a page it can only say that a caster draws directly.
void objectTest() {
    using Way = hidden::Plan::Way;
    test::DrawLists lists;
    lists.test(hidden::SECOND, 0b0100'0101);
    passes::visibility::Rounds rounds(lists.now, nullptr, lists.plan, lists.scene.draws.size(), {.clusters = false, .objects = true});
    const auto direct = [&] {
        return std::ranges::count_if(lists.all, [&](unsigned id) { return lists.plan.ask(id, 1, 0, 300).way == Way::direct; });
    };
    rounds.camera();
    require(direct() < std::ptrdiff_t(lists.all.size()), "The camera tests no object");
    for (const bool movers : {false, true}) {
        rounds.page(0, movers);
        require(direct() == std::ptrdiff_t(lists.all.size()), "A shadow page asks what the camera sees");
    }
}

// The marks of outlines. No lobes, no object test and no solid program.
void marks() {
    World world;
    world.scene.materials[0].lobes.transmission = 1;
    world.scene.materials[1].lobes.sheenColour = glm::vec3(1);
    const std::array<std::uint8_t, 1> hosts{1};
    const steps::Shaders lobed{world.scene, true, {1, hosts}}, plain = world.shaders();
    test::DrawLists lists;
    lists.test(hidden::SECOND, 0);
    test::RecordedPages<false, true> view(plain, {.draws = world.scene.draws, .plan = &lists.plan}, 1);
    view.cutouts.cut = {false, true, false, false};
    const std::array<unsigned, 4> ids{0, 1, 2, 3};
    auto& to = view.open({.label = "Outlined draws", .place = rhi::Place::layer});
    steps::shapes(view, to, lobed, ids);
    view.close();
    require(view.asked == Asked{{Look::marks, -1}, {Look::marks, 0}, {Look::marks, -1}}, "A shape has the stock program or that of its host");
    require(count(view, Kind::scene) == 4 && !count(view, Kind::counted), "What hides an object hides its outline too");

    // An object with clusters shows all of its triangles, also those that the camera does not see.
    lists.collect(clusters::Current::Rounds::both);
    const passes::GatheredDraws gathered{lists.now, 2, lists.argumentBytes, lists.own, lists.stand};
    const steps::Shaders stock{lists.scene, true, {}};
    test::RecordedPages<false, true> dense(stock, {.draws = lists.scene.draws, .gathered = &gathered}, 1);
    auto& all = dense.open({.label = "Outlined draws", .place = rhi::Place::layer});
    steps::shapes(dense, all, stock, std::array{0u, 9u, 10u});
    dense.close();
    require(count(dense, Kind::scene) == 3 && !count(dense, Kind::gathered), "An outline follows the clusters that the camera sees");
}

void collected() {
    test::DrawLists lists;
    auto picked = lists.picked();
    const std::array<std::uint32_t, 4> words{256};
    std::vector<Update> changes{{.slot = 0, .draws = {0, 9}, .still = Still::draw, .movers = {10}}};
    picked.changes = changes;
    const passes::pages::Batch batch(words, picked.changes, 256, 1, true);
    const passes::GatheredDraws gathered{lists.now, 2, lists.argumentBytes, lists.own, lists.stand};
    hidden::Plan none;
    passes::visibility::Rounds rounds(lists.now, &picked, none, lists.scene.draws.size(), {});
    const steps::Shaders shaders{lists.scene, false, {}};
    Apart view(shaders, {.draws = lists.scene.draws, .gathered = &gathered}, 1);
    steps::shadowPages(view, shaders, batch, &picked, &rounds);
    view.done();
    require(view.events.ends_with("C0S0G0E0") && count(view, Kind::gathered) == 2, "Each side of a page draws its own clusters");
    require(!lists.now.any(), "The clusters of a page stay for the next pass");
}

void drawOrder() {
    test::DrawLists lists(2);
    passes::DrawOrder order;
    std::ranges::reverse(lists.all); // So that no number is its place in the list, and the order is not that of the numbers.
    const auto group = [&](std::span<const unsigned> ids) { return order.group(ids, lists.scene.draws, lists.scene); };
    const auto stays = [&](std::span<const unsigned> ids) {
        const auto grouped = group(ids);
        return grouped.data() == ids.data() && grouped.size() == ids.size();
    };
    // All draws of these materials, one material after the other.
    const auto follows = [&](std::initializer_list<unsigned> materials) {
        std::vector<unsigned> expected;
        for (const auto material : materials)
            std::ranges::copy_if(lists.all, std::back_inserter(expected), [&](unsigned id) { return lists.scene.draws[id].material == material; });
        return expected.size() == lists.all.size() && std::ranges::equal(group(lists.all), expected);
    };
    require(stays(std::span(lists.all).first(31)), "A short list needs no groups");
    require(follows({0, 1, 2, 4, 5}), "The draws of a material keep their order");
    auto foreign = lists.all;
    foreign.back() = unsigned(lists.scene.draws.size());
    require(stays(foreign), "The loop over the draws reports a number outside of the scene");
    lists.scene.draws.front().material = unsigned(lists.scene.materials.size());
    require(stays(lists.all), "The loop over the draws reports a material outside of the scene");
    lists.scene.draws.front().material = 0;
    lists.scene.materials[0].doubleSided = true;
    lists.scene.materials[5].shader = 0;
    require(follows({1, 2, 4, 0, 5}), "After a refused list the next one is right, and the materials of one program stand together");
    lists.scene.preserveOpaqueOrder = true;
    require(stays(lists.all), "A scene can keep its order");
}

// A crowd in one layer. An adapter binds each material once, whatever the number of robots.
void crowds() {
    for (const unsigned robots : {1u, 7u, 127u}) {
        const test::DrawLists lists(robots);
        const steps::Shaders shaders{lists.scene, true, {}};
        const std::array<std::uint32_t, 4> words{256};
        const std::vector<Update> changes{{.slot = 0, .draws = lists.all}};
        passes::DrawOrder order;
        for (auto* const grouping : {static_cast<passes::DrawOrder*>(nullptr), &order}) {
            Together view(shaders, {.draws = lists.scene.draws, .runs = true, .order = grouping}, 1);
            steps::shadowPages(view, shaders, {words, changes, 256, 1, true}, nullptr, nullptr);
            view.done();
            const unsigned binds = grouping && robots > 1 ? 5 : 13 * robots; // The list of one robot is too short for groups.
            require(count(view, Kind::program) == binds && count(view, Kind::table) == binds, "Another number of materials to bind");
            std::vector<unsigned> drawn;
            for (const auto& call : view.passes.at(0).calls)
                if (call.kind == Kind::scene)
                    drawn.push_back(unsigned(call.what));
            std::ranges::sort(drawn);
            require(drawn == lists.all, "A caster is lost or draws twice");
        }
    }
}

void refusals() {
    const World world;
    const auto shaders = world.shaders();
    const auto layer = [](unsigned number, bool before) { return rhi::Opening{.label = "Test", .place = rhi::Place::layer, .layer = number, .depth = {.before = before}}; };
    Apart view(shaders, world.draws(), 4);
    refuse("A layer goes on with the depth of another frame", [&] { view.open(layer(0, true)); });
    view.finish(0);
    view.open(layer(0, false));
    refuse("Clusters are collected while a layer waits for them", [&] { view.pick(1); });
    view.close();
    refuse("A layer loses what it has of this frame", [&] { view.open(layer(0, false)); });
    refuse("A layer begins before the last one has ended", [&] { view.open(layer(1, false)); });
    view.open(layer(0, true));
    view.close();
    std::vector<Update> save{{.slot = 0, .still = Still::save}};
    refuse("A copy would keep what moves", [&] { view.copy({world.words, save, 256, 4, true}); });
}
} // namespace

int main() try {
    order();
    still();
    solidCasters();
    triangles();
    objectTest();
    marks();
    collected();
    drawOrder();
    crowds();
    refusals();
    std::cout << "Shadow page step tests passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
