// SPDX-License-Identifier: MIT
#include "../../passes/scene-steps.hpp"
#include "draw-lists.hpp"
#include "recorded-view.hpp"
#include <iostream>
#include <tuple>

namespace {
using namespace raysynapse::gpu;
using test::RecordedScene;
using test::require;
namespace steps = passes::scene;
using Call = test::RecordedDraws::Call;
using Kind = test::RecordedDraws::Kind;
using rhi::Look;
namespace transparency = passes::transparency;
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
    raysynapse::render::Scene scene;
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

// The solid surfaces of a camera. 0 is stock and 1 a stock cut-out. 2 and 3 are the same of host shader 0. Host shader 1
// has 4 and no program for its depth. 5 is stock with lobes and 6 is glass. 7 is stock again.
struct Surfaces {
    raysynapse::render::Scene scene;
    std::vector<unsigned> all{0, 1, 2, 3, 4, 5, 6, 7};
    detail::LobeRoute route{2};
    struct Holes {
        bool operator()(unsigned id) const { return id == 1 || id == 3; }
    } holes;
    const steps::Shaders shaders{scene, true, route};
    const passes::mixed::Inputs images{1, 2, 3, {4, 5}};
    passes::mixed::Sequence queue;
    std::optional<passes::mixed::Camera> plan;
    std::optional<passes::mixed::Recording> work;
    std::optional<passes::material::Surfaces> surfaces;
    std::optional<RecordedScene> view;

    // `reads`: something needs the depth before the light.
    explicit Surfaces(bool reads = false, std::vector<std::pair<Look, int>> absent = {}) {
        scene.materials.resize(6);
        scene.materials[1].shader = 0, scene.materials[2].shader = 1;
        scene.materials[3].lobes.anisotropy = .5f, scene.materials[4].lobes.transmission = 1;
        for (const unsigned material : {0u, 0u, 1u, 1u, 2u, 3u, 4u, 5u})
            scene.draws.push_back({.material = material, .firstIndex = 0, .indexCount = 30});
        plan.emplace(passes::mixed::View{.slot = 0, .samples = 1, .raster = {8, 8}, .output = {8, 8}, .points = reads}, images, nullptr, 0);
        work.emplace(queue, *plan, passes::mixed::Binding{});
        surfaces.emplace(*work, passes::material::Mesh{11, 12, 13}, scene, 5, route, std::span<const std::uint8_t>());
        view.emplace(shaders, passes::SceneDraws{.draws = scene.draws});
        view->absent = std::move(absent);
        for (const auto look : {Look::depth, Look::cutDepth, Look::behind})
            view->absent.emplace_back(look, 1);
    }
    [[nodiscard]] auto solids(bool inspect = false, bool joint = false, bool sampled = false) {
        return steps::Solids{*surfaces, [this] { return passes::material::Binding{images, {11, 12, 13}}; }, holes, inspect, joint, sampled};
    }
    // Which look each object of a pass drew with, in the order of the draws.
    [[nodiscard]] static std::vector<std::pair<Look, unsigned>> drawn(const RecordedScene::Pass& pass) {
        std::vector<std::pair<Look, unsigned>> all;
        Look look{};
        for (const auto& call : pass.calls)
            if (call.kind == Kind::program)
                look = Look((call.what - 1) / 1000);
            else if (call.kind == Kind::scene)
                for (unsigned i = 0; i < call.copies; ++i)
                    all.emplace_back(look, unsigned(call.what) + i);
        return all;
    }
};
using Drawn = std::vector<std::pair<Look, unsigned>>;
using steps::Ahead;

// Whatever a view decides and whatever a browser still compiles: each surface gets its light once, and it draws behind a
// depth exactly where that depth is there. Otherwise it would show what hides it, or nothing.
void lightFollowsDepth() {
    const std::vector<std::vector<std::pair<Look, int>>> missing{
        {}, {{Look::behind, 0}}, {{Look::depth, 0}, {Look::cutDepth, 0}}, {{Look::cutDepth, 0}}, {{Look::cutDepth, -1}},
        {{Look::behind, 2}}, {{Look::depth, -1}, {Look::cutDepth, -1}, {Look::behind, -1}, {Look::behind, 2}}};
    for (const auto& absent : missing)
        for (const auto ahead : {Ahead::none, Ahead::cuts, Ahead::all, Ahead::plane})
            for (unsigned flags = 0; flags < 16; ++flags) {
                const bool everyone = flags & 1, joint = flags & 2, sampled = flags & 4, inspect = flags & 8;
                if (inspect && !everyone)
                    continue; // Nothing goes ahead for a view that counts.
                Surfaces lists(false, absent);
                auto& view = *lists.view;
                const auto of = lists.solids(inspect, joint, sampled);
                auto& to = view.open({.label = "Test", .place = rhi::Place::camera});
                std::vector<std::uint8_t> marks(8);
                steps::depth(view, to, of, lists.all, ahead, everyone, &marks);
                steps::depth(view, to, of, lists.all, ahead, everyone);
                view.open({.label = "Light", .place = rhi::Place::camera, .colour = {.before = true}, .depth = {.before = true}});
                (void)lists.work->opaque(lists.images, {}, true);
                transparency::Lists late;
                late.begin();
                auto light = lists.solids(inspect, joint, sampled);
                light.ahead = ahead;
                steps::solid(view, to, light, lists.all, {late, false, false}, nullptr);
                view.close();
                std::array<bool, 8> there{};
                for (const auto& [look, id] : Surfaces::drawn(view.passes.at(0))) {
                    require(!there[id], "A surface writes its depth twice");
                    there[id] = true;
                    require(look == (lists.holes(id) || ahead == Ahead::plane ? Look::cutDepth : Look::depth), "A depth without its holes");
                }
                for (unsigned id = 0; id < 8; ++id)
                    require(marks[id] == (there[id] || id == 6), "The marks promise another depth than the one that draws");
                const auto drawn = Surfaces::drawn(view.passes.at(1));
                require(drawn.size() == 8, "A surface is lost or draws twice");
                for (unsigned id = 0; id < 8; ++id) {
                    const auto [look, object] = drawn[id];
                    const int shader = lists.shaders.lobes.program(lists.scene.materials[lists.scene.draws[id].material]);
                    const bool stock = shader < 0, shades = !std::ranges::contains(view.absent, std::pair(Look::behind, shader));
                    require(object == id, "The light keeps the order of the list");
                    require(look == (inspect                                ? stock && sampled && lists.holes(id) ? Look::cutLayers : Look::layers
                                     : stock && joint && !lists.holes(id)   ? Look::joint
                                     : there[id] && shades                  ? Look::behind
                                     : stock && sampled && lists.holes(id) ? Look::cutSamples
                                                                            : Look::whole),
                            "The light does not fit the depth that is there");
                }
            }
}

// Skin leaves the run after its depth has been asked for. Its program may compile when that of the rest is there, and then
// the rest must not draw behind a depth that the whole run did not get.
void skinLeavesTheRun() {
    for (const bool waits : {false, true}) {
        Surfaces lists;
        lists.scene.materials[4].lobes = {};
        lists.scene.materials[4].lobes.scatter = 1; // Object 6 is skin now, in one run with object 5.
        auto& view = *lists.view;
        if (waits)
            view.waits = {{Look::behind, 6}};
        auto of = lists.solids();
        of.ahead = Ahead::all;
        auto& to = steps::camera(view, "Opaque", lists.work->opaque(lists.images, {}, true), of, lists.all);
        transparency::Lists late;
        late.begin();
        steps::solid(view, to, of, lists.all, {late, false, true}, nullptr);
        view.close();
        view.done();
        require(late.skin == std::vector<unsigned>{6}, "The skin draws with the others");
        const auto drawn = Surfaces::drawn(view.passes.at(0));
        require(std::ranges::contains(drawn, std::pair(Look::depth, 5u)) && std::ranges::contains(drawn, std::pair(Look::behind, 5u)),
                "A surface beside skin draws behind a depth that is not there");
    }
}

// Runs whose solid and cut parts look alike stay one list.
void wholeRuns() {
    Surfaces lists;
    auto& view = *lists.view;
    const auto of = lists.solids();
    auto& to = view.open({.label = "Test", .place = rhi::Place::camera});
    const auto count = [&](Ahead ahead) {
        view.open({.label = "Test", .place = rhi::Place::camera});
        steps::shade(view, to, of, {-1, -1, false}, std::span(lists.all).first(2), ahead);
        view.close();
        return std::ranges::count(view.passes.back().calls, Kind::end, &Call::kind);
    };
    require(count(Ahead::none) == 1 && count(Ahead::all) == 1 && count(Ahead::cuts) == 2, "A run is cut without need");
}

// The depth ahead can draw in groups. What a step asks, what the marks say and the order of the light stay as they are.
void depthGroups() {
    std::vector<unsigned> ids{1};
    for (unsigned id = 8; id < 48; ++id)
        ids.push_back(id);
    const auto run = [&](passes::DrawOrder* order, bool runs = true) {
        Surfaces lists;
        for (unsigned id = 8; id < 48; ++id)
            lists.scene.draws.push_back({.material = id % 2 ? 5u : 0u, .firstIndex = 0, .indexCount = 30});
        auto& view = lists.view.emplace(lists.shaders, passes::SceneDraws{.draws = lists.scene.draws, .runs = runs, .order = order});
        auto of = lists.solids();
        auto& to = view.open({.label = "Test", .place = rhi::Place::camera});
        std::vector<std::uint8_t> marks(lists.scene.draws.size());
        steps::depth(view, to, of, ids, Ahead::all, true, &marks);
        steps::depth(view, to, of, ids, Ahead::all, true);
        view.open({.label = "Light", .place = rhi::Place::camera, .colour = {.before = true}, .depth = {.before = true}});
        (void)lists.work->opaque(lists.images, {}, true);
        transparency::Lists late;
        late.begin();
        of.ahead = Ahead::all;
        steps::solid(view, to, of, ids, {late, false, false}, nullptr);
        view.close();
        return std::tuple(Surfaces::drawn(view.passes.at(0)), Surfaces::drawn(view.passes.at(1)), view.asked, marks);
    };
    passes::DrawOrder order;
    const auto plain = run(nullptr), grouped = run(&order);
    Drawn listed{{Look::cutDepth, 1}}, groups = listed; // 1 has holes.
    for (unsigned id = 8; id < 48; ++id)
        listed.emplace_back(Look::depth, id);
    for (const unsigned first : {8u, 9u})
        for (unsigned id = first; id < 48; id += 2)
            groups.emplace_back(Look::depth, id);
    require(std::get<0>(plain) == listed && std::get<0>(grouped) == groups, "The depth ahead draws one material after the other");
    require(std::get<1>(plain) == std::get<1>(grouped) && std::get<1>(plain).size() == ids.size(), "The light keeps the order of its list");
    require(std::get<2>(plain) == std::get<2>(grouped) && std::get<3>(plain) == std::get<3>(grouped), "Groups change what a step asks or marks");
    require(run(&order, false) == plain, "Without runs the nearest come first");
}

// A question can start a compiler and go through the whole run. So a step asks once, and only for what will draw.
void questions() {
    const auto asked = [](bool light, bool joint, const std::vector<unsigned>& run, int shader = -1) {
        Surfaces lists;
        auto& view = *lists.view;
        const auto of = lists.solids(false, joint);
        auto& to = view.open({.label = "Test", .place = rhi::Place::camera});
        light ? steps::shade(view, to, of, {shader, shader, false}, run, Ahead::all) : steps::depth(view, to, of, run, Ahead::all, false);
        return std::ranges::count(view.asked, std::pair(Look::behind, shader));
    };
    require(asked(false, false, {2, 3}, 0) == 1 && asked(true, false, {2, 3}, 0) == 1 && asked(true, false, {0, 1}) == 1, "A step asks twice for what shades behind a depth");
    require(!asked(false, false, {0, 1}), "Stock surfaces get their depth in any case, so its step has nothing to ask");
    require(!asked(true, true, {0, 7}) && asked(true, true, {0, 1}), "Only the holes of a joint surface shade behind their depth");
}

void cameraDepths() {
    constexpr steps::Early apart{Ahead::cuts, 1}, inside{Ahead::none, 2, true};
    const auto run = [](Surfaces& lists, const steps::Early& early, glm::uvec2 size, bool inspect = false, bool read = true) {
        auto of = lists.solids(inspect);
        steps::cameraDepth(*lists.view, *lists.work, of, {lists.all}, early, size);
        if (lists.plan->view.points)
            lists.work->sample(lists.images, passes::mixed::Reader::points, [] {});
        (void)steps::camera(*lists.view, "Opaque", lists.work->opaque(lists.images, {}, read), of, lists.all);
        lists.view->close();
        lists.view->done();
        return std::pair(of.ahead, of.there);
    };
    const Drawn solid{{Look::depth, 0}, {Look::cutDepth, 1}, {Look::depth, 2}, {Look::cutDepth, 3}, {Look::depth, 5}, {Look::depth, 7}};
    const Drawn cuts{{Look::cutDepth, 1}, {Look::cutDepth, 3}};
    { // A reader needs all of it, whatever the card gains.
        Surfaces lists(true);
        require(run(lists, {}, {1, 1}) == std::pair(Ahead::all, true) && lists.work->hasDepth(), "The depth for a reader is missing");
        const auto& passes = lists.view->passes;
        require(passes.size() == 2 && passes[0].opening.place == rhi::Place::depth && Surfaces::drawn(passes[0]) == solid &&
                    passes[1].opening.depth.before && passes[1].calls.empty(),
                "The light starts from the depth that a reader needed");
    }
    { // A test of hidden objects has left all of it, and nothing reads it after the light.
        Surfaces lists;
        lists.work->stored(lists.images, passes::mixed::Producer::visibility);
        require(run(lists, apart, {8, 8}, false, false) == std::pair(Ahead::all, true) && lists.view->passes.size() == 1 &&
                    lists.view->passes[0].opening.depth.before && !lists.view->passes[0].opening.depth.after,
                "A depth that is there draws again, or outlives its last reader");
    }
    { // 80 triangles stand on these pixels.
        Surfaces few, many;
        require(run(few, apart, {10, 10}) == std::pair(Ahead::all, true) && run(many, apart, {8, 8}) == std::pair(Ahead::cuts, true),
                "Many triangles do not draw twice");
        require(Surfaces::drawn(few.view->passes.at(0)) == solid && Surfaces::drawn(many.view->passes.at(0)) == cuts && !few.work->hasDepth() &&
                    many.view->passes.at(1).opening.depth.before,
                "The depth for the light alone has the wrong surfaces");
    }
    { // In the pass of the camera.
        Surfaces few, many;
        require(run(few, inside, {8, 8}) == std::pair(Ahead::all, false) && run(many, inside, {6, 6}) == std::pair(Ahead::none, false),
                "Another count of triangles");
        require(few.view->passes.size() == 1 && many.view->passes.size() == 1 && Surfaces::drawn(few.view->passes[0]) == solid &&
                    many.view->passes[0].calls.empty() && !few.view->passes[0].opening.depth.before,
                "The pass of the camera begins with that depth");
    }
    Surfaces counted;
    require(run(counted, {Ahead::all}, {8, 8}, true) == std::pair(Ahead::none, false) && counted.view->passes.size() == 1,
            "A view that counts surfaces hides none");
    Surfaces nothing;
    require(run(nothing, {}, {8, 8}) == std::pair(Ahead::none, false) && nothing.view->passes.size() == 1, "A depth that nobody asked for");
}

// Stands for the effect that spreads the light. The effect itself has tests of its own.
struct Spread {
    std::vector<std::string> labels; // Of the card, when it started.
    void record(test::Recorded& gpu, test::Recorded::Recorder&, unsigned slot, std::span<const glm::vec3> profiles, const glm::mat4&, glm::uvec2 area,
                const test::Recorded::Lent& motion, const test::Recorded::Target& picture) {
        require(slot == 2 && profiles.size() == 1 && area == glm::uvec2(8, 6), "The light spreads in another view");
        require(motion.source == test::RecordedView::source(steps::Image::motion) && picture.id == -7, "The light spreads with other images");
        labels = gpu.world->labels;
    }
};
void skinPass() {
    Surfaces lists;
    FrameStats::Pass counts;
    const std::array<unsigned, 1> ids{5};
    test::Recorded gpu;
    const passes::mixed::View camera{.slot = 2, .samples = 1};
    test::RecordedView view(lists.shaders, {.draws = lists.scene.draws}, gpu, camera);
    (void)view.open({.label = "Opaque", .place = rhi::Place::camera});
    Spread spread;
    steps::skin(view, lists.shaders, ids, &counts, spread, std::array{glm::vec3(1)}, glm::mat4(1), {8, 6}, {.id = -7});
    view.done();
    const auto& pass = view.passes.at(1);
    require(pass.opening.place == rhi::Place::skin && pass.opening.colour.before && pass.opening.depth.before && !pass.on &&
                Surfaces::drawn(pass) == Drawn{{Look::skin, 5}} && counts.triangles == 10,
            "Skin draws over the solid surfaces, in a pass of its own");
    require(spread.labels == std::vector<std::string>{"Opaque", "Scattering surfaces"}, "The light spreads before the skin has drawn");
}
} // namespace

int main() try {
    sunMap();
    noCasters();
    wholeList();
    absentProgram();
    oneCamera();
    refusals();
    lightFollowsDepth();
    wholeRuns();
    depthGroups();
    questions();
    cameraDepths();
    skinPass();
    skinLeavesTheRun();
    std::cout << "Scene step tests passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
