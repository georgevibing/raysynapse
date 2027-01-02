// SPDX-License-Identifier: MIT
#include "../../passes/capture-steps.hpp"
#include "draw-lists.hpp"
#include "recorded-scene.hpp"
#include <iostream>

namespace {
using namespace raysynapse::gpu;
using test::RecordedScene;
using test::require;
using Kind = test::RecordedDraws::Kind;
using rhi::Look;
namespace steps = passes::scene;
namespace material = passes::material;
namespace mixed = passes::mixed;
using steps::Ahead;
using enum mixed::Producer;

// A view that can lay the surfaces beside the mirrored view.
struct Joined : RecordedScene {
    using RecordedScene::RecordedScene;
    std::vector<std::pair<std::size_t, rhi::Place>> beside; // How many calls the pass had before.
    Recorder& next(rhi::Place place) {
        auto& to = current();
        beside.emplace_back(to.calls.size(), place);
        return to;
    }
};
static_assert(steps::JoinsPlaces<Joined> && !steps::JoinsPlaces<RecordedScene>);

struct Packet {
    struct { unsigned index = UINT32_MAX; } mirror;
    struct { unsigned width = 257, height = 129; } temporal;
    std::vector<unsigned> mirrorDraws, opaque, receivers, panes;
    [[nodiscard]] bool captureFront() const { return !receivers.empty() || !panes.empty(); }
};

// Objects 0, 1 and 4 are solid, and 5 is a cut-out of the material of 4. 6 and 7 belong to a host shader, and 7 is a cut-out.
// 8 is glass, 9 has lobes and 10 is a pane.
struct Capture {
    test::DrawLists lists;
    Packet packet;
    bool clusters = false, small = true, tested = false, sampled = false, joint = false;
    std::vector<std::pair<Look, int>> absent;
    // What came of it.
    mixed::Producer made{};
    std::vector<RecordedScene::Pass> passes;
    std::vector<std::pair<Look, int>> asked;
    std::vector<std::pair<std::size_t, rhi::Place>> beside;
    unsigned skies = 0;

    Capture() {
        auto& materials = lists.scene.materials;
        materials[2].shader = 0;
        materials[3].lobes.transmission = 1;
        materials[4].lobes.anisotropy = .5f;
    }
    // `there`: the view has drawn a first depth. The text names the looks and their objects. `*` is an object that waits for
    // the test, and `+` a kind of clusters.
    std::string run(const steps::Capture& has, bool there = false) {
        static const material::Binding live{{1, 2, 3, {4, 5}}, {11, 12, 13}};
        const mixed::Camera camera({.slot = has.points ? 1u : 0u, .samples = 1, .raster = {257, 129}, .output = {257, 129}, .points = has.points}, live.images, nullptr, 0);
        mixed::Sequence queue;
        mixed::Recording work(queue, camera, {});
        if (there)
            work.stored(live.images, visibility);
        const steps::Shaders shaders{lists.scene, true, 1};
        const std::vector<std::uint8_t> seeing(2);
        const material::Surfaces surfaces(work, live.mesh, lists.scene, 3, shaders.lobes, seeing);
        const auto holes = [](unsigned id) { return id == 5 || id == 7; };
        const steps::Solids solids{surfaces, [&] { return live; }, holes, false, joint, sampled};
        const auto picked = lists.picked();
        lists.test(hidden::BOTH, 1);
        passes::visibility::Rounds rounds(lists.now, clusters ? &picked : nullptr, lists.plan, lists.scene.draws.size(), {clusters, tested});
        rounds.camera();
        const passes::GatheredDraws gathered{lists.now, 2, lists.argumentBytes, lists.own, lists.stand};
        Joined view(shaders, {.draws = lists.scene.draws, .runs = true, .plan = tested ? &lists.plan : nullptr, .gathered = &gathered});
        view.absent = absent;
        std::vector<raysynapse::render::Draw> triangles(lists.scene.draws.size(), {.indexCount = small ? 300000u : 3u});
        detail::ReceiverDraws parts;
        made = steps::surfaces(view, shaders, solids, work, packet, packet.opaque, triangles, parts, rounds, has, [&](auto&) { ++skies; });
        view.done();
        if (made != none)
            work.stored(live.images, made);
        passes = view.passes, asked = view.asked, beside = view.beside;
        std::string text;
        for (const auto& pass : passes) {
            text += pass.opening.place == rhi::Place::mirror ? "[" : "{";
            std::string last;
            for (std::size_t i = 0; i < pass.calls.size(); ++i) {
                if (!beside.empty() && beside[0].first == i)
                    text += " |", last.clear();
                const auto& [kind, what, copies] = pass.calls[i];
                if (kind == Kind::program) {
                    if (const auto name = std::string(rhi::looks[(what - 1) / 1000]); name != last)
                        text += (text.back() == '[' || text.back() == '{' ? "" : " ") + name, last = name;
                } else if (kind == Kind::scene || kind == Kind::expected)
                    for (unsigned n = 0; n < copies; ++n)
                        text += " " + std::to_string(what + n);
                else if (kind == Kind::counted || kind == Kind::gathered)
                    text += kind == Kind::counted ? " *" : " +";
            }
            text += pass.opening.place == rhi::Place::mirror ? "]" : "}";
        }
        return text;
    }
    void is(const steps::Capture& has, std::string_view wanted, const char* message, bool there = false) {
        if (const auto text = run(has, there); text != wanted)
            throw std::runtime_error(std::string(message) + ": " + text);
    }
};
constexpr steps::Capture whole{}, parts{.parts = true, .covers = true}, ahead{.parts = true, .always = true, .covers = true};

void nothingInFront() {
    Capture c;
    c.packet.opaque = {0, 1};
    c.is(parts, "{}", "A view without a surface that reflects draws");
    require(c.made == none && !c.passes[0].opening.depth.after, "An empty capture promises depth");
    c.is(parts, "{}", "It draws behind the first depth", true);
    require(c.made == none && c.passes[0].opening.depth.before && c.passes[0].opening.depth.after, "An empty capture drops the first depth of its view");
}

// Which programs draw a surface, and what goes ahead of them.
void looks() {
    Capture c;
    c.packet.opaque = {0, 4, 5, 6, 7}, c.packet.receivers = {4, 5, 7};
    c.is(whole, "{whole 0 4 5 6 7}", "Without programs for depth alone everything draws whole");
    require(c.asked.size() == 2, "A list asks once for each shader");
    c.is(parts, "{depth 0 6 record 4 5 7}", "Small triangles draw once");
    c.is(ahead, "{depth 0 6 4 cutDepth 5 7 recordBehind 4 5 7}", "The depth of what reflects goes first");
    c.small = false;
    c.is(parts, "{depth 0 6 4 cutDepth 5 7 recordBehind 4 5 7}", "Large triangles pay for their depth");
    c.is(parts, "{recordBehind 4 5 7}", "The first depth is there", true);
    c.small = true;
    c.absent = {{Look::cutDepth, 0}};
    c.is(parts, "{depth 0 6 whole 7 record 4 5}", "Without a program for its depth a surface draws whole");
    c.is({.parts = true, .brief = true}, "{depth 0 6 record 7 4 5}", "Or by one that ends before the light");
    c.absent = {};
    c.is({.parts = true, .brief = true, .front = Ahead::cuts}, "{depth 0 6 cutDepth 5 7 record 4 recordBehind 5 7}", "Only the cut-outs go ahead");
    c.sampled = true;
    c.is(ahead, "{depth 0 6 4 cutDepth 7 cutSamples 5 recordBehind 4 7}", "Samples that test the alpha write their depth");
}

// Nothing goes ahead of glass, whose program leaves no pixel here. Lobes can lack the program that needs no depth of its own.
void lobes() {
    Capture c;
    c.packet.opaque = c.packet.receivers = {0, 8, 9};
    c.is(ahead, "{depth 0 9 recordBehind 0 record 8 recordBehind 9}", "Nothing goes ahead of glass");
    c.absent = {{Look::record, 1}};
    c.is(ahead, "{depth 0 9 recordBehind 0 8 9}", "Lobes without `record` stand behind their depth");
    c.is(parts, "{record 0 depth 9 recordBehind 8 9}", "It goes first for them alone");
}

// What the camera can go on with.
void producers() {
    Capture c;
    c.packet.opaque = {0, 4, 6}, c.packet.receivers = {4};
    const auto gives = [&](const steps::Capture& has, mixed::Producer wanted, bool keeps, const char* message, bool there = false) {
        c.run(has, there);
        require(c.made == wanted && c.passes.back().opening.depth.after == keeps, message);
    };
    gives(parts, reflection, true, "The camera repeats a whole depth");
    gives(parts, reflection, true, "The depth that was there is lost", true);
    gives({.parts = true}, partial, false, "A view that cannot start from depth keeps it");
    gives({.parts = true, .covers = true, .points = true}, reflection, true, "Light points repeat a depth of their own");
    c.absent = {{Look::depth, 0}};
    gives({.parts = true, .covers = true, .points = true}, partial, true, "A light point stands on a whole draw");
    c.absent = {};
    gives({.apart = true}, none, false, "A depth of its own goes to the camera", true);
    require(!c.passes[0].opening.depth.before, "It starts empty");
    c.packet.panes = {10};
    c.is(parts, "{depth 0 6 record 4 whole 10}", "Panes come last");
    require(c.made == partial && !c.passes[0].opening.depth.after, "The camera starts behind a pane");
}

void mirror() {
    Capture c;
    c.packet.mirror.index = 0;
    c.packet.mirrorDraws = {1, 5, 6, 8}, c.packet.opaque = {0, 4}, c.packet.receivers = {4};
    c.is(ahead, "[whole 1 5 6 8]{depth 0 4 recordBehind 4}", "The mirror comes first, with its light");
    require(c.made == reflection && c.skies == 1 && !c.passes[0].opening.depth.after, "The mirror took the depth of the camera, or has no sky");
    // The plane cuts solid surfaces as well, so their depth takes the program that can leave pixels out.
    const steps::Capture cuts{.parts = true, .covers = true, .mirror = Ahead::plane};
    c.is(cuts, "[cutDepth 1 5 6 behind 1 5 6 whole 8]{depth 0 record 4}", "The mirror draws its depth first");
    c.joint = true;
    c.is(cuts, "[cutDepth 5 6 joint 1 behind 5 6 whole 8]{depth 0 joint 4}", "Surfaces that filter together write their depth in the mirror");
    c.joint = false;
    // One pass, and the depth of the camera stays what it was.
    const steps::Capture joined{.parts = true, .always = true, .covers = true, .joined = true};
    c.is(joined, "[whole 1 5 6 8 | depth 0 4 recordBehind 4]", "The surfaces have their place in the pass of the mirror", true);
    require(c.made == none && c.beside.size() == 1 && c.beside[0].second == rhi::Place::capture, "Another depth went to the camera");
    c.packet.receivers = {};
    c.is(joined, "[whole 1 5 6 8]", "Without them it is the mirror alone");
    c.packet.mirror.index = UINT32_MAX, c.packet.receivers = {4};
    c.is(joined, "{depth 0 4 recordBehind 4}", "Without a mirror there is nothing to join");
}

// Which objects and clusters each part takes.
void rounds() {
    Capture c;
    c.clusters = c.tested = true;
    c.packet.mirror.index = 0;
    c.packet.mirrorDraws = c.packet.opaque = c.packet.receivers = {0, 1, 2, 10};
    const auto count = [&](std::size_t pass, Kind kind) { return std::ranges::count(c.passes.at(pass).calls, kind, &test::RecordedDraws::Call::kind); };
    c.run(whole);
    require(!count(0, Kind::counted) && !count(0, Kind::gathered) && count(0, Kind::scene) == 2, "The mirror takes what the camera hides or gathers");
    require(count(1, Kind::counted) > 0 && count(1, Kind::gathered) == 2, "The camera draws both rounds of its own");
    c.run({.apart = true, .early = true});
    require(!count(0, Kind::gathered) && !count(1, Kind::counted) && count(1, Kind::scene) == 1 && count(1, Kind::gathered) == 1,
            "Before the test every object draws, with the clusters of the first round");
}
} // namespace

int main() try {
    nothingInFront();
    looks();
    lobes();
    producers();
    mirror();
    rounds();
    std::cout << "Capture step tests passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
