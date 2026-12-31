// SPDX-License-Identifier: MIT
#include "../../passes/material.hpp"
#include "draw-lists.hpp"
#include "../../passes/scene-copy.hpp"
#include "../../scatter.hpp"
#include "../../transport.hpp"
#include "recorded.hpp"
#include <iostream>

namespace {
using namespace engine::gpu;
namespace tx = passes::transparency;
namespace mx = passes::mixed;
namespace mr = passes::material;
namespace sc = passes::scatter;
using test::Recorded;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template<class Error = std::invalid_argument, class Test>
void reject(std::string_view reason, Test test) {
    try {
        test();
    } catch (const Error& issue) {
        if (issue.what() == reason)
            return;
        throw;
    }
    throw std::runtime_error("Expected a refused transmission pass");
}

struct Scene {
    engine::render::Scene scene;
    std::array<std::uint8_t, 2> seeing{1, 0}, lobes{1, 0};
    detail::LobeRoute route{2, lobes};

    Scene() {
        scene.materials.resize(7);
        scene.draws.resize(7);
        for (unsigned i = 0; i < 7; ++i) {
            scene.draws[i].material = i;
            scene.materials[i].shader = -1;
        }
        scene.materials[1].shader = scene.materials[3].shader = 0;
        scene.materials[4].shader = scene.materials[6].shader = 1;
        for (auto id : {2, 3, 4})
            scene.materials[id].lobes.transmission = 1;
        scene.materials[5].lobes.scatter = scene.materials[6].lobes.scatter = 1;
    }

    mx::Copies work(tx::Draws opaque, tx::Draws blended = {}) const {
        return mx::copies(scene, opaque, blended, seeing, route, true, true);
    }
};

mx::Camera camera(unsigned slot = 0, unsigned samples = 1) {
    return mx::Camera({.slot = slot, .samples = samples, .raster = {257, 129}, .output = {257, 129}},
                      {1, 2, 3, {4, 5}}, nullptr, 0);
}

void scatterRoutes() {
    Scene data;
    Effects effects;
    constexpr unsigned stock[]{5}, host[]{1}, unsupported[]{6}, clear[]{0};
    data.scene.materials[1].lobes.scatter = 1;
    unsigned queried = 0;
    bool space = true;
    const auto select = [&](tx::Draws opaque, tx::Draws blended = {}, bool enabled = true, bool ready = true) {
        return detail::selectScatter(data.scene, opaque, blended, data.route, effects, enabled, ready,
                                     [&] { ++queried; return space; });
    };
    using enum ScatterMode;
    require(select(clear) == none && select(unsupported) == none && select(host) == edge &&
                select(clear, stock) == edge && select(stock, {}, false) == none && select(stock, {}, true, false) == edge,
            "Only eligible opaque stock materials can request the blur");
    effects.disableLobes = true;
    require(select(stock) == none, "Globally disabled lobes still drew");
    effects.disableLobes = false;
    effects.scatterBlur = false;
    require(select(stock) == edge, "Disabled blur must keep the soft edge");
    effects.scatterBlur = true;
    effects.measurement = Measurement::illuminance;
    require(select(stock) == edge && !queried, "An inactive blur requested scratch");
    effects = {};
    space = false;
    require(select(stock) == edge && queried == 1, "Budget refusal must keep the edge");
    space = true;
    require(select(stock) == blur && queried == 2, "Blur did not recover");

    const auto bytes = detail::scatterBytes(65, 33, 4);
    const auto held = [](unsigned i, bool replacing) {
        require(replacing == (i == 1), "Charged the wrong target for replacement");
        return replacing ? 20u : 45u;
    };
    require(sc::fits(2, false, {65, 33}, 4, 2, bytes + 65, held) &&
                !sc::fits(2, false, {65, 33}, 4, 2, bytes + 64, held) &&
                !sc::fits(2, false, {65, 33}, 4, 2, 0, held) &&
                sc::fits(2, true, {65, 33}, 4, 2, 0, held) && sc::fits(0, false, {65, 33}, 4, 0, 0, held),
            "Wrong shared scattering budget, resident reuse or window exemption");
    reject("Unknown scattering target", [&] { (void)sc::fits(3, false, {65, 33}, 4, 2, bytes, held); });
}

void scatterSchedule() {
    using enum sc::Kernel;
    const sc::Camera live{1, 2, 3};
    for (unsigned samples : {1u, 4u}) {
        for (auto size : {glm::uvec2(1), glm::uvec2(3, 1), glm::uvec2(7, 9), glm::uvec2(65, 33), glm::uvec2(257, 129)}) {
            const auto levels = detail::scatterLevels(size);
            const glm::uvec2 padded{detail::scatterPadded(size.x, size), detail::scatterPadded(size.y, size)};
            const sc::Storage scratch{{4, size, samples, 1}, {5, size, samples, 1},
                                      {sc::Image{6, padded, 1, levels}, sc::Image{7, padded, 1, levels}}};
            for (auto area : {size, glm::uvec2(1), size / 2u + glm::uvec2(1)}) {
                unsigned calls = 0;
                sc::Schedule(live, scratch, size, area, samples).record([&](sc::Step step) {
                    if (calls == 2 * levels) {
                        require(step.kernel == along && step.viewport == area && !step.level,
                                "Combine must load and add at camera resolution");
                    } else {
                        const auto level = calls % levels, axis = calls / levels;
                        const auto divisor = 1u << level;
                        require(step.kernel == (level ? halve : axis ? across : gather) &&
                                    step.axis == axis && step.level == level && level < scratch.light[axis].levels &&
                                    step.viewport == (area + glm::uvec2(divisor - 1)) / divisor &&
                                    glm::all(glm::lessThanEqual(step.viewport, padded / divisor)),
                                "Reduction read or wrote an out-of-range mip");
                    }
                    ++calls;
                });
                require(calls == 2 * levels + 1, "Missing a scattering mip or combine");
            }
        }
    }

    const glm::uvec2 view{65, 33};
    const sc::Storage good{{4, view, 4, 1}, {5, view, 4, 1},
                           {sc::Image{6, {96, 64}, 1, 6}, sc::Image{7, {96, 64}, 1, 6}}};
    unsigned writes = 0;
    const auto submit = [&](const sc::Storage& storage, sc::Camera bound, glm::uvec2 area) {
        bound.check(live);
        sc::Schedule(live, storage, view, area, 4).record([&](auto) { ++writes; });
    };
    reject("Scattering camera attachments changed", [&] { submit(good, {1, 12, 3}, view); });
    reject("Invalid scattering raster or sample count", [&] { submit(good, live, {66, 33}); });
    reject("Invalid scattering raster or sample count", [&] { submit(good, live, {0, 1}); });
    auto bad = good;
    bad.lit.samples = 1;
    reject("Scattering surface must match the camera", [&] { submit(bad, live, view); });
    bad = good;
    bad.light[1].id = 2;
    reject("Missing or overlapping scattering image", [&] { submit(bad, live, view); });
    bad.light[1].id = 0;
    reject("Missing or overlapping scattering image", [&] { submit(bad, live, view); });
    bad = good;
    --bad.light[0].levels;
    reject("Invalid scattering mip storage", [&] { submit(bad, live, view); });
    bad = good;
    --bad.light[1].size.x;
    reject("Invalid scattering mip storage", [&] { submit(bad, live, view); });
    require(!writes, "Refused blur emitted a partial chain");
    submit(good, live, view);
    require(writes == 13, "Retry did not rebuild the complete chain");
}

void reflectionDepth() {
    Scene data;
    static constexpr unsigned ids[]{0, 5};
    const mx::Inputs images{1, 2, 3, {4, 5}};
    const mx::Camera view({.slot = 0, .samples = 4, .raster = {257, 129}, .output = {257, 129}, .points = true},
                          images, nullptr, 0);
    mx::Sequence queue;
    mx::Recording first(queue, view, {});
    const mr::Surfaces pass(first, {11, 12, 13}, data.scene, 4, data.route, data.seeing);
    require(mr::separateDepth(true, false, false) && !mr::separateDepth(false, false, false) &&
                !mr::separateDepth(true, true, false) && !mr::separateDepth(true, false, true),
            "Depth-only eligibility ignored a missing program, layer inspection or joint filtering");
    first.stored(images, mx::Producer::visibility);
    first.stored(images, mx::Producer::partial);
    require(first.needsDepth(), "A whole receiver invalidates reuse for light points");
    unsigned calls = 0;
    const auto points = [&] { ++calls; };
    reject("Lighting requires this camera's stored depth", [&] { first.sample(images, mx::Reader::points, points); });
    auto stale = images;
    ++stale.depth;
    reject("Depth store does not belong to this camera", [&] { first.stored(stale, mx::Producer::fill); });
    first.stored(images, mx::Producer::fill);
    first.sample(images, mx::Reader::points, points);
    require(calls == 1 && first.opaque(images, {}, true).load == engine::gpu::graph::Load::load,
            "Partial depth did not recover through the replacement store");
}

void materialPasses() {
    Scene data;
    static constexpr unsigned ids[]{0, 3, 1, 4, 5, 6, 2};
    const mr::Binding live{{1, 2, 3, {4, 5}}, {11, 12, 13}};
    const auto view = camera();
    mx::Sequence queue;
    mx::Recording first(queue, view, {});
    mr::Surfaces pass(first, live.mesh, data.scene, 4, data.route, data.seeing);
    std::vector<std::uint8_t> marks(7);
    std::vector<unsigned> draws;
    const auto masked = [](unsigned id) { return id == 5; };
    const unsigned solid = 10, cut = 20;
    const auto choose = [&](auto, mr::Program program) {
        return program.host < 0 ? mr::DepthPrograms<unsigned>{&solid, &cut} : mr::DepthPrograms<unsigned>{};
    };
    const auto depth = [&](auto batch, unsigned choice, mr::Program) {
        for (auto id : batch)
            draws.push_back(choice + id);
    };
    const auto shade = [&](auto batch, mr::Program) { draws.insert(draws.end(), batch.begin(), batch.end()); };
    tx::Lists late;
    late.begin();
    reject<std::logic_error>("Stale or out-of-order camera recording", [&] {
        pass.opaque(live, ids, late, true, true, shade);
    });
    auto bad = live;
    bad.images.depth = 19;
    reject("Geometry uses stale camera attachments", [&] {
        pass.depth(bad, ids, masked, nullptr, choose, depth);
    });
    bad = live;
    bad.mesh.indices = 17;
    reject("Missing, overlapping or stale material streams", [&] {
        pass.depth(bad, ids, masked, nullptr, choose, depth);
    });
    auto overlapping = live;
    overlapping.mesh.instances = overlapping.mesh.vertices;
    reject("Missing, overlapping or stale material streams", [&] {
        mr::Surfaces(first, overlapping.mesh, data.scene, 4, data.route, data.seeing)
            .depth(overlapping, ids, masked, nullptr, choose, depth);
    });
    pass.depth(live, ids, masked, &marks, choose, depth);
    require(draws.empty() && marks == std::vector<std::uint8_t>{1, 0, 1, 1, 0, 1, 0},
            "Receiver discovery drew geometry or lost glass");
    pass.depth(live, ids, masked, nullptr, choose, depth);
    require(draws == std::vector<unsigned>{10, 25}, "Host refusal, cutoff or transmissive depth changed");
    // One kind of program alone leaves the other draws to the pass that shades them, and says so.
    for (const auto& [some, drawn, marked] : {std::tuple{mr::DepthPrograms<unsigned>{&solid, nullptr}, 10u, 0u},
                                              std::tuple{mr::DepthPrograms<unsigned>{nullptr, &cut}, 25u, 5u}}) {
        static constexpr unsigned pair[]{0, 5};
        const auto only = [&](auto, mr::Program) { return some; };
        draws.clear();
        marks.assign(marks.size(), 0);
        pass.depth(live, pair, masked, &marks, only, depth);
        require(draws.empty() && marks[marked] && !marks[5 - marked], "A mark promises depth that no program writes");
        pass.depth(live, pair, masked, nullptr, only, depth);
        require(draws == std::vector<unsigned>{drawn}, "A draw used the depth program of another kind");
    }
    draws = {10, 25};
    static constexpr unsigned clear[]{0, 5};
    require(pass.covers(true, clear, clear, {}) && !pass.covers(true, ids, ids, {}) &&
                !pass.covers(true, clear, {}, {}) && !pass.covers(true, clear, clear, clear) && !pass.covers(false, clear, clear, {}),
            "Reflection depth must match the view without readers, thin pieces or panes");

    first.stored(live.images, mx::Producer::visibility);
    (void)first.opaque(live.images, {}, true);
    reject<std::runtime_error>("Pipeline refused", [&] {
        pass.opaque(live, ids, late, true, true, [](auto, auto) { throw std::runtime_error("Pipeline refused"); });
    });
    reject<std::logic_error>("Stale or out-of-order camera recording", [&] { (void)first.output(live.images, 99); });
    mx::Recording second(queue, view, {});
    reject<std::logic_error>("Stale or out-of-order camera recording", [&] {
        pass.depth(live, ids, masked, nullptr, choose, depth);
    });
    mr::Surfaces retry(second, live.mesh, data.scene, 4, data.route, data.seeing);
    late.begin();
    draws.clear();
    (void)second.opaque(live.images, {}, true);
    // A tile renderer can write depth in the same pass as the color.
    retry.depth(live, ids, masked, nullptr, choose, depth);
    reject("Missing, overlapping or stale material streams", [&] { retry.opaque(bad, ids, late, true, true, shade); });
    retry.opaque(live, ids, late, true, true, shade);
    require(draws == std::vector<unsigned>{10, 25, 0, 4, 6} && late.glass == std::vector<unsigned>{3, 2} &&
                late.readers == std::vector<unsigned>{1} && late.skin == std::vector<unsigned>{5},
            "Repeated camera changed shader order or held a surface twice");
    reject<std::logic_error>("Opaque materials already recorded", [&] {
        retry.opaque(live, ids, late, true, true, shade);
    });
    (void)second.output(live.images, 99);
    second.seal(true);

    mx::Recording packed(queue, view, {});
    mr::Surfaces native(packed, live.mesh, data.scene, 0, data.route, data.seeing);
    (void)packed.opaque(live.images, {}, true);
    unsigned calls = 0;
    native.opaque(live, clear, late, true, true, [&](auto run, auto) {
        require(std::ranges::equal(run, clear), "Native dispatcher lost its material group");
        ++calls;
    });
    require(calls == 1, "Native batch was split");

    // Without a copy nothing waits for one. Finish::layers draws every surface where it stands.
    mx::Recording counted(queue, view, {});
    mr::Surfaces plain(counted, live.mesh, data.scene, 4, data.route, data.seeing);
    late.begin();
    draws.clear();
    (void)counted.opaque(live.images, {}, true);
    plain.opaque(live, ids, late, false, false, shade);
    require(draws == std::vector<unsigned>(std::begin(ids), std::end(ids)) && late.glass.empty() && late.readers.empty() &&
                late.skin.empty(),
            "A view without a copy held a surface back");
    (void)tx::Sequence({}, late);
}

// What one pass of the camera draws, and what it leaves out.
void solids() {
    struct { std::vector<unsigned> features, remainders; } thin;
    const auto drawn = [&](bool foreground, bool fogged, bool misty) {
        std::string order;
        mr::solids(thin, foreground, fogged, misty, [&] { order += "surfaces "; }, [&](bool marked) { order += marked ? "strips " : "rest "; },
                   [&] { order += "sky "; }, [&] { order += "fog"; }, [&] { order += "mist"; });
        return order;
    };
    require(drawn(false, false, false) == "surfaces sky ", "A view without thin draws or air draws some");
    thin = {{1}, {2}};
    require(drawn(false, true, true) == "surfaces rest strips sky fog", "Fog holds the far air, and nothing solid may come after the sky");
    require(drawn(true, false, true) == "surfaces rest sky mist", "Strips of the foreground wait for the finished picture");
}

// Blended surfaces keep their order, whatever program draws them.
void blending() {
    Scene s;
    mx::Sequence queue;
    const auto plan = camera();
    mx::Recording work(queue, plan, {});
    std::vector<engine::render::Instance> instances(7);
    for (auto& instance : instances)
        instance.detail.w = 0;
    instances[1].detail.w = instances[2].detail.w = 2;
    static constexpr unsigned ids[]{0, 5, 3, 1, 2, 4};
    const auto drawn = [&](std::size_t programs, bool apart) {
        const mr::Surfaces pass(work, {11, 12, 13}, s.scene, programs, s.route, s.seeing);
        std::string order;
        const auto add = [&](mr::Draws run) {
            for (auto id : run)
                order += char('0' + id);
        };
        pass.blended(mr::Draws(ids), std::span(std::as_const(instances)), apart, [&](mr::Draws run) { order += "e", add(run), order += ' '; },
                     [&](mr::Draws run, mr::Program program) { order += std::to_string(program.shader), order += ':', add(run), order += ' '; });
        return order;
    };
    require(drawn(0, false) == "-1:053124 ", "A backend that picks a program for each draw gets one run");
    require(drawn(0, true) == "-1:053 e12 -1:4 ", "Emitters left their place");
    const auto all = drawn(4, true);
    require(all.find("e12 ") != std::string::npos && all.find("5") < all.find("3") && all.find("3") < all.find("e12") && all.find("e12") < all.find(":4"),
            "Programs changed the order of blended surfaces");
}

// The capture for reflections, with the draws of `Scene`: 0 and 5 are solid, 1 sees what is behind it, 3 is glass.
void captures() {
    Scene data;
    struct Packet {
        struct { unsigned index = UINT32_MAX; } mirror;
        struct { unsigned width = 257, height = 129; } temporal;
        std::vector<unsigned> mirrorDraws{6}, opaque, receivers, panes;
        bool captureFront() const { return !receivers.empty() || !panes.empty(); }
    } packet;
    const mr::Binding live{{1, 2, 3, {4, 5}}, {11, 12, 13}};
    const mx::Camera pointless = camera(), pointed({.slot = 1, .samples = 1, .raster = {257, 129}, .output = {257, 129}, .points = true},
                                                   {1, 2, 3, {4, 5}}, nullptr, 0);
    mx::Sequence queue;
    engine::gpu::test::DrawLists lists;
    const auto picked = lists.picked();
    detail::ReceiverDraws parts;
    std::string order;
    bool kept = false;
    // `ahead` has a depth program. `seen` says that the view has drawn a first depth.
    const auto run = [&](const mr::CaptureOptions& has, std::vector<unsigned> ahead, bool seen = false, bool small = true) {
        mx::Recording work(queue, has.points ? pointed : pointless, {});
        if (seen)
            work.stored(live.images, mx::Producer::visibility);
        const mr::Surfaces pass(work, live.mesh, data.scene, 4, data.route, data.seeing);
        lists.test(hidden::BOTH, 1);
        engine::gpu::passes::visibility::Rounds rounds(lists.now, &picked, lists.plan, lists.scene.draws.size(), {true, true});
        rounds.camera();
        order.clear();
        const auto name = [&](mr::Draws ids) {
            for (const auto id : ids)
                order += char('0' + id);
            order += lists.now.any() ? " " : "~ "; // Without the lists of the camera.
        };
        std::vector<engine::render::Draw> triangles(7, {.indexCount = small ? 3u : 300000u});
        const auto made = pass.capture(packet, packet.opaque, triangles, parts, rounds, has,
            [&](mr::Target target, const auto& emit, const auto& keeps) {
                kept = keeps();
                order += target == mr::Target::mirror ? "[" : "{";
                emit(order);
                order += target == mr::Target::mirror ? "]" : "}";
            },
            [&](auto&, mr::Target target) { order += target == mr::Target::mirror ? "m:" : "f:"; },
            [&](auto&, mr::Draws ids, std::vector<std::uint8_t>* marks) {
                if (!marks)
                    return order += 'd', name(ids);
                for (const auto id : ahead)
                    marks->at(id) = 1;
            },
            [&](auto&, mr::Draws ids, mr::Capture how) { order += "mwlb"[unsigned(how)], name(ids); }, [&](auto&) { order += 's'; });
        if (made != mx::Producer::none)
            work.stored(live.images, made);
        return made;
    };
    const auto is = [&](std::string_view wanted, const char* message) {
        if (order != wanted)
            throw std::runtime_error(std::string(message) + ": " + order);
    };
    using enum mx::Producer;
    packet.opaque = {0, 1, 3, 5};
    require(run({}, {}) == none && !kept, "An empty capture promises depth");
    is("{}", "An empty capture draws");
    require(run({}, {}, true) == none && kept, "An empty capture drops the first depth of its view");

    // Without programs for depth alone everything draws whole.
    packet.receivers = {1, 5};
    require(run({}, {0, 5}) == partial, "Whole draws promise depth");
    is("{f:w0135 w }", "Without split programs");
    // 0 reflects nothing and 5 stands behind its own depth, which comes before any colour.
    require(run({.split = true, .covers = true}, {0, 5}) == partial, "A surface that looks behind itself fits the camera");
    is("{f:d0 d5 w13 b5 w }", "Depth before the colour");
    run({.split = true}, {0, 5}, false, false);
    is("{f:d0 w13 l5 w }", "Depth once where triangles are small");
    run({.split = true, .always = true}, {0, 5}, false, false);
    is("{f:d0 d5 w13 b5 w }", "Depth first on a tiled renderer");
    run({.split = true}, {0, 5}, true, false);
    is("{f:w13 b5 w }", "The first depth is there");

    // What the camera can go on with.
    packet.opaque = {0, 5}, packet.receivers = {5};
    require(run({.split = true, .covers = true}, {0, 5}) == reflection && kept, "The camera repeats a whole depth");
    require(run({.split = true}, {0, 5}) == partial && !kept, "A view that cannot start from depth keeps it");
    require(run({.points = true, .split = true, .covers = true}, {0}) == partial && kept, "A light point stands on a whole draw");
    require(run({.points = true, .split = true, .covers = true}, {0, 5}) == reflection, "Light points repeat a depth of their own");
    packet.panes = {3};
    require(run({.split = true, .covers = true}, {0, 5}) == partial && !kept, "The camera starts behind a pane");
    is("{f:d0 d5 w b5 w3 }", "Panes come last");

    // The mirror has a list of its own and its sky, in a pass of its own or beside the surfaces.
    packet.mirror.index = 0, packet.panes = {};
    require(run({.split = true, .covers = true}, {0, 5}) == reflection, "The mirror took the depth of the camera");
    is("[m:m6~ s]{f:d0 d5 w b5 w }", "A mirror first");
    require(run({.split = true, .covers = true, .joined = true}, {0, 5}, true) == none, "Another depth went to the camera");
    is("[m:m6~ sf:d0 d5 w b5 w ]", "One pass with a depth of its own");
}

// The layers view reports the soft edge on every API, because its picture has no light to blur.
void layersView() {
    Scene s;
    static constexpr unsigned ids[]{0, 3, 1, 4, 5, 6, 2};
    engine::gpu::Effects effects;
    const auto mode = [&] {
        return detail::selectScatter(s.scene, ids, {}, s.route, effects, true, true, [] { return true; });
    };
    require(mode() == engine::gpu::ScatterMode::blur, "The test has no surface to blur");
    effects.finish.debug = engine::gpu::Finish::layers;
    require(mode() == engine::gpu::ScatterMode::edge, "The layers view blurs");
}

// What the capture for reflections draws ahead of its program.
void capture() {
    using engine::render::Draw;
    const std::vector<Draw> draws(4, Draw{.indexCount = 300});
    static constexpr unsigned opaque[]{0, 1, 2, 3}, shiny[]{1, 2};
    detail::ReceiverDraws parts;
    parts.ahead = {9, 9};
    const auto mark = [](std::vector<std::uint8_t>& ahead) {
        require(ahead == std::vector<std::uint8_t>(4, 0), "The marks of the last view stayed");
        ahead = {1, 1, 0, 1}; // Draw 2 has no program for depth alone.
    };
    const auto plan = [&](glm::uvec2 size, bool stored, bool always) {
        return mr::Front::prepare(parts, opaque, shiny, draws, draws.size(), size, stored, always, mark);
    };
    // One draw of 100 triangles can reflect behind its depth. The limit is two triangles a pixel.
    const auto large = plan({10, 6}, false, false);
    require(parts.depth == std::vector<unsigned>{0, 3} && parts.behind == std::vector<unsigned>{1} &&
                parts.whole == std::vector<unsigned>{2},
            "A surface went to the wrong part of the capture");
    require(large.fill && large.first, "Large triangles pay for their depth");
    const auto small = plan({10, 5}, false, false);
    require(small.fill && !small.first, "Small triangles went through twice");
    const auto tiled = plan({10, 5}, false, true);
    require(tiled.fill && tiled.first, "An API that always gains lost its depth");
    const auto stored = plan({10, 5}, true, false);
    require(!stored.fill && stored.first, "Depth that is there was drawn again");
}

void routes() {
    Scene s;
    static constexpr unsigned ids[]{0, 3, 1, 4, 5, 6, 2};
    tx::Lists late;
    late.begin();
    std::vector<unsigned> solids;
    const auto rest = late.partition(ids, solids, s.scene, s.route, s.seeing, true, true, true);
    require(rest.data() == solids.data() && solids == std::vector<unsigned>{0, 4, 6}, "Unsupported host lobes");
    require(late.glass == std::vector<unsigned>{3, 2} && late.readers == std::vector<unsigned>{1} &&
                late.skin == std::vector<unsigned>{5}, "Readers that also transmit belong with glass");
    tx::Lists runs;
    runs.begin();
    for (auto id : ids) {
        const auto shader = s.route.program(s.scene.materials[id]);
        const tx::Draws run(&id, 1);
        if (!runs.holdReader(run, shader, s.scene, s.route, s.seeing) && s.route.lobed(shader))
            detail::holdLobes(run, s.scene, &runs.glass, s.route.host(shader) < 0 ? &runs.skin : nullptr,
                              [](auto) {});
    }
    require(runs.glass == late.glass && runs.readers == late.readers && runs.skin == late.skin, "Run and list routes diverged");
    std::array<engine::render::Instance, 7> instances{};
    for (auto& instance : instances)
        instance.world = glm::mat4(1);
    for (auto& draw : s.scene.draws) {
        draw.minimum = glm::vec3(-.05f);
        draw.maximum = glm::vec3(.05f);
    }
    const tx::Projection view{s.scene, instances, glm::mat4(1), {100, 100}};
    detail::VolumeFrame gas;
    for (const float d : {40.f, 20.f, 10.f, 4.f})
        gas.jobs.push_back({.visible = true, .rect = {{40, 40}, {60, 60}}, .distance = d});
    static constexpr unsigned blend[]{0, 1};
    const auto distance = [](unsigned id) { return id == 0 ? 30.f : id == 1 ? 8.f : id == 3 ? 25.f : 10.f; };
    const auto order = [&] { return late.beforeCopy(s.work(ids, blend), gas, blend, view, s.seeing, s.route, distance); };
    require(order().jobs == 1, "A nearer pane pulled smoke in front of a far pane into its snapshot");
    instances[3].world[3].x = -.75f; // The far pane no longer covers the smoke.
    const auto prefix = order();
    require(prefix.jobs == 3 && prefix.surfaces == 1, "A disjoint pane still blocked smoke or its background");
    std::vector<unsigned> calls;
    const auto draw = [&](auto run) { for (auto id : run) calls.push_back(id); };
    const auto smoke = [&](auto first, auto end) {
        for (auto i = first; i < end; ++i)
            calls.push_back(unsigned(i + 10));
    };
    prefix.draw(blend, gas, distance, draw, smoke);
    calls.push_back(99); // Opaque copy and pane.
    prefix.finish(blend, gas, distance, draw, smoke);
    require(calls == std::vector<unsigned>{10, 0, 11, 99, 12, 1, 13},
            "Smoke and blended surfaces must each draw once in distance order across the split");
    // A foreground blend over a distant left pane must stay out of the
    // copy for the right plume. A blended reader on the left also stays late.
    instances[0].world[3].x = -.75f;
    const auto farther = [](unsigned id) { return id == 3 ? 50.f : id == 0 ? 30.f : 10.f; };
    const auto isolate = [&] { return late.beforeCopy(s.work(ids, blend), gas, blend, view, s.seeing, s.route, farther); };
    require(isolate().jobs == 3 && !isolate().surfaces, "An unrelated flame put a blend behind its window");
    s.scene.materials[0].shader = 0;
    require(isolate().jobs == 3 && !isolate().surfaces, "Unrelated water hid a flame behind glass");
    gas.jobs.front().rect = {{5, 40}, {20, 60}};
    require(isolate().jobs == 2, "A distant plume in front of its window hid a separate plume");
    s.scene.materials[0].shader = -1;
    instances[3].world[3].x = -.9f;
    require(isolate().jobs == 2 && !isolate().surfaces, "A blend passed smoke waiting for its window");
    instances[3].world[3].x = .75f;
    require(isolate().jobs == 3 && isolate().surfaces == 1, "A blend passed farther smoke");
    gas.jobs.front().rect = {{5, 40}, {45, 60}};
    require(isolate().jobs == 3, "Smoke beside a pane hid a flame behind it");
    gas.jobs.front().rect = {{40, 40}, {60, 60}};
    late.begin();
    require(late.skin.empty() && late.readers.empty() && late.glass.empty(), "A retry kept previous draw IDs");
    require(late.partition(ids, solids, s.scene, s.route, s.seeing, false, false, false).data() == ids,
            "Disabled path copied the opaque list");
    require(!late.beforeCopy({}, gas, blend, view, s.seeing, s.route, distance).jobs, "Smoke moved without readers");
    constexpr unsigned pane[]{2};
    const auto blended = late.beforeCopy(s.work({}, pane), gas, pane, view, s.seeing, s.route, distance);
    require(blended.jobs == 3 && !blended.surfaces, "Blended glass must see smoke behind it, not at its own depth");
    instances[2].world[3].x = .75f;
    require(!late.beforeCopy(s.work({}, pane), gas, pane, view, s.seeing, s.route, distance).jobs,
            "An unrelated blended pane moved a volume to the snapshot");
}

// Every pair of overlapping smoke and blend draws must retain its order
// through the split. Sweep the left and right box assignments, including
// a full-width box, ties and a foreground surface over the distant smoke.
void ordering() {
    Scene s;
    tx::Lists late;
    late.glass = {2};
    constexpr unsigned pane[]{2}, blend[]{0, 5};
    std::array<engine::render::Instance, 7> instances{};
    for (auto& instance : instances)
        instance.world = glm::mat4(1);
    const tx::Projection view{s.scene, instances, glm::mat4(1), {100, 100}};
    const auto place = [&](unsigned id, int region) {
        auto& draw = s.scene.draws[id];
        draw.minimum = {region == 1 ? .4f : -.6f, -.1f, 0};
        draw.maximum = {region == 0 ? -.4f : .6f, .1f, 0};
        return view.project(id);
    };
    (void)place(2, 1);
    detail::VolumeFrame gas;
    gas.jobs.resize(2);
    for (auto& job : gas.jobs)
        job.visible = true;
    gas.jobs[0].distance = 40;
    gas.jobs[1].distance = 20;
    const auto copies = s.work(pane, blend);
    for (unsigned code = 0; code < 81; ++code) {
        gas.jobs[0].rect = place(1, code % 3);
        gas.jobs[1].rect = place(3, code / 3 % 3);
        (void)place(0, code / 9 % 3);
        (void)place(5, code / 27);
        for (int far = 10; far <= 50; far += 10)
            for (int near = 10; near <= far; near += 10) {
                const auto distance = [&](unsigned id) { return float(id == 2 ? 10 : id == 0 ? far : near); };
                const auto prefix = late.beforeCopy(copies, gas, blend, view, s.seeing, s.route, distance);
                for (std::size_t j = 0; j < gas.jobs.size(); ++j)
                    for (std::size_t i = 0; i < std::size(blend); ++i) {
                        const auto& job = gas.jobs[j];
                        if (!view.overlaps(blend[i], job.rect))
                            continue;
                        const bool earlyBlend = i < prefix.surfaces;
                        const bool earlySmoke = prefix.jobs & (1u << j);
                        require(earlyBlend == earlySmoke || earlyBlend == (distance(blend[i]) > job.distance),
                                "The copy reversed two overlapping draws");
                    }
            }
    }
}

void versions() {
    Scene s;
    constexpr unsigned ordinary[]{0, 4}, reader[]{1}, glass[]{2}, both[]{1, 2};
    for (auto samples : {1u, 4u}) {
        tx::Lists late;
        const auto check = [&](tx::Draws opaque, tx::Draws blended, std::string_view expected) {
            late.begin();
            const auto copies = s.work(opaque, blended);
            std::vector<unsigned> solids;
            (void)late.partition(opaque, solids, s.scene, s.route, s.seeing, true, copies.first, false);
            tx::Sequence sequence(copies, late);
            const auto view = camera(1, samples);
            std::string trace;
            unsigned color = 11, snapshot = 0;
            const auto current = [&] { return tx::Binding{1, 2, 6, copies.distance ? 7u : 0u}; };
            sequence.record(view, current, [&](tx::Version version, bool distance) {
                require((version == tx::Version::opaque) == (color == 11) && distance == copies.distance,
                        "Wrong source or distance copy");
                snapshot = color;
                trace += 'C';
            }, [&](tx::Draws ids, tx::Version version) {
                require(ids.front() == 1 && snapshot == 11 && version == tx::Version::opaque, "Background saw itself");
                color = 17;
                trace += 'R';
            }, [&](tx::Draws ids, tx::Version version) {
                require(ids.front() == 2 && snapshot == color && (version == tx::Version::afterReaders) == (color == 17),
                        "Glass read a stale snapshot");
                trace += 'G';
            });
            if (copies.blendedDistance || copies.blendedGlass)
                require(snapshot == color, "Blended reader needs the updated scene");
            require(late.writesDepth() == (trace.find_first_of("RG") != std::string::npos),
                    "Only opaque readers and glass replace the smoke depth");
            require(trace == expected && sequence.twice == (std::ranges::count(trace, 'C') == 2),
                    "Unexpected transmission trace");
        };
        check(ordinary, ordinary, "");
        check(reader, {}, "CR");
        check(glass, {}, "CG");
        check(both, {}, "CRCG");
        check(reader, reader, "CRC");
        check(reader, glass, "CRC");
        check({}, reader, "C");
        check({}, glass, "C");
    }
}

// The whole of what lies in front of the solid scene. Glass 2 at 10 looks at blended 0 at 50 and 5 at 5. The smoke stands
// at 40 and 7.
void layered() {
    Scene s;
    std::array<engine::render::Instance, 7> instances{};
    for (auto& instance : instances)
        instance.world = glm::mat4(1);
    for (auto& draw : s.scene.draws)
        draw.minimum = glm::vec3(-.5f), draw.maximum = glm::vec3(.5f);
    const tx::Projection view{s.scene, instances, glm::mat4(1), {100, 100}};
    detail::VolumeFrame gas;
    gas.jobs.resize(2);
    for (auto& job : gas.jobs)
        job.visible = true, job.rect = {{0, 0}, {100, 100}};
    gas.jobs[0].distance = 40, gas.jobs[1].distance = 7;
    const auto plan = camera(1);
    const auto drawn = [&](std::vector<unsigned> opaque, std::vector<unsigned> blended, bool smoke) {
        tx::Lists late;
        late.begin();
        const auto copies = s.work(opaque, blended);
        std::vector<unsigned> solids;
        (void)late.partition(opaque, solids, s.scene, s.route, s.seeing, true, copies.first, false);
        std::string order;
        const auto distance = [](unsigned id) { return id == 0 ? 50.f : id == 5 ? 5.f : 10.f; };
        tx::Sequence(copies, late).layers(plan, view, blended, smoke ? &gas : nullptr, s.seeing, s.route, distance,
            [&] { return tx::Binding{1, 2, 6, copies.distance ? 7u : 0u}; }, [&](tx::Version, bool) { order += 'C'; },
            [&](tx::Draws, tx::Version) { order += 'R'; }, [&](tx::Draws, tx::Version) { order += 'G'; },
            [&](tx::Draws ids) {
                require(!ids.empty(), "A backend opened a pass for nothing");
                for (const auto id : ids)
                    order += char('0' + id);
            },
            [&](std::size_t from, std::size_t to) { order += "s" + std::to_string(from) + "-" + std::to_string(to) + " "; },
            [&] { order += '!'; }, [&] { order += '|'; });
        return order;
    };
    const auto is = [&](const std::string& order, std::string_view wanted, const char* message) {
        if (order != wanted)
            throw std::runtime_error(std::string(message) + ": " + order);
    };
    is(drawn({0}, {}, false), "|", "A view with nothing in front draws");
    is(drawn({0}, {0, 5}, false), "|05", "Blended surfaces split without smoke");
    is(drawn({0}, {0, 5}, true), "|0s0-2 5", "Smoke lost its place among blended surfaces");
    is(drawn({2}, {}, false), "CG|", "Glass sees a copy of the solid scene");
    // What stands behind the glass is in its copy, and the depth that the smoke has read is an old one afterwards.
    is(drawn({2}, {0, 5}, true), "0s0-1 CG!|s1-2 5", "The copy misses what stands behind the glass");
    is(drawn({1, 2}, {}, false), "CRCG|", "Glass misses what sees the background");
}

void mips() {
    using Size = rhi::Extent;
    constexpr Size full{32, 18}, small{17, 9};
    constexpr std::array<Size, 6> scaled{{small, {9, 5}, {5, 3}, {3, 2}, {2, 1}, {1, 1}}};
    constexpr std::array<Size, 5> fitted{{small, {8, 4}, {4, 2}, {2, 1}, {1, 1}}};
    unsigned steps = 0;
    const auto check = [&](const tx::Pyramid& chain, std::span<const Size> sizes, bool paired) {
        require(chain.paired == paired, "Motion pair uses incompatible destination size");
        chain.record([&](tx::Level level) {
            require(steps < sizes.size() && level.index == steps && level.extent == sizes[steps],
                    "Wrong mip extent or write order");
            const auto prior = sizes[steps ? steps - 1 : 0];
            require(level.last == ((prior.width - 1) | ((prior.height - 1) << 16)), "Tap reached uninitialized texel");
            require(level.paired == (paired && !steps), "Motion was downsampled or omitted");
            ++steps;
        });
        require(steps == sizes.size(), "Missing mip");
        steps = 0;
    };
    check(tx::Pyramid(full, small, scaled.size(), full), scaled, true);
    check(tx::Pyramid(full, small, scaled.size(), small), scaled, false);
    check(tx::Pyramid(small, small, fitted.size()), fitted, false);
    constexpr std::array<Size, 1> single{{{1, 1}}};
    check(tx::Pyramid({1, 1}, {1, 1}, 1, {1, 1}), single, true);
    const auto attempt = [&](Size allocation, Size view, unsigned count, Size motion = {}) {
        tx::Pyramid(allocation, view, count, motion).record([&](auto) { ++steps; });
    };
    constexpr auto dimensions = "Invalid scene copy viewport or mip chain";
    reject(dimensions, [&] { attempt(full, {}, 6); });
    reject(dimensions, [&] { attempt(small, full, 5); });
    reject(dimensions, [&] { attempt(full, small, 5); });
    reject(dimensions, [&] { attempt({65537, 1}, small, 17); });
    reject("Mismatched transmission motion extent", [&] { attempt(full, small, 6, {15, 7}); });
    require(!steps, "Rejected copy began rendering");
}

void refusals() {
    Scene s;
    constexpr unsigned ids[]{1, 2};
    const auto copies = s.work(ids);
    const auto view = camera();
    tx::Lists late;
    late.begin();
    late.readers = {1};
    late.glass = {2};
    reject("Opaque readers require a scene snapshot", [&] { (void)tx::Sequence({}, late); });
    unsigned commands = 0;
    const auto draw = [&](auto, auto) { ++commands; };
    const auto bind = [&](tx::Binding value) {
        tx::Sequence(copies, late).record(view, [&] { return value; }, draw, draw, draw);
    };
    for (unsigned i = 0; i < 6; ++i)
        reject("Snapshot overlaps a camera attachment", [&] { bind({0, 2, i, 7}); });
    reject("Snapshot overlaps a camera attachment", [&] { bind({0, 2, 6, 6}); });
    reject("Missing background distance image", [&] { bind({0, 2, 6, 0}); });
    reject("Snapshot belongs to another camera", [&] { bind({1, 2, 6, 7}); });
    reject("Snapshot belongs to another camera", [&] { bind({0, 9, 6, 7}); });
    require(!commands, "Invalid bindings issued commands");

    tx::Binding actual{0, 2, 6, 7};
    const auto current = [&] { return actual; };
    tx::Sequence first(copies, late);
    reject<std::logic_error>("Transmission bindings changed during recording", [&] {
        first.record(view, current, draw, [&](auto, auto) { ++commands; actual.color = 9; }, draw);
    });
    require(commands == 2, "Replaced image reached a second writer");
    reject<std::logic_error>("Stale transmission attempt", [&] { first.record(view, current, draw, draw, draw); });
    tx::Sequence aborted(copies, late);
    late.begin();
    reject<std::logic_error>("Stale transmission attempt", [&] { aborted.record(view, current, draw, draw, draw); });
    require(commands == 2, "A failed attempt survived a retry");
    late.readers = {1};
    late.glass = {2};
    tx::Sequence(copies, late).record(view, current, draw, draw, draw);
    require(commands == 6, "Fresh attempt did not finish");
}
// The copy itself: which program reads and writes which level, and what a view keeps between two frames.
void sceneCopy() {
    using Copy = tx::SceneCopy<Recorded>;
    Recorded gpu;
    Copy copy;
    copy.add(gpu, 2, 1, true, true, true);
    copy.add(gpu, 2, 4, false, false, true);
    require(gpu.kernels == 7 && !gpu.alive(), "A pipeline without glass made images, or a program twice");
    require(Copy::bytes({64, 32}, false) == (64 * 32 + 32 * 16 + 16 * 8 + 8 * 4 + 4 * 2 + 2 + 1) * 8 &&
                Copy::bytes({64, 32}, true) - Copy::bytes({64, 32}, false) == 64 * 32 * 4,
            "The copy reports other memory than it takes");
    const auto shape = [](int id, bool four, rhi::Texel texel = rhi::Texel::filtered) {
        return Recorded::Source{.id = id, .texel = four ? rhi::Texel::exact : texel, .samples = four ? 4u : 1u};
    };
    const auto lend = [&](unsigned samples, bool travels) {
        const bool four = samples > 1;
        Copy::Loans lent{.frame = {-1}, .colour = {shape(-2, four)}, .motion = {shape(-3, four)},
                         .depth = {shape(-4, four, rhi::Texel::exact)}};
        if (travels)
            lent.travel = Recorded::Lent{{-5}, true}, lent.beside = {-5, rhi::Format::rgba16f};
        return lent;
    };
    const auto record = [&](unsigned view, unsigned samples, const Copy::Picture& to, rhi::Extent viewport, rhi::Extent motion,
                            bool distance) {
        Recorded::Recorder recorder(gpu);
        const tx::Pyramid chain(to.size, viewport, to.levels, motion);
        copy.record(gpu, recorder, view, samples, to, chain, lend(samples, motion != rhi::Extent{}), distance);
        recorder.done();
        require(recorder.labels == std::vector<std::string>{"Opaque copy"}, "The copy has another name");
        return recorder.work;
    };
    const auto picture = Copy::picture(gpu, {64, 32}, true), plain = Copy::picture(gpu, {40, 24}, false);
    const auto held = [&](const auto& image) { return gpu.world->items.at(image.id).bytes; };
    require(picture.levels == 7 && gpu.alive() == 3 && !plain.distance.id &&
                held(picture.colour) + held(picture.distance) == Copy::bytes({64, 32}, true),
            "A picture without readers of the distance pays for it");

    // The motion goes with the light, each level reads the one before, and the distance comes last.
    auto work = record(0, 1, picture, {64, 32}, {64, 32}, true);
    require(work.size() == 8 && work[0].kernel == "lobes-pair-ps" && work[0].reads == std::vector<int>{-1, -2, -3} &&
                work[0].writes == std::vector<int>{picture.colour.id, -5} && work[7].kernel == "behind-depth-ps" &&
                work[7].reads == std::vector<int>{-1, -4} && work[7].writes == std::vector<int>{picture.distance.id},
            "The copy has other steps");
    for (unsigned i = 1; i < 7; ++i) {
        const auto& step = work[i];
        const auto last = step.block<std::array<std::uint32_t, 4>>()[0];
        require(step.kernel == "lobes-mip-ps" && step.from == i - 1 && step.level == i && step.area.width == std::max(1u, 64u >> i) &&
                    last == ((64u >> (i - 1)) - 1 | (std::max(1u, 32u >> (i - 1)) - 1) << 16),
                "A level reads past the one before, or another one");
    }
    // A part of the picture. The motion of the view has its size, so it goes alone.
    gpu.next();
    work = record(0, 1, picture, {40, 20}, {40, 20}, false);
    require(work.size() == 8 && work[0].kernel == "lobes-motion-ps" && work[0].writes == std::vector<int>{-5} &&
                work[1].kernel == "lobes-copy-ps" && work[1].area.width == 40 && work[2].block<std::array<std::uint32_t, 4>>()[0] == (39 | 19 << 16),
            "A smaller view reads what it did not draw");
    gpu.next();
    require(record(1, 4, plain, {40, 24}, {}, false)[0].kernel == "lobes-copy-ms-ps", "A camera with four samples reads one");
    gpu.next();

    // A steady view binds each frame in flight once. A second copy in the same frame binds nothing.
    for (unsigned frame = 0; frame < Recorded::flights; ++frame, gpu.next())
        (void)record(0, 1, picture, {64, 32}, {64, 32}, true);
    const auto fills = gpu.fills;
    for (unsigned frame = 0; frame < Recorded::flights; ++frame, gpu.next()) {
        (void)record(0, 1, picture, {64, 32}, {64, 32}, true);
        (void)record(0, 1, picture, {64, 32}, {64, 32}, true);
    }
    require(gpu.fills == fills && !gpu.waits, "A steady view binds its images again or waits");

    reject<std::invalid_argument>("Invalid scene copy viewport or mip chain", [&] {
        Recorded::Recorder recorder(gpu);
        copy.record(gpu, recorder, 0, 1, picture, tx::Pyramid(plain.size, plain.size, picture.levels), lend(1, false), false);
    });
    reject<std::invalid_argument>("A scene copy has nowhere to keep its motion", [&] {
        Recorded::Recorder recorder(gpu);
        const tx::Pyramid chain(picture.size, picture.size, picture.levels, picture.size);
        copy.record(gpu, recorder, 0, 1, picture, chain, lend(1, false), false);
    });
    // Another size takes new images. The view lets go of the old ones first.
    gpu.idle();
    copy.release(0);
    copy.release(9);
    const auto larger = Copy::picture(gpu, {100, 50}, true);
    require(record(0, 1, larger, {100, 50}, {}, true).size() == larger.levels + 1u && larger.levels == 7, "A resized view copies nothing");
}
} // namespace

int main() try {
    materialPasses();
    solids();
    blending();
    captures();
    sceneCopy();
    layersView();
    capture();
    reflectionDepth();
    scatterRoutes();
    scatterSchedule();
    routes();
    ordering();
    versions();
    layered();
    mips();
    refusals();
    std::cout << "Material routes, smoke, snapshot versions, mip limits, refusal and retry checks passed\n";
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
