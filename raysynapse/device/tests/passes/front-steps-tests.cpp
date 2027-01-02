// SPDX-License-Identifier: MIT
#include "../../passes/front-steps.hpp"
#include "draw-lists.hpp"
#include "recorded-scene.hpp"
#include <algorithm>
#include <iostream>

namespace {
using namespace raysynapse::gpu;
using test::RecordedScene;
using test::require;
namespace steps = passes::scene;
namespace tx = passes::transparency;
namespace mx = passes::mixed;
using Kind = test::RecordedDraws::Kind;
using rhi::Look;
using rhi::Place;

// Each object has the material of its number, and a larger number is farther away.
enum : unsigned { solid, reader, glass, blend, hostBlend, blendedGlass, emitter, blendedReader, hostGlass, objects };

struct World {
    raysynapse::render::Scene scene;
    std::vector<raysynapse::render::Instance> instances{objects};
    raysynapse::render::Perspective eye{.eye = {}, .forward = {0, 0, -1}, .fovY = 1, .aspect = 1, .nearClip = .1f, .farClip = 100};
    std::array<std::uint8_t, 2> seeing{1, 0}, lobed{0, 1};
    detail::LobeRoute route{2, lobed};
    detail::VolumeFrame smoke;
    mx::Camera camera{{.slot = 0, .samples = 1, .raster = {64, 64}, .output = {64, 64}}, {1, 2, 3, {4, 5}}, nullptr, 0};
    tx::Lists held;
    FrameStats::Totals counts;

    World() {
        scene.materials.resize(objects);
        for (unsigned i = 0; i < objects; ++i) {
            scene.draws.push_back({.material = i, .firstIndex = 0, .indexCount = 30});
            scene.draws[i].minimum = glm::vec3(-.5f), scene.draws[i].maximum = glm::vec3(.5f);
            instances[i].world = glm::mat4(1);
            instances[i].world[3] = {0, 0, -10.f - float(i), 1};
        }
        scene.materials[reader].shader = scene.materials[blendedReader].shader = 0;
        scene.materials[hostBlend].shader = scene.materials[hostGlass].shader = 1;
        for (const unsigned i : {glass, blendedGlass, hostGlass})
            scene.materials[i].lobes.transmission = 1;
        instances[emitter].detail.w = 2;
    }
    void smokeAt(std::initializer_list<float> distances) {
        for (const auto distance : distances) {
            detail::VolumeJob job;
            job.visible = true, job.distance = distance, job.rect = {{0, 0}, {64, 64}};
            smoke.jobs.push_back(job);
        }
    }
};

struct Run {
    // S is a pass and F one that goes on. Between them C is the copy, D the same with the distance, G and the range smoke,
    // and M depth that the smoke has to read again.
    std::string events;
    std::vector<std::pair<Look, std::vector<unsigned>>> drawn;
    std::vector<steps::Behind> behind; // Of each S and F.
    std::vector<rhi::Opening> opened;
    std::vector<std::pair<Look, int>> asked; // For programs, with the shader.
};
struct Options {
    std::vector<unsigned> opaque{solid}, blended{};
    Place place = Place::camera;
    steps::Blending how{};
    bool keepsDepth = false, apart = true;
    std::vector<std::pair<Look, int>> absent{};
};

Run record(World& world, const Options& options) {
    Run run;
    const steps::Shaders shaders{world.scene, options.apart, world.route};
    RecordedScene view(shaders, {.draws = world.scene.draws});
    view.absent = options.absent;
    const auto copies = mx::copies(world.scene, options.opaque, options.blended, world.seeing, world.route, true, true, options.how.counted);
    std::vector<unsigned> solids;
    world.held.begin();
    (void)world.held.partition(options.opaque, solids, world.scene, world.route, world.seeing, true, copies.first, false);
    steps::Behind now;
    std::size_t known = 0;
    const auto follow = [&] {
        for (; known < view.passes.size(); ++known) {
            run.events += view.passes[known].on ? 'F' : 'S';
            run.behind.push_back(now);
        }
    };
    world.counts = {};
    steps::front(view,
                 {.camera = world.camera, .shaders = shaders, .sight = {world.scene, world.instances, glm::mat4(1), {64, 64}}, .eye = world.eye,
                  .blended = options.blended, .smoke = world.smoke.any() ? &world.smoke : nullptr, .seeing = world.seeing, .copies = copies,
                  .held = world.held, .place = options.place, .keepsDepth = options.keepsDepth, .how = options.how, .counts = &world.counts},
                 [&](const steps::Behind& next) { follow(), now = next; }, [] { return tx::Binding{0, 2, 20, 21}; },
                 [&](tx::Version, bool distance) {
                     follow(), view.done(); // No place is open.
                     run.events += distance ? 'D' : 'C';
                 },
                 [&](std::size_t first, std::size_t last) {
                     follow(), view.done();
                     run.events += 'G' + std::to_string(first) + std::to_string(last);
                 },
                 [&] { follow(), run.events += 'M'; });
    view.close(), view.done(), follow();
    run.asked = view.asked;
    for (const auto& pass : view.passes) {
        run.opened.push_back(pass.opening);
        Look look{};
        std::vector<unsigned> ids;
        for (const auto& call : pass.calls) {
            if (call.kind == Kind::program)
                look = Look((call.what - 1) / 1000);
            else if (call.kind == Kind::scene)
                ids.push_back(unsigned(call.what));
            else if (call.kind == Kind::end)
                run.drawn.emplace_back(look, std::exchange(ids, {}));
        }
    }
    return run;
}
using Drawn = decltype(Run::drawn);
using Seen = decltype(Run::behind);

void blends() {
    World world;
    const auto nothing = record(world, {});
    require(nothing.events.empty() && nothing.drawn.empty(), "A pass for nothing");
    const auto two = record(world, {.blended = {hostBlend, blend}});
    require(two.events == "S", "Blended surfaces share a pass");
    require(two.drawn == Drawn{{Look::blended, {hostBlend}}, {Look::blended, {blend}}}, "Blended surfaces draw from back to front");
    require(two.opened[0].colour.before && two.opened[0].depth.before && !two.opened[0].depth.after, "The pass goes on with the scene, and nobody reads its depth after it");
    require(world.counts.transparent.calls == 2 && !world.counts.opaque.calls, "Blended surfaces have a count of their own");
    require(record(world, {.blended = {hostBlend, blend}, .apart = false}).drawn == Drawn{{Look::blended, {hostBlend, blend}}},
            "An adapter whose programs hold every shader gets the list whole");
    require(record(world, {.blended = {blend}, .keepsDepth = true}).opened[0].depth.after, "A later step reads the depth");
    require(record(world, {.blended = {blend}, .place = Place::masks}).opened[0].place == Place::masks, "With an upscaler they draw into its masks too");
}

void kinds() {
    World world;
    const auto lights = record(world, {.blended = {emitter, blend}, .how = {.emitters = true}});
    require(lights.drawn == Drawn{{Look::emitter, {emitter}}, {Look::blended, {blend}}}, "An emitter drops the history of what is behind it");
    require(record(world, {.blended = {emitter, blend}}).drawn == Drawn{{Look::blended, {emitter, blend}}}, "Without a program of its own it blends like the rest");
    world.scene.materials[emitter].shader = 1;
    const auto own = record(world, {.blended = {emitter, blend}, .how = {.emitters = true}});
    require(own.drawn == lights.drawn && own.asked == decltype(own.asked){{Look::emitter, 1}, {Look::blended, -1}}, "A lamp keeps the light of its shader");
    require(record(world, {.blended = {emitter, blend}, .how = {.emitters = true}, .absent = {{Look::emitter, 1}}}).drawn ==
                Drawn{{Look::blended, {emitter}}, {Look::blended, {blend}}},
            "A lamp blends like the rest until its program is there");
    world.scene.materials[emitter].shader = -1;
    const auto halves = record(world, {.blended = {emitter, blend}, .how = {.halves = true}});
    require(halves.drawn == Drawn{{Look::blended, {emitter, blend}}, {Look::coverage, {emitter, blend}}}, "One half of the samples after the other");
    const auto counted = record(world, {.opaque = {glass}, .blended = {emitter, blend}, .how = {.counted = true, .emitters = true}});
    require(counted.events == "S" && counted.drawn == Drawn{{Look::layers, {emitter, blend}}}, "Counted layers need no copy, and one program draws them all");
}

void looksBehind() {
    World world;
    const auto clear = record(world, {.opaque = {solid, glass, hostGlass}, .blended = {blend}});
    require(clear.events == "CSF", "Glass sees the solid scene, and what blends comes into the same pass");
    require(clear.drawn == Drawn{{Look::whole, {glass}}, {Look::whole, {hostGlass}}, {Look::blended, {blend}}}, "Glass draws before what blends");
    require(clear.behind == Seen{{.light = true, .glass = true}, {.light = true}}, "Only glass looks for the motion of the copy");
    require(world.counts.opaque.calls == 2 && world.counts.transparent.calls == 1, "Glass counts as solid");

    const auto both = record(world, {.opaque = {reader, glass}, .blended = {blendedReader, blend}});
    require(both.events == "DSDSF", "Glass sees what has read the first copy");
    require(both.drawn == Drawn{{Look::whole, {reader}}, {Look::whole, {glass}}, {Look::blended, {blendedReader}}, {Look::blended, {blend}}},
            "Another order of what looks behind itself");
    require(both.behind == Seen{{.light = true, .distance = true}, {.light = true, .distance = true, .glass = true}, {.light = true, .distance = true}},
            "Each list finds what its shaders ask for");
    require(both.opened[0].depth.after, "The second copy reads the depth");

    const auto alone = record(world, {.opaque = {reader}, .blended = {blend}});
    require(alone.events == "DSF" && alone.behind.at(1) == steps::Behind{.light = true}, "What blends asks for no distance here");
    require(!alone.opened[0].depth.after, "After the only copy nobody reads the depth");
    require(record(world, {.blended = {blendedGlass}}).events == "CS", "Blended glass needs the copy too");

    const auto apart = record(world, {.opaque = {glass}, .blended = {blend}, .place = Place::masks});
    require(apart.events == "CSS" && apart.opened[1].place == Place::masks, "With an upscaler glass draws apart from what blends");
    require(apart.opened[0].depth.after, "What blends in another place reads the depth of the glass");
    require(!record(world, {.opaque = {glass}, .blended = {blend}}).opened[0].depth.after, "In one place it stays open");
}

void smoke() {
    World world;
    world.smokeAt({15.5f, 13.5f});
    const auto between = record(world, {.blended = {emitter, hostBlend, blend}});
    require(between.events == "SG01SG12S", "Smoke stands between the surfaces");
    require(between.drawn == Drawn{{Look::blended, {emitter}}, {Look::blended, {hostBlend}}, {Look::blended, {blend}}}, "Each surface draws once");
    require(between.opened[0].depth.after && between.opened[1].depth.after, "Smoke reads the depth");
    // All of it stands behind the glass, so the copy has it. The glass then draws over the depth that the smoke has read.
    World behind;
    behind.smokeAt({30, 20});
    const auto seen = record(behind, {.opaque = {glass}, .blended = {blend}});
    require(seen.events == "G02CSMF", "The copy has the smoke behind the glass");
    require(seen.behind == Seen{{.light = true, .glass = true}, {.light = true}}, "What blends does not look for the motion of the copy");
}

void strips() {
    World world;
    const steps::Shaders shaders{world.scene, true, world.route};
    RecordedScene view(shaders, {.draws = world.scene.draws});
    struct {
        std::vector<unsigned> features, remainders;
        std::vector<raysynapse::render::Draw> foreground, background;
    } parts;
    parts.features = {solid}, parts.remainders = {blend};
    parts.foreground = parts.background = world.scene.draws;
    parts.foreground[solid].indexCount = 3;
    std::string bound;
    const auto bind = [&](bool on) { bound += on ? '+' : '-'; };
    FrameStats::Pass counts;
    steps::foreground(view, parts, &counts, bind);
    view.done();
    require(view.passes.size() == 1, "The strips are one pass");
    const auto front = view.passes[0];
    require(front.opening.place == Place::foreground && !front.opening.colour.before && !front.opening.depth.before && !front.opening.depth.after,
            "The strips have a depth of their own");
    require(bound == "+-" && front.calls.at(0).what == std::uint64_t(RecordedScene::program(Look::thin, -1)) && front.calls.at(2).what == solid,
            "The strips draw with a program of their own");
    require(counts.triangles == 1, "The strips draw their own triangles");
    auto& to = view.open({.label = "Camera", .place = Place::camera});
    steps::thin(view, to, Look::whole, parts, view.draws(), bind);
    parts.remainders.clear();
    steps::thin(view, to, Look::whole, parts, view.draws(), bind);
    view.close();
    const auto& rest = view.passes.at(1).calls;
    require(bound == "+-+-" && rest.at(0).what == std::uint64_t(RecordedScene::program(Look::whole, -1)) && rest.at(2).what == blend,
            "The rest of their surfaces draws like the others, and an empty list binds nothing");
}
} // namespace

int main() try {
    blends();
    kinds();
    looksBehind();
    smoke();
    strips();
    std::cout << "Front step tests passed\n";
    return 0;
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
