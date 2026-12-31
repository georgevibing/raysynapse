// SPDX-License-Identifier: MIT
#include "../../../materials/sky.hpp"
#include "../../passes/sky.hpp"
#include "../../passes/sky-picture.hpp"
#include "../../rhi/pending.hpp"
#include "../../rhi/worker.hpp"
#include "../../transport.hpp"
#include "recorded.hpp"

#include <chrono>
#include <cstdio>
#include <future>
#include <set>
#include <thread>
#include <vector>

namespace {
using namespace engine::gpu::passes::sky;
using namespace engine::gpu::detail;

void check(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
}

void abandonedViews() {
    Recovery<2> recovery;
    SkyWork work;
    unsigned newest = 1;
    bool blank = false;
    recovery.abandon();
    SkyWork::Inputs monitor{}, window{}, next{};
    recovery.prepare(1, work, monitor, newest, blank);
    check(monitor.cut && blank && !newest && recovery.arrives(0), "window cut lost on monitor retry");
    newest = 1;
    blank = false;
    recovery.prepare(0, work, window, newest, blank);
    recovery.prepare(1, work, next, newest, blank);
    check(window.cut && !next.cut && newest && !blank, "second view must reset history exactly once");
}

void sequence() {
    engine::render::OpenSky sky;
    sky.tier = engine::render::SkyTier::medium;
    engine::render::Perspective camera{.eye = {0, 2, 0}, .forward = {0, 0, -1}, .fovY = 1,
                                       .aspect = 16.f / 9, .nearClip = .1f, .farClip = 500};
    SkyWork work;
    work.track = SkyTrack(2);
    work.clouds = CloudWork(2);
    Schedule schedule;
    unsigned current = 0;
    bool blank = true;
    unsigned requests = 0;
    const auto step = [&](unsigned slot, bool ready, bool cut = false) {
        sky.time += 1 / 60.;
        schedule.plan(work, slot, sky, camera, {.size = {1920, 1080}, .cut = cut || work.clouds.arrives(slot)},
                      current, blank, [&] {
                          ++requests;
                          return ready;
                      });
        current = schedule.newest();
        blank = false;
    };
    step(0, false, true);
    const auto air = schedule.atmosphere();
    check(air.size() >= 5 && air.front().pass == Air::through && air.back().pass == Air::view && current == 1, "cold atmosphere");
    for (unsigned i = 0; i < 3; ++i) {
        const auto& turn = air[i + 1];
        check(turn.pass == Air::scatter && turn.groups == skyAgainGroups && turn.source == i % 2 && turn.target == 1 - i % 2,
              "three alternating scattering turns");
    }
    const auto light = schedule.lighting();
    std::size_t next = 0;
    for (unsigned i = 0; i < 3; ++i) {
        const auto& table = light[next++];
        check(table.pass == Light::table && table.output == i && table.first == (i == 0) && table.last == (i == 2), "atlas initialization");
    }
    check(light[next++].pass == Light::whole, "whole cube");
    for (unsigned level = 1; level < skyCubeLevels; ++level) {
        const auto& smaller = light[next++];
        check(smaller.pass == Light::smaller && smaller.input == level - 1 && smaller.output == level &&
              smaller.groups == glm::uvec3(glm::uvec2(((skyCube >> level) + 7) / 8), 6), "cube reduction");
    }
    for (unsigned tile = 0; tile < skyTiles; ++tile) {
        const auto& op = light[next++];
        check(op.pass == Light::tile && op.snapshot == tile && op.first == (tile == 0) && op.last == (tile + 1 == skyTiles),
              "tile interval");
    }
    check(next + 3 == light.size() && light[next].pass == Light::lobes && light[next + 1].pass == Light::blend &&
          light.back().pass == Light::shine && light.back().snapshot == skyTiles, "lighting publication");

    step(1, false, true);
    check(!work.now.drives && schedule.lighting().size() == 1 && schedule.lighting()[0].pass == Light::shine, "secondary view");
    check(!requests && !work.waits(), "Clear sky requested cloud resources");
    work.release(1);
    sky.clouds.cover = .4f;
    const auto age = work.track.age();
    try {
        schedule.plan(work, 0, sky, camera, {.size = {1920, 1080}}, current, blank,
                      []() -> bool { throw std::invalid_argument("Cloud preparation refused"); });
        check(false, "Cloud allocation refusal swallowed");
    } catch (const std::invalid_argument&) {
        check(work.track.age() == age, "Failed allocation advanced the sky");
    }
    step(0, false);
    check(requests == 1 && work.waits(), "Pending sky readiness");
    check(!work.clouds.on && work.clouds.coming && work.clouds.list.empty(), "pending cloud programs");
    bool partial = false;
    for (unsigned i = 0; i < 80; ++i) {
        step(0, true);
        check(schedule.lighting().front().pass != Light::table, "no atlas refill");
        if (work.now.shine.count && work.now.shine.count < skyTiles) {
            unsigned at = work.now.shine.first;
            for (const auto& op : schedule.lighting())
                if (op.pass == Light::tile)
                    check(op.snapshot == at++ && op.output == work.now.shine.next, "partial tile destination");
            check(at == work.now.shine.first + work.now.shine.count, "partial count");
            partial = true;
        }
    }
    check(partial && work.clouds.on && work.clouds.marched, "warm sky and cloud maps");
    step(1, true, true);
    const auto allocated = [&](unsigned slot) {
        for (unsigned i = 0; i < CLOUD_OWN; ++i)
            if (work.clouds.items[CLOUD_VIEWS + slot * CLOUD_OWN + i].size.x)
                return true;
        return false;
    };
    check(allocated(0) && allocated(1), "Missing independent cloud views");
    work.release(1);
    check(allocated(0) && !allocated(1) && !work.clouds.arrives(1), "Release affected the wrong cloud history");
    camera.eye += glm::vec3(3, 5, 6);
    step(0, true, true);
    check(work.now.drives && schedule.atmosphere().back().pass == Air::view, "camera cut");
    work.track.forget();
    blank = true;
    step(0, true, true);
    check(schedule.atmosphere().front().pass == Air::through && schedule.lighting().front().pass == Light::table, "restart");
}

void refusal() {
    SkyWork work;
    Schedule schedule;
    const auto refuse = [&] {
        unsigned encoded = 0;
        try {
            schedule.prepare(work, 1, true);
            ++encoded;
        } catch (const std::invalid_argument&) {
        }
        check(!encoded && schedule.atmosphere().empty() && schedule.lighting().empty(), "invalid sky published work");
        try {
            (void)schedule.newest();
        } catch (const std::logic_error&) {
            return;
        }
        throw std::runtime_error("invalid sky retained a previous scattering result");
    };
    schedule.prepare(work, 0, true);
    work.now.shine.first = skyTiles;
    work.now.shine.count = 1;
    refuse();
    work.now.shine = {};
    work.now.turns = 4;
    refuse();
    work.now.turns = 1;
    work.now.strips = 1;
    refuse();
    work.now.galaxy = {512, skyGalaxyStrip};
    schedule.prepare(work, 0, false);
    check(schedule.atmosphere()[1].pass == Air::galaxy && schedule.atmosphere()[1].groups.x == 64, "galaxy strips");
    auto& images = work.clouds.items;
    images[CLOUD_WHOLE] = images[CLOUD_WHOLE + 1] = {"sky", SkyShape::flat, SkyFormat::half4, {16, 16, 1}};
    auto& list = work.clouds.list;
    auto& copy = list.after.emplace_back(SkyList::copy(CLOUD_WHOLE, CLOUD_WHOLE + 1, {1, 1, 1}, {15, 15, 0}));
    schedule.prepare(work, 0, false);
    copy.origin.x = UINT32_MAX;
    refuse();
    copy.origin.x = 0;
    copy.uses[0].id = UINT32_MAX;
    refuse();
    copy.uses[0].id = CLOUD_WHOLE;
    copy.count = 1;
    refuse();
    copy.count = 2;
    schedule.prepare(work, 0, false);
    check(schedule.newest() == 1, "retry after malformed transfers");
}

void viewInputs() {
    engine::gpu::Effects effects;
    effects.environmentScale = .5f;
    effects.fog.ambientScale = .25f;
    engine::gpu::Lighting light;
    light.ambient = {.1f, .2f, .3f};
    const engine::render::Perspective camera{.eye = {3, 2, 1}, .forward = {0, 0, -1}, .fovY = 1,
                                             .aspect = 2, .nearClip = .5f, .farClip = 100};
    Constants frame{};
    frame.vp = camera.projection() * camera.view();
    frame.jitter = {.25f, -.5f, 7, 8};
    frame.reserved[1].x = 3;
    const auto in = inputs(frame, light, effects, camera, {400, 200}, false, 1);
    check(in.size == glm::uvec2(400, 200) && in.jitter == glm::vec2(100, -100), "Sky jitter must be this frame's, in pixels");
    check(in.gain == 3 && in.dim == .5f && in.fog == .25f && in.ambient == light.ambient, "Sky lighting inputs");
    check(!in.cut && !in.many && !in.ready && in.held == 0, "Quiet sky inputs");
    check(in.depth == cloudDepth(frame.vp, camera.eye, camera.forward), "Cloud depth must describe the drawn view");
    // The clouds follow a frame that draws with reversed depth.
    auto reversed = frame;
    for (int i = 0; i < 4; ++i)
        reversed.vp[i].z = reversed.vp[i].w - reversed.vp[i].z;
    check(inputs(reversed, light, effects, camera, {400, 200}, false, 1).depth != in.depth, "Clouds missed the reversed depth");
    check(inputs(frame, light, effects, camera, {400, 200}, true, 1).cut, "Lost sky cut");
    check(inputs(frame, light, effects, camera, {400, 200}, false, 4).many && !inputs(frame, light, effects, camera, {400, 200}, false, 2).many,
          "Only four samples have a depth image of their own");
    effects.openSky.tier = engine::render::SkyTier::low;
    effects.openSky.clouds.rain = .8f;
    effects.weather.precipitation = .4f;
    check(inputs(frame, light, effects, camera, {400, 200}, false, 1).held == rainInAir(effects.openSky, effects.weather) &&
              std::abs(rainInAir(effects.openSky, effects.weather) - .5f) < 1e-6f, "Lost rain in the air");
    check(atlasScale(effects, 1) == .5f && atlasScale(effects, .25f) == 2, "Atlas scale");
    effects.environmentScale = 0;
    check(atlasScale(effects, .25f) == 0, "A dark environment still lit surfaces");
}

void visibleSky() {
    using engine::gpu::Finish;
    using engine::gpu::Measurement;
    using engine::gpu::PictureLayer;
    const engine::gpu::Effects plain;
    engine::render::Perspective lens{.eye = {}, .forward = {0, 0, -1}, .fovY = 1, .aspect = 2, .nearClip = .5f, .farClip = 100};
    auto flat = lens;
    flat.orthoHeight = 10;
    check(!pictured({}, lens, plain) && !pictured({.fsr = true}, lens, plain), "A sky without a source");
    check(pictured({.panorama = true}, lens, plain) && !pictured({.panorama = true}, flat, plain), "A panorama needs a perspective camera");
    check(pictured({.opened = true}, lens, plain) && pictured({.opened = true}, flat, plain), "The open sky draws for every camera");
    check(!pictured({.atmosphere = true}, lens, plain), "The plain atmosphere drew without FSR");
    check(pictured({.atmosphere = true, .fsr = true}, lens, plain), "FSR lost the motion of the plain atmosphere");
    check(!pictured({.atmosphere = true, .fsr = true}, flat, plain), "The atmosphere drew for a parallel camera");
    for (const Sources from : {Sources{.opened = true}, Sources{.panorama = true}, Sources{.atmosphere = true, .fsr = true}}) {
        engine::gpu::Effects effects;
        effects.measurement = Measurement::illuminance;
        check(!pictured(from, lens, effects), "The sky covered an illuminance measurement");
        effects.measurement = Measurement::exposed;
        check(pictured(from, lens, effects), "An exposed measurement lost its sky");
        effects.measurement = Measurement::none;
        effects.finish.debug = Finish::shadedNormals;
        check(!pictured(from, lens, effects), "The sky covered a surface inspection");
        effects.finish.debug = int(PictureLayer::light);
        check(pictured(from, lens, effects), "A light layer lost its sky");
    }
}

// The shaders tell a parallel camera from the matrix. A sky that the CPU skips must be one that they skip.
void parallelCameras() {
    for (const auto eye : {glm::vec3(0), glm::vec3(13.7f, -4.1f, 900.3f), glm::vec3(-7e4f, 21, 3e4f)})
        for (const auto forward : {glm::vec3(0, 0, -1), glm::vec3(1, 0, 0), glm::normalize(glm::vec3(.3f, -.9f, .2f)),
                                   glm::normalize(glm::vec3(-1e-4f, 1e-5f, 1))})
            for (const float height : {0.f, 1e-3f, 12.f, 5000.f}) {
                const engine::render::Perspective camera{.eye = eye, .forward = forward, .fovY = 1, .aspect = 1.6f,
                                                         .nearClip = .1f, .farClip = 2000, .orthoHeight = height};
                const auto vp = camera.projection() * camera.view();
                check((vp[0].w == 0 && vp[1].w == 0 && vp[2].w == 0) == camera.orthographic(), "The matrix and the camera disagree on a parallel view");
            }
}

void refused(const char* message, auto call, std::string_view reason = {}) {
    bool caught = false;
    try {
        call();
    } catch (const std::logic_error& issue) {
        caught = std::string_view(issue.what()).contains(reason);
    }
    check(caught, message);
}

// The rules of a picture and of a draw on the far plane, which the adapters rely on.
void farPlane() {
    using namespace engine::gpu;
    using test::Recorded;
    Recorded gpu;
    const std::vector<std::byte> texels((8 * 4 + 4 * 2 + 2 * 1) * 4);
    const rhi::ImageDesc desc{{8, 4}, rhi::Format::rgb9e5, "Picture", 3};
    const auto part = std::span(texels).first(texels.size() - 4), whole = std::span(texels);
    refused("a picture without its last level", [&] { (void)gpu.picture(desc, {&part, 1}); });
    auto picture = gpu.picture(desc, {&whole, 1});
    const Recorded::SceneLayout four{4};
    const auto shown = gpu.backdrop(four, {"vs", "picture", "", "", "Picture"}, &picture);
    const auto over = gpu.backdrop(four, {.vertex = "vs", .pixel = "over", .over = true}, nullptr);
    Recorded::Scene scene{gpu, 4}, single{gpu, 1};
    scene.draw(shown, true);
    scene.draw(over, false);
    check(scene.draws.size() == 2 && scene.draws[0].reversed && !scene.draws[0].over && scene.draws[0].beside &&
              !scene.draws[1].reversed && scene.draws[1].over && !scene.draws[1].beside, "a backdrop is drawn as it was asked for");
    refused("a backdrop for other samples", [&] { single.draw(shown, false); });
    gpu.next();
    gpu.idle();
    picture = {};
    refused("a picture that went away", [&] { scene.draw(shown, false); });
    scene.draw(over, false);
}

// The rules of a picture with layers and of strokes over a flat one, which the adapters rely on.
void pictures() {
    using namespace engine::gpu;
    using test::Recorded;
    static_assert(rhi::rows(rhi::Format::bc7srgb, {16, 8}, 2).all() == 16 && rhi::rows(rhi::Format::bc7, {16, 8}).count == 2);
    static_assert(rhi::rows(rhi::Format::srgb8, {16, 8}, 1).bytes == 32 && rhi::rows(rhi::Format::rgba16f, {1, 1}, 0).all() == 8);
    Recorded gpu;
    const std::vector<std::byte> blocks(4 * 16 + 16);
    const std::array<std::span<const std::byte>, 2> two{blocks, blocks};
    const rhi::ImageDesc maps{.size = {8, 8}, .format = rhi::Format::bc7, .label = "Maps", .levels = 2, .shape = rhi::Shape::layers, .depth = 4};
    const auto layered = gpu.picture(maps, two);
    check(gpu.source(layered).shape == rhi::Shape::layers && gpu.bytes() == 4 * blocks.size(), "the last of two pieces fills the other layers");
    refused("more pieces than layers", [&] { (void)gpu.picture({.size = {8, 8}, .format = rhi::Format::bc7, .levels = 2}, two); });

    const std::vector<std::byte> texels(8 * 4 * 4);
    const std::span<const std::byte> whole = texels;
    const auto image = gpu.picture({.size = {8, 4}, .format = rhi::Format::rgba8, .label = "Changes", .copied = true}, {&whole, 1});
    const auto fixed = gpu.picture({.size = {8, 4}, .format = rhi::Format::rgba8, .label = "Stays"}, {&whole, 1});
    std::array<std::byte, 24> paint{};
    for (std::size_t i = 0; i < paint.size(); ++i)
        paint[i] = std::byte(i);
    Recorded::Recorder frame(gpu);
    const auto stroke = [&](rhi::Area where, std::uint64_t pitch = 0, unsigned texel = 4) {
        const std::array one{rhi::Stroke{where, paint, texel, pitch}};
        frame.load(gpu, image, one);
    };
    refused("a stroke past the edge", [&] { stroke({7, 0, 2, 1}); }, "past its picture");
    refused("a stroke of other texels", [&] { stroke({0, 0, 1, 1}, 0, 8); }, "other texels");
    refused("a stroke with too few rows", [&] { stroke({0, 0, 2, 4}); }, "too few");
    refused("rows that overlap", [&] { stroke({0, 0, 2, 2}, 4); }, "other texels");
    refused("strokes over what stays", [&] { frame.load(gpu, fixed, std::array{rhi::Stroke{{0, 0, 1, 1}, paint}}); }, "made to change");
    // Rows of the second one stand apart, and only the last one goes over another.
    const std::array strokes{rhi::Stroke{{0, 0, 2, 1}, paint}, rhi::Stroke{{4, 1, 1, 2}, paint, 4, 16}, rhi::Stroke{{1, 0, 1, 1}, paint}};
    std::vector<bool> waits;
    std::vector<std::byte> room(std::size_t(rhi::gathered(strokes)));
    std::vector<std::uint64_t> places;
    rhi::gather(strokes, room, [&](const rhi::Stroke&, std::uint64_t at, bool over) { waits.push_back(over), places.push_back(at); });
    check(waits == std::vector{false, false, true} && places == std::vector<std::uint64_t>{0, 512, 1024} && room[7] == std::byte(7) &&
              room[512] == std::byte(0) && room[512 + 256 + 3] == std::byte(19), "strokes stand in steps and wait where they meet");
    frame.load(gpu, image, strokes);
    check(frame.work.back().areas.size() == 3 && frame.work.back().areas[1].left == 4, "a frame has its strokes in order");
    refused("strokes twice in a frame", [&] { stroke({0, 0, 1, 1}); }, "that the frame has used");
    gpu.next();
    Recorded::Recorder later(gpu);
    later.begin("Scope");
    refused("strokes inside a scope", [&] { later.load(gpu, image, strokes); }, "inside a scope");
}

// The rules of draws in the scene that bring a table, which the adapters rely on.
void inTheScene() {
    using namespace engine::gpu;
    using test::Recorded;
    using enum rhi::BindingAccess;
    static constexpr std::array maps{rhi::Slot{.number = 0, .access = uniform, .place = 2, .block = true}, rhi::Slot{1, sampler},
                                     rhi::Slot{.number = 2, .access = sample, .place = 1}, rhi::Slot{.number = 3, .access = storageRead, .place = 3},
                                     rhi::Slot{.number = 4, .access = sample, .place = 2, .texel = rhi::Texel::exact, .multisampled = true}};
    static constexpr std::array fill{rhi::Slot{.number = 0, .access = store, .format = rhi::Format::rgba16f}, rhi::Slot{1, storageWrite}};
    Recorded gpu;
    const auto wanted = [&](rhi::Blend blend, bool moves) {
        return rhi::CoverDesc{.vertex = "vs", .pixel = "sparks", .vertexEntry = "", .pixelEntry = "", .label = "Sparks", .slots = maps,
                              .where = rhi::Where::nearer, .blend = blend, .moves = moves, .later = true, .apart = true};
    };
    auto sparks = gpu.cover({4, true}, wanted(rhi::Blend::add, false));
    const auto make = gpu.kernel({.file = "make", .slots = fill});
    auto block = gpu.block({8, "Constants"});
    auto image = gpu.image({.size = {4, 4}, .format = rhi::Format::rgba16f});
    auto places = gpu.buffer({.bytes = 64});
    rhi::LiveTables<Recorded> tables, filled;
    tables.create(gpu, 1, 1, maps, 0), filled.create(gpu, 1, 1, fill, 0);
    const std::array<std::byte, 8> bytes{std::byte(7)};
    const Recorded::Source depth{.id = -9, .texel = rhi::Texel::exact, .samples = 4};
    const auto table = tables.bind(gpu, 0, 0, sparks, {}, std::array{gpu.write(block, bytes, false), gpu.source(image), gpu.source(places), depth});
    Recorded::Scene scene{.gpu = gpu, .samples = 4, .depth = -9}, single{.gpu = gpu}, writing{.gpu = gpu, .samples = 4, .depth = -9, .writes = true};
    const rhi::Vertices each{6, 20};
    refused("a program that still compiles", [&] { scene.draw(sparks, tables.tables, table, each, false); }, "before it is ready");
    gpu.world->later["sparks"] = rhi::Compiled::ready;
    refused("what nothing made", [&] { scene.draw(sparks, tables.tables, table, each, false); }, "nothing wrote or ordered");
    {
        Recorded::Recorder recorder(gpu);
        recorder.begin("Make sparks");
        recorder.order(std::array{rhi::Change<Recorded>{.image = &image, .from = rhi::State::none, .to = rhi::State::write},
                                  rhi::Change<Recorded>{.buffer = &places, .from = rhi::State::none, .to = rhi::State::write}});
        recorder.dispatch(make, filled.tables, filled.bind(gpu, 0, 0, make, {}, std::array{gpu.source(image), gpu.source(places)}), {1, 1, 1});
        refused("what still is written", [&] { scene.draw(sparks, tables.tables, table, each, false); }, "nothing wrote or ordered");
        recorder.order(std::array{rhi::Change<Recorded>{.image = &image, .from = rhi::State::write, .to = rhi::State::read},
                                  rhi::Change<Recorded>{.buffer = &places, .from = rhi::State::write, .to = rhi::State::read}});
        refused("a draw of the scene in a scope", [&] { recorder.dispatch(sparks, tables.tables, table, {1, 1, 1}); }, "outside of its pass");
        recorder.end();
        recorder.done();
    }
    scene.draw(sparks, tables.tables, table, each, false);
    check(scene.draws.size() == 1 && scene.draws[0].program == "sparks" && scene.draws[0].over && !scene.draws[0].reversed &&
              scene.draws[0].reads == std::vector{block.current, image.id, places.id, -9} && scene.draws[0].blocks.size() == 1 &&
              std::ranges::equal(scene.draws[0].blocks[0], bytes) && scene.draws[0].vertices.each == 6 && scene.draws[0].vertices.many == 20,
          "a draw has its table and all its corners");
    refused("another number of samples", [&] { single.draw(sparks, tables.tables, table, each, false); }, "not made for");
    refused("a depth that the pass writes", [&] { writing.draw(sparks, tables.tables, table, each, false); }, "its pass writes");
    refused("half of a triangle", [&] { scene.draw(sparks, tables.tables, table, {4, 1}, false); }, "part of a triangle");
    refused("no triangle", [&] { scene.draw(sparks, tables.tables, table, {6, 0}, false); }, "draw of nothing");
    refused("a dispatch in the scene", [&] { scene.draw(make, filled.tables, 0, {}, false); }, "not made for");
    refused("a program that replaces and keeps the motion", [&] { (void)gpu.cover({}, wanted(rhi::Blend::none, false)); }, "says how it moves");
    refused("a blend over alpha", [&] { (void)gpu.cover({}, wanted(rhi::Blend::over, true)); }, "replaces, adds or fades");
    refused("a draw that stores", [&] {
        auto wrong = wanted(rhi::Blend::add, false);
        wrong.slots = fill;
        (void)gpu.cover({}, wrong);
    }, "stores nothing");
    refused("the blend of the scene over a target", [&] {
        (void)gpu.screen({.vertex = "vs", .pixel = "ps", .target = rhi::Format::rgba16f, .blend = rhi::Blend::add});
    }, "only draws in the scene");
    // The draw used the table and all that it binds, so they stay while the frame may be read.
    refused("a table that the frame reads", [&] {
        gpu.fill(tables.tables, table, sparks, std::array{gpu.source(block.parts[0]), gpu.source(image), gpu.source(places), depth});
    }, "A table was replaced");
    gpu.retire(std::move(image));
    scene.draw(sparks, tables.tables, table, each, true); // This frame can still read it.
    gpu.next();
    refused("an image that the last frame gave up", [&] { scene.draw(sparks, tables.tables, table, each, false); }, "was given up before it");
}

// One draw behind the scene, from a panorama or from the atmosphere that the scene has bound.
void behindTheScene() {
    using namespace engine::gpu;
    using test::Recorded;
    Recorded gpu;
    Recorded::Scene scene{gpu, 4};
    engine::materials::SkyPicture source{.width = 4, .height = 2, .levels = 3, .rgb9e5 = std::vector<std::uint32_t>(8 + 2 + 1)};
    PicturePass<Recorded> sky, off;
    check(!off.isPanorama() && !off.isAtmosphere() && !gpu.kernels && !gpu.alive(), "a sky that is off costs nothing");
    sky.create(gpu, {4}, source);
    sky.createAtmosphere(gpu, {1});
    check(sky.isPanorama() && !sky.isAtmosphere() && gpu.kernels == 1 && gpu.alive() == 1, "a panorama is there once and stays");
    sky.draw(scene, true);
    check(scene.draws.size() == 1 && scene.draws[0].program == "sky-ps" && scene.draws[0].reversed && !scene.draws[0].over &&
              scene.draws[0].beside, "a panorama replaces colour and motion");
    source.rgb9e5.pop_back();
    refused("a panorama without its last level", [&] { off.create(gpu, {4}, source); });
    check(!off.isPanorama(), "a refused panorama is not there");
    off.createAtmosphere(gpu, {4});
    off.createAtmosphere(gpu, {4});
    off.draw(scene, false);
    check(off.isAtmosphere() && gpu.kernels == 2 && gpu.alive() == 1 && scene.draws[1].program == "upscale-camera-atmosphere-sky-ps" &&
              !scene.draws[1].beside, "the atmosphere needs no image of its own");
}
// An effect that writes an array and a volume and reads both, as clouds do.
void ownShapes() {
    using engine::gpu::rhi::Shape;
    using engine::gpu::rhi::Slot;
    using engine::gpu::test::Recorded;
    using enum engine::gpu::rhi::BindingAccess;
    Recorded gpu;
    constexpr auto half = engine::gpu::rhi::Format::rgba16f;
    constexpr std::array writes{Slot{.number = 0, .access = store, .format = half, .shape = Shape::layers},
                                Slot{.number = 1, .access = store, .place = 1, .format = half, .shape = Shape::volume}};
    constexpr std::array reads{Slot{.number = 0, .access = sample, .shape = Shape::layers},
                               Slot{.number = 1, .access = sample, .place = 1, .shape = Shape::volume}, Slot{.number = 2, .access = store, .format = half}};
    const auto make = gpu.kernel({"make", "cs", "Make", writes}), use = gpu.kernel({"use", "cs", "Use", reads});
    const auto maps = gpu.image({.size = {8, 8}, .format = half, .label = "Maps", .shape = Shape::layers}); // One layer is no flat image.
    const auto box = gpu.image({.size = {8, 4}, .format = half, .label = "Box", .shape = Shape::volume, .depth = 16});
    const auto out = gpu.image({.size = {8, 8}, .format = half, .label = "Picture"});
    check(gpu.world->items.at(box.id).bytes == 8ull * 8 * 4 * 16, "a volume is charged without its slices");
    auto tables = gpu.tables({3, reads});
    gpu.fill(tables, 0, make, std::array{gpu.source(maps), gpu.source(box)});
    gpu.fill(tables, 1, use, std::array{gpu.source(maps), gpu.source(box), gpu.source(out)});
    Recorded::Recorder recorder(gpu);
    using Change = engine::gpu::rhi::Change<Recorded>;
    using State = engine::gpu::rhi::State;
    recorder.begin("Shapes");
    recorder.order(std::array{Change{&maps, nullptr, State::none, State::write}, Change{&box, nullptr, State::none, State::write}});
    recorder.dispatch(make, tables, 0, {1, 1, 4});
    recorder.order(std::array{Change{&maps, nullptr, State::write, State::read}, Change{&box, nullptr, State::write, State::read},
                              Change{&out, nullptr, State::none, State::write}});
    recorder.dispatch(use, tables, 1, {1, 1, 1});
    recorder.order(std::array{Change{&out, nullptr, State::write, State::read}});
    recorder.end();
    recorder.done();
    refused("a volume where a program reads layers", [&] { gpu.fill(tables, 2, use, std::array{gpu.source(box), gpu.source(maps), gpu.source(out)}); }, "another shape");
    refused("an array where a program writes a flat image", [&] { gpu.fill(tables, 2, use, std::array{gpu.source(maps), gpu.source(box), gpu.source(maps)}); }, "another shape");
    refused("a flat image with layers", [&] { (void)gpu.image({.size = {8, 8}, .format = half, .label = "Flat", .depth = 2}); }, "layers or slices");
    refused("draws into a volume", [&] { (void)gpu.image({.size = {8, 8}, .format = half, .label = "Drawn", .drawn = true, .shape = Shape::volume, .depth = 2}); }, "layers or slices");
}
// The levels of a cube are written as layers, and then a program reads it by direction.
void cubes() {
    using engine::gpu::rhi::Shape;
    using engine::gpu::rhi::Slot;
    using engine::gpu::test::Recorded;
    using enum engine::gpu::rhi::BindingAccess;
    using State = engine::gpu::rhi::State;
    using Change = engine::gpu::rhi::Change<Recorded>;
    Recorded gpu;
    constexpr auto half = engine::gpu::rhi::Format::rgba16f;
    constexpr Slot in{.number = 0, .access = sample, .shape = Shape::layers}, out{.number = 1, .access = store, .format = half, .shape = Shape::layers};
    constexpr std::array first{out}, wrong{Slot{.number = 0, .access = store, .format = half, .shape = Shape::cube}},
        still{Slot{.number = 0, .access = sampler, .across = true}};
    constexpr std::array next{in, out};
    constexpr std::array last{Slot{.number = 0, .access = sample, .shape = Shape::cube}, Slot{.number = 1, .access = storageWrite},
                              Slot{.number = 2, .access = sampler, .repeats = true, .across = true}};
    const auto fill = gpu.kernel({"fill", "cs", "Fill", first}), halve = gpu.kernel({"halve", "cs", "Halve", next}), read = gpu.kernel({"read", "cs", "Read", last});
    const auto sky = gpu.image({.size = {8, 8}, .format = half, .label = "Sky", .levels = 2, .shape = Shape::cube, .depth = 6});
    const auto sum = gpu.buffer({64, "Sum"});
    check(gpu.world->items.at(sky.id).bytes == 8ull * 6 * (8 * 8 + 4 * 4), "a cube keeps its sides in each level");
    auto tables = gpu.tables({4, next});
    gpu.fill(tables, 0, fill, std::array{gpu.source(sky, 0)});
    gpu.fill(tables, 1, halve, std::array{gpu.source(sky, 0), gpu.source(sky, 1)});
    gpu.fill(tables, 2, read, std::array{gpu.source(sky), gpu.source(sum)});
    Recorded::Recorder recorder(gpu);
    recorder.begin("Cube");
    recorder.order(std::array{Change{.image = &sky, .from = State::none, .to = State::write, .level = 0}});
    recorder.dispatch(fill, tables, 0, {1, 1, 6});
    recorder.order(std::array{Change{.image = &sky, .from = State::write, .to = State::read, .level = 0},
                              Change{.image = &sky, .from = State::none, .to = State::write, .level = 1}});
    recorder.dispatch(halve, tables, 1, {1, 1, 6});
    recorder.order(std::array{Change{.image = &sky, .from = State::write, .to = State::read, .level = 1}, Change{nullptr, &sum, State::none, State::write}});
    recorder.dispatch(read, tables, 2, {1, 1, 1});
    recorder.order(std::array{Change{nullptr, &sum, State::write, State::read}});
    recorder.end();
    recorder.done();
    refused("one level where a program reads by direction", [&] { gpu.fill(tables, 3, read, std::array{gpu.source(sky, 0), gpu.source(sum)}); }, "another shape");
    refused("a whole cube where a program reads layers", [&] { gpu.fill(tables, 3, halve, std::array{gpu.source(sky), gpu.source(sky, 1)}); }, "another shape");
    refused("a program that stores into a whole cube", [&] { (void)gpu.kernel({"wrong", "cs", "Wrong", wrong}); }, "one level of a cube");
    refused("a sampler that goes across and does not repeat", [&] { (void)gpu.kernel({"still", "cs", "Still", still}); }, "repeats does so across");
    refused("a cube with five sides", [&] { (void)gpu.image({.size = {8, 8}, .format = half, .label = "Five", .shape = Shape::cube, .depth = 5}); }, "six equal sides");
}
// Each level of a volume comes from the one before, and then a program reads all of them.
void levels() {
    using engine::gpu::rhi::Shape;
    using engine::gpu::rhi::Slot;
    using engine::gpu::test::Recorded;
    using enum engine::gpu::rhi::BindingAccess;
    using State = engine::gpu::rhi::State;
    using Change = engine::gpu::rhi::Change<Recorded>;
    Recorded gpu;
    constexpr auto half = engine::gpu::rhi::Format::rgba16f;
    constexpr Slot in{.number = 0, .access = sample, .shape = Shape::volume}, out{.number = 1, .access = store, .format = half, .shape = Shape::volume};
    constexpr std::array first{out};
    constexpr std::array next{in, out}, last{in, Slot{.number = 1, .access = storageWrite}};
    const auto fill = gpu.kernel({"fill", "cs", "Fill", first}), halve = gpu.kernel({"halve", "cs", "Halve", next}), read = gpu.kernel({"read", "cs", "Read", last});
    const auto noise = gpu.image({.size = {8, 8}, .format = half, .label = "Noise", .levels = 3, .shape = Shape::volume, .depth = 4});
    const auto sum = gpu.buffer({64, "Sum"});
    check(gpu.world->items.at(noise.id).bytes == 8ull * (8 * 8 * 4 + 4 * 4 * 2 + 2 * 2 * 1), "a volume loses slices with each level");
    auto tables = gpu.tables({6, next});
    gpu.fill(tables, 0, fill, std::array{gpu.source(noise, 0)});
    gpu.fill(tables, 1, halve, std::array{gpu.source(noise, 0), gpu.source(noise, 1)});
    gpu.fill(tables, 2, halve, std::array{gpu.source(noise, 1), gpu.source(noise, 2)});
    gpu.fill(tables, 3, read, std::array{gpu.source(noise), gpu.source(sum)});
    gpu.fill(tables, 4, fill, std::array{gpu.source(noise)});
    const auto turn = [&](Recorded::Recorder& recorder, unsigned level, State from, State to) {
        recorder.order(std::array{Change{.image = &noise, .from = from, .to = to, .level = level}});
    };
    const auto chain = [&](Recorded::Recorder& recorder, unsigned made) {
        recorder.begin("Levels");
        for (unsigned level = 0; level < made; ++level) {
            turn(recorder, level, State::none, State::write);
            recorder.dispatch(level ? halve : fill, tables, level, {1, 1, 1});
            turn(recorder, level, State::write, State::read);
        }
        recorder.order(std::array{Change{.buffer = &sum, .from = State::none, .to = State::write}});
    };
    refused("a volume with a level that nobody wrote", [&] {
        Recorded::Recorder recorder(gpu);
        chain(recorder, 2);
        recorder.dispatch(read, tables, 3, {1, 1, 1});
    }, "what nothing wrote");
    Recorded::Recorder rest(gpu);
    rest.order(std::array{Change{.buffer = &sum, .from = State::write, .to = State::read}});
    Recorded::Recorder recorder(gpu);
    chain(recorder, 3);
    recorder.dispatch(read, tables, 3, {1, 1, 1});
    recorder.order(std::array{Change{.buffer = &sum, .from = State::write, .to = State::read}});
    recorder.end();
    recorder.done();
    refused("a level that is still written", [&] {
        recorder.begin("Levels");
        turn(recorder, 0, State::none, State::write);
        recorder.dispatch(fill, tables, 0, {1, 1, 1});
        turn(recorder, 1, State::none, State::write);
        recorder.dispatch(halve, tables, 1, {1, 1, 1});
    }, "in the wrong state");
    turn(recorder, 0, State::write, State::read);
    turn(recorder, 1, State::write, State::read);
    refused("a program that stores into all levels", [&] {
        turn(recorder, engine::gpu::rhi::everyLevel, State::read, State::write);
        recorder.dispatch(fill, tables, 4, {1, 1, 1});
    }, "several levels at once");
    refused("a level that is not there", [&] { (void)gpu.source(noise, 3); }, "level that is not there");
    refused("more levels than halvings", [&] { (void)gpu.image({.size = {8, 8}, .format = half, .label = "Deep", .levels = 5}); }, "that many levels");
}
// A program counts the groups of the next dispatch.
void counted() {
    using engine::gpu::rhi::Slot;
    using engine::gpu::test::Recorded;
    using enum engine::gpu::rhi::BindingAccess;
    using State = engine::gpu::rhi::State;
    using Change = engine::gpu::rhi::Change<Recorded>;
    Recorded gpu;
    constexpr std::array output{Slot{.number = 0, .access = storageWrite}};
    const auto fill = gpu.kernel({"fill", "cs", "Fill", output}), run = gpu.kernel({"run", "cs", "Run", output});
    const auto counts = gpu.buffer({.bytes = 16, .label = "Counts", .indirect = true});
    const auto result = gpu.buffer({64, "Result"});
    auto tables = gpu.tables({3, output});
    gpu.fill(tables, 0, fill, std::array{gpu.source(counts)});
    gpu.fill(tables, 1, run, std::array{gpu.source(result)});
    gpu.fill(tables, 2, run, std::array{gpu.source(counts)});
    Recorded::Recorder recorder(gpu);
    const auto turn = [&](const Recorded::Buffer& buffer, State from, State to) {
        recorder.order(std::array{Change{.buffer = &buffer, .from = from, .to = to}});
    };
    for (unsigned frame = 0; frame < 4; ++frame) {
        recorder.begin("Counted");
        turn(counts, State::none, State::write), turn(result, State::none, State::write);
        recorder.dispatch(fill, tables, 0, {1, 1, 1});
        if (!frame) {
            refused("counts that the dispatch does not wait for", [&] { recorder.dispatch(run, tables, 1, gpu.source(counts), 0); }, "without that state");
            refused("a buffer for storage alone", [&] { turn(result, State::write, State::arguments); }, "made for it");
        }
        turn(counts, State::write, State::arguments);
        if (!frame) {
            refused("counts that the program binds", [&] { recorder.dispatch(run, tables, 2, gpu.source(counts), 0); }, "binds the buffer that counts");
            refused("a place between two counts", [&] { recorder.dispatch(run, tables, 1, gpu.source(counts), 2); }, "not there");
            refused("counts past the end", [&] { recorder.dispatch(run, tables, 1, gpu.source(counts), 8); }, "not there");
            refused("a program that writes counts in use", [&] { recorder.dispatch(fill, tables, 0, {1, 1, 1}); }, "wrong state");
        }
        recorder.dispatch(run, tables, 1, gpu.source(counts), 4);
        check(recorder.work.back().counts == counts.id && recorder.work.back().kernel == "run", "Another buffer counts the groups");
        recorder.end();
        if (!frame)
            refused("counts that stay in use", [&] { recorder.done(); }, "another state");
        turn(counts, State::arguments, State::read), turn(result, State::write, State::read);
        recorder.done();
        gpu.next();
    }
    recorder.begin("Counted");
    refused("counts of an earlier frame in a state that is over", [&] { turn(counts, State::read, State::arguments); }, "did not open");
    using Change = engine::gpu::rhi::Change<Recorded>;
    recorder.order(std::array{Change{.buffer = &counts, .from = State::read, .to = State::read}, Change{.buffer = &counts, .from = State::read, .to = State::arguments}});
    refused("a buffer that one call changes twice", [&] {
        recorder.order(std::array{Change{.buffer = &counts, .from = State::arguments, .to = State::write}, Change{.buffer = &counts, .from = State::write, .to = State::read}});
    }, "changes a resource twice");
    turn(counts, State::write, State::read); // The first of the two still counts here.
    refused("counts of a buffer that rests", [&] { recorder.dispatch(run, tables, 1, gpu.source(counts), 0); }, "without that state");
    recorder.end();
}
// Bytes of a frame go to places of a buffer, together with what another buffer holds.
void loaded() {
    using engine::gpu::test::Recorded;
    using Piece = engine::gpu::rhi::Piece<Recorded>;
    using engine::gpu::rhi::Pack;
    using Bytes = std::vector<std::byte>;
    // An API with memory of its own for a frame ends with what one gets that writes each piece in turn. All copies read that
    // memory after the last byte went there, and a copy over another one waits.
    std::uint32_t seed = 7;
    const auto random = [&](std::uint32_t below) { return (seed = seed * 1664525 + 1013904223) / 65536 % below; };
    unsigned inside = 0, waits = 0, copied = 0, queued = 0;
    const auto write = [](std::span<const std::byte> all, std::uint64_t at, std::span<std::byte> to) {
        std::ranges::copy(all.subspan(std::size_t(at), to.size()), to.begin());
    };
    for (unsigned round = 0; round < 2000; ++round) {
        const bool many = round % 4 == 0; // More than a word has bits, and apart from each other for the most part.
        const std::size_t room = many ? 4096 : 256;
        const auto noise = [&](std::size_t size) {
            Bytes all(size);
            for (auto& one : all)
                one = std::byte(random(256));
            return all;
        };
        const auto other = noise(room), start = noise(room);
        const Recorded::Source from{.id = -1};
        const auto fresh = noise(room);
        const auto packed = [&](std::uint64_t at, std::span<std::byte> to) { write(fresh, at, to); };
        std::vector<Bytes> data(many ? 33 + random(80) : 1 + random(8));
        std::vector<Piece> pieces;
        for (auto& bytes : data) {
            const auto size = 4 * random(20), at = 4 * random(unsigned(room - size) / 4 + 1);
            bytes = noise(size);
            const auto kind = random(4);
            pieces.push_back(kind == 0   ? Piece{.at = at, .from = &from, .size = size}
                             : kind == 1 ? Piece{.at = at, .size = size, .pack = Pack::rows(4, packed)}
                                         : Piece{.at = at, .bytes = bytes});
        }
        if (round % 8 == 0)
            std::ranges::stable_sort(pieces, {}, &Piece::at);
        const auto put = [&](const Piece& piece, Bytes& to) {
            const auto place = std::span(to).subspan(std::size_t(piece.at), std::size_t(piece.length()));
            piece.from ? write(other, 0, place) : piece.put(place);
        };
        auto plain = start, result = start;
        for (const auto& piece : pieces)
            put(piece, plain);
        struct Move {
            Piece piece;
            std::uint64_t at;
        };
        std::vector<Move> moves;
        Bytes memory(engine::gpu::rhi::gathered<Recorded>(pieces));
        engine::gpu::rhi::gather<Recorded>(pieces, [&](std::uint64_t at, const Piece& piece) {
            check(at + piece.length() <= memory.size(), "Bytes past the memory of the frame");
            piece.put(std::span(memory).subspan(std::size_t(at), std::size_t(piece.length())));
        }, [&](const Piece& piece, std::uint64_t at, bool over) {
            check(over || std::ranges::none_of(moves, [&](const Move& move) { return move.piece.touches(piece); }), "A copy over another one does not wait");
            moves.push_back({piece, at}), waits += over;
        });
        inside += unsigned(std::ranges::count_if(pieces, [](const Piece& piece) { return piece.length() != 0; }) - std::ptrdiff_t(moves.size()));
        for (const auto& [piece, at] : moves)
            std::ranges::copy(std::span(piece.from ? other : memory).subspan(at, piece.length()), result.begin() + std::ptrdiff_t(piece.at));
        check(result == plain, "Pieces of a buffer went over each other in another order");
        // A browser: its queue writes first, then the encoder copies.
        auto browser = start;
        std::vector<Piece> recorded; // Each piece goes through the queue unless it cannot.
        for (const bool encoder : {false, true})
            engine::gpu::rhi::queued<Recorded>(pieces, [&](const Piece& piece, bool late) {
                if (!encoder) {
                    const bool has = piece.from || std::ranges::any_of(recorded, [&](const Piece& other) { return piece.touches(other); });
                    check(late == has, "A browser records a copy that it could write, or the other way round");
                    if (late)
                        recorded.push_back(piece);
                }
                if (late != encoder)
                    return;
                put(piece, browser);
                copied += late && !piece.from, queued += !late;
            });
        check(browser == plain, "A browser writes the pieces of a buffer in another order");
        // Little memory: whole rows, each turn full but for the last one of a row that no longer fits.
        std::erase_if(pieces, [](const Piece& piece) { return piece.from != nullptr; });
        auto whole = start, turned = start;
        for (const auto& piece : pieces)
            put(piece, whole);
        const std::uint64_t little = 4 * (1 + random(16));
        engine::gpu::rhi::turns<Recorded>(pieces, little, [&](std::span<const Piece> turn, std::uint64_t bytes) {
            check(bytes && bytes <= little && bytes == engine::gpu::rhi::gathered(turn), "A turn is longer than its memory");
            for (const auto& piece : turn)
                put(piece, turned);
        });
        check(turned == whole, "The turns of a load lose a part of a piece");
    }
    check(inside > 100 && waits > 100 && copied > 100 && queued > 100, "The random pieces never met");

    Recorded gpu;
    const std::array<std::byte, 16> bytes{};
    const auto part = [&](std::uint64_t at, std::size_t size) { return Piece{.at = at, .bytes = std::span(bytes).first(size)}; };
    const auto old = gpu.buffer({.bytes = 16, .label = "Old"});
    const auto held = gpu.source(old);
    const Piece kept{.from = &held, .size = 16};
    {
        Recorded::Recorder recorder(gpu);
        refused("pieces that leave a hole in a new buffer", [&] { recorder.load(gpu, old, std::array{part(4, 8)}); }, "nobody wrote");
    }
    gpu.next();
    Recorded::Recorder first(gpu);
    first.load(gpu, old, std::array{part(0, 16), part(4, 8), Piece{}});
    check(first.work.back().kernel == "load" && first.work.back().pieces.size() == 3 && first.work.back().pieces[1].at == 4, "The stand-in lost a piece");
    refused("a second load in one frame", [&] { first.load(gpu, old, std::array{part(0, 16)}); }, "has used");
    first.done();
    gpu.next();

    // A larger buffer takes over what the old one held, below what is new.
    const auto grown = gpu.buffer({.bytes = 32, .label = "Grown", .zeroed = true});
    Recorded::Recorder recorder(gpu);
    refused("a piece past the end", [&] { recorder.load(gpu, grown, std::array{part(24, 16)}); }, "past its buffer");
    gpu.next();
    refused("a piece between two steps", [&] { recorder.load(gpu, grown, std::array{part(2, 4)}); }, "past its buffer");
    gpu.next();
    refused("more than the source has", [&] { recorder.load(gpu, grown, std::array{Piece{.from = &held, .size = 32}}); }, "does not have");
    gpu.next();
    refused("a buffer that reads itself", [&] { recorder.load(gpu, old, std::array{kept}); }, "does not have");
    gpu.next();
    refused("two sources of one piece", [&] { recorder.load(gpu, grown, std::array{Piece{.bytes = bytes, .from = &held, .size = 16}}); }, "two places");
    gpu.next();
    recorder.zero(grown);
    recorder.load(gpu, grown, std::array{kept, part(12, 8)});
    check(recorder.work.back().reads == std::vector<int>{old.id} && recorder.work.back().writes == std::vector<int>{grown.id}, "A load says nothing about its source");
    recorder.done();
    gpu.next();
    recorder.begin("Open");
    refused("pieces inside a scope", [&] { recorder.load(gpu, grown, std::array{part(0, 4)}); }, "inside a scope");
}
// What an effect loads before its first frame, and what it copies into a buffer of the scene.
void loadedBefore() {
    using engine::gpu::test::Recorded;
    using Piece = engine::gpu::rhi::Piece<Recorded>;
    using Region = engine::gpu::rhi::CopyRegion;
    Recorded gpu;
    constexpr std::uint64_t row = 48, size = 100u * row;
    std::uint64_t next = 0;
    const auto rows = [&](std::uint64_t at, std::span<std::byte> room) {
        check(at == next && !room.empty() && room.size() % row == 0, "A function writes a part of a row, or leaves one out");
        next = at + room.size();
        std::ranges::fill(room, std::byte(at / 4096 + 1));
    };
    const Piece all{.size = size, .pack = engine::gpu::rhi::Pack::rows(row, rows)};
    auto made = gpu.buffer({.bytes = size, .label = "Rows"});
    gpu.load(made, std::array{all}, "Rows");
    check(next == size && gpu.loads.size() == 1 && gpu.loads[0].piece.bytes.size() == size && gpu.turnsWaited == 1, "A load before a frame is not whole");
    next = 0;
    refused("a load of a buffer that a frame has used", [&] {
        Recorded::Recorder recorder(gpu);
        recorder.load(gpu, made, std::array{all});
        gpu.load(made, std::array{all}, "Rows");
    }, "a new buffer");
    gpu.next();

    // More than the memory that a native API may take at once.
    const std::uint64_t large = engine::gpu::rhi::loadedAtOnce / row * row + row;
    unsigned parts = 0;
    engine::gpu::rhi::turns<Recorded>(std::array{Piece{.size = large, .pack = engine::gpu::rhi::Pack::rows(row, rows)}}, engine::gpu::rhi::loadedAtOnce,
        [&](std::span<const Piece> turn, std::uint64_t bytes) {
            check(turn.size() == 1 && turn[0].at == (parts ? large - row : 0) && bytes == (parts ? row : large - row), "A large load splits inside of a row");
            ++parts;
        });
    check(parts == 2, "A large load comes at once");
    auto lost = gpu.buffer({.bytes = size, .label = "Rows"});
    gpu.refuse = 1, next = 0;
    std::string why;
    try {
        gpu.load(lost, std::array{all}, "Rows");
    } catch (const std::runtime_error& error) {
        why = error.what();
    }
    check(why == "Rows: no memory to load 4800 bytes" && !next, "A load without memory does not name the buffer and the size");
    refused("a source before any frame", [&] {
        const auto from = gpu.source(made);
        gpu.load(lost, std::array{Piece{.from = &from, .size = size}}, "Rows");
    }, "Only pieces of the processor");
    refused("half a row", [&] { gpu.load(lost, std::array{Piece{.size = size - 4, .pack = all.pack}}, "Rows"); }, "inside of a row");
    refused("a hole", [&] { next = row; gpu.load(lost, std::array{Piece{.at = row, .size = row, .pack = all.pack}}, "Rows"); }, "nobody wrote");
    next = 0;
    gpu.load(lost, std::array{Piece{.size = 2 * row, .pack = all.pack}}, "Rows"); // With room for more.

    const Recorded::Lent scene{.source = {.id = -4, .bytes = 1024}, .written = true}, closed{.source = {.id = -4, .bytes = 1024}};
    const auto from = gpu.source(made);
    const auto copy = [&](const Recorded::Source& from, const Recorded::Lent& to, std::vector<Region> regions) {
        Recorded::Recorder recorder(gpu);
        const Recorded::Lent* loan[] = {&to};
        recorder.borrow(loan);
        recorder.copy(from, to, regions);
        recorder.give(loan);
        recorder.done();
        return std::move(recorder.work.back());
    };
    const std::vector<Region> apart{{0, 64, 64}, {64, 256, 128}};
    const auto work = copy(from, scene, apart);
    check(work.reads == std::vector<int>{made.id} && work.writes == std::vector<int>{-4} && work.regions == apart, "A copy into the scene says something else");
    const auto few = copy(gpu.source(lost), scene, {{0, 64, 2 * row}});
    check(few.regions.size() == 1, "The first rows of a buffer do not count without the rest");
    refused("rows that nobody wrote", [&] { (void)copy(gpu.source(lost), scene, {{row, 64, 2 * row}}); }, "nothing wrote");
    refused("ranges that meet", [&] { (void)copy(from, scene, {{0, 64, 64}, {64, 124, 64}}); }, "meet");
    refused("a range past the scene", [&] { (void)copy(from, scene, {{0, 1000, 64}}); }, "past its buffer");
    refused("a range past its source", [&] { (void)copy(from, scene, {{size - 32, 0, 64}}); }, "past its buffer");
    refused("a buffer that is lent for reading", [&] { (void)copy(from, closed, apart); }, "did not borrow");
    refused("two copies that nothing orders", [&] {
        Recorded::Recorder recorder(gpu);
        const Recorded::Lent* loan[] = {&scene};
        recorder.borrow(loan);
        recorder.copy(from, scene, apart);
        recorder.copy(from, scene, apart);
    }, "before the writes there are over");
}
// Maps that change in turns read a level before a program wrote it. Such images start as zeros.
void zeros() {
    using engine::gpu::rhi::Slot;
    using engine::gpu::test::Recorded;
    using enum engine::gpu::rhi::BindingAccess;
    using State = engine::gpu::rhi::State;
    using Change = engine::gpu::rhi::Change<Recorded>;
    Recorded gpu;
    constexpr auto half = engine::gpu::rhi::Format::rgba16f;
    constexpr std::array slots{Slot{.number = 0, .access = sample}, Slot{.number = 1, .access = storageRead}, Slot{.number = 2, .access = storageWrite}};
    const auto read = gpu.kernel({"read", "cs", "Read", slots});
    const auto map = gpu.image({.size = {8, 8}, .format = half, .label = "Map", .levels = 4, .zeroed = true});
    const auto counts = gpu.buffer({.bytes = 64, .label = "Counts", .zeroed = true}), sum = gpu.buffer({64, "Sum"});
    auto tables = gpu.tables({1, slots});
    gpu.fill(tables, 0, read, std::array{gpu.source(map), gpu.source(counts), gpu.source(sum)});
    Recorded::Recorder recorder(gpu);
    const auto turn = [&](State from, State to) { recorder.order(std::array{Change{.buffer = &sum, .from = from, .to = to}}); };
    const auto step = [&] {
        recorder.begin("Zeros");
        turn(State::none, State::write);
        recorder.dispatch(read, tables, 0, {1, 1, 1});
    };
    refused("an image that nobody cleared", step, "what nothing wrote");
    refused("a clear inside a scope", [&] { recorder.zero(map); }, "inside a scope");
    turn(State::write, State::read);
    recorder.end();
    recorder.zero(map);
    refused("a buffer that nobody cleared", step, "what nothing wrote");
    turn(State::write, State::read);
    recorder.end();
    recorder.zero(counts);
    step();
    turn(State::write, State::read);
    recorder.end();
    recorder.done();
    refused("a clear of an ordinary buffer", [&] { recorder.zero(sum); }, "not made for it");
    // The list was submitted, so the next frame reads them as they are. One that is abandoned takes its clears back.
    gpu.next();
    step();
    turn(State::write, State::read);
    recorder.end();
    gpu.abandon();
    const auto late = gpu.image({.size = {8, 8}, .format = half, .label = "Late", .zeroed = true});
    auto again = gpu.tables({1, slots});
    gpu.fill(again, 0, read, std::array{gpu.source(late), gpu.source(counts), gpu.source(sum)});
    const auto second = [&] {
        recorder.begin("Zeros");
        turn(State::none, State::write);
        recorder.dispatch(read, again, 0, {1, 1, 1});
    };
    recorder.zero(late);
    gpu.abandon();
    refused("a clear that was lost with its list", second, "what nothing wrote");
    turn(State::write, State::read);
    recorder.end();
    recorder.zero(late);
    second();
    turn(State::write, State::read);
    recorder.end();
    gpu.next();
    // Direct3D 12 turns a buffer readable when a program reads it, so a later write in that list cannot start from nothing.
    refused("a write after a read that did not open the buffer", [&] {
        recorder.begin("Zeros");
        turn(State::none, State::write);
        recorder.dispatch(read, again, 0, {1, 1, 1});
        recorder.order(std::array{Change{.buffer = &counts, .from = State::none, .to = State::write}});
    }, "did not open");
}
// Maps grow with a copy of what they hold, a program fills the next level of the noise through a buffer, and the processor
// sends a picture between its constants.
void copies() {
    using engine::gpu::rhi::Copy;
    using engine::gpu::rhi::Shape;
    using engine::gpu::rhi::Slot;
    using engine::gpu::test::Recorded;
    using enum engine::gpu::rhi::BindingAccess;
    using State = engine::gpu::rhi::State;
    using Change = engine::gpu::rhi::Change<Recorded>;
    Recorded gpu;
    constexpr auto byte4 = engine::gpu::rhi::Format::rgba8;
    const auto image = [&](Shape shape, unsigned depth, unsigned levels = 1) {
        return gpu.image({.size = {8, 8}, .format = byte4, .label = "Map", .levels = levels, .shape = shape, .depth = depth, .zeroed = true, .copied = true});
    };
    const auto small = image(Shape::layers, 2), large = image(Shape::layers, 5), noise = image(Shape::volume, 8, 2), flat = image(Shape::flat, 1);
    const auto plain = gpu.image({.size = {8, 8}, .format = byte4, .label = "Plain", .zeroed = true});
    constexpr std::array slots{Slot{.number = 0, .access = storageWrite}};
    const auto make = gpu.kernel({"make", "cs", "Make", slots});
    const auto rows = gpu.buffer({Copy::row(4, 4) * 4 * 4, "Rows"});
    auto block = gpu.block({.bytes = 8192, .label = "Constants"});
    auto tables = gpu.tables({1, slots});
    gpu.fill(tables, 0, make, std::array{gpu.source(rows)});
    check(Copy::row(4, 4) == 256 && Copy::row(65, 4) == 512, "rows start at steps of 256 bytes");
    const std::vector<std::byte> list(512 + 256 * 8);
    const auto constants = gpu.write(block, list, false);
    Recorded::Recorder recorder(gpu);
    refused("a copy of what nobody wrote", [&] { recorder.copy(small, large, {.size = {8, 8}, .depth = 2}); }, "what nothing wrote");
    for (const auto* one : {&small, &large, &noise, &flat, &plain})
        recorder.zero(*one);
    recorder.begin("Copies");
    recorder.copy(small, large, {.size = {8, 8}, .depth = 2, .to = {0, 0, 3}});
    const auto turn = [&](State from, State to) { recorder.order(std::array{Change{.buffer = &rows, .from = from, .to = to}}); };
    turn(State::none, State::write);
    recorder.dispatch(make, tables, 0, {1, 1, 1});
    const Copy next{.size = {4, 4}, .depth = 4, .level = 1, .texel = 4};
    refused("rows that a program still writes", [&] { recorder.copy(gpu.source(rows), noise, next); }, "does not rest");
    turn(State::write, State::read);
    recorder.copy(gpu.source(rows), noise, next);
    recorder.copy(gpu.part(constants, 512, 256 * 8), flat, {.size = {8, 8}, .texel = 4});
    recorder.end();
    recorder.done();
    check(recorder.work.back().kernel == "fill" && recorder.work.back().writes == std::vector{flat.id}, "the copies keep their order");
    refused("layers past the end", [&] { recorder.copy(small, large, {.size = {8, 8}, .depth = 2, .to = {0, 0, 4}}); }, "past its image");
    refused("a box past the edge", [&] { recorder.copy(small, large, {.size = {8, 8}, .from = {1, 0, 0}}); }, "past its image");
    refused("slices that a level lost", [&] { recorder.copy(gpu.source(rows), noise, {.size = {4, 4}, .depth = 4, .to = {0, 0, 1}, .level = 1, .texel = 4}); }, "past its image");
    refused("an image that no copy may use", [&] { recorder.copy(flat, plain, {.size = {8, 8}}); }, "do not fit");
    refused("an image into itself", [&] { recorder.copy(flat, flat, {.size = {8, 8}}); }, "do not fit");
    refused("rows past the constants", [&] { recorder.copy(gpu.part(constants, 1024, 256 * 8), flat, {.size = {8, 8}, .texel = 4}); }, "past its buffer");
    refused("rows between two steps", [&] { recorder.copy(gpu.part(constants, 256, 256 * 8), flat, {.size = {8, 8}, .texel = 4}); }, "between two steps");
    refused("rows of other texels", [&] { recorder.copy(constants, flat, {.size = {8, 8}, .texel = 8}); }, "another kind");
    refused("rows into layers", [&] { recorder.copy(constants, large, {.size = {8, 8}, .texel = 4}); }, "flat image or a volume");
}
// Packed bits are no colours, a browser stores into fewer formats, and the samplers of one program differ in their edge and filter.
void formats() {
    using engine::gpu::rhi::Format;
    using engine::gpu::rhi::Shape;
    using engine::gpu::rhi::Slot;
    using engine::gpu::rhi::Texel;
    using engine::gpu::test::Recorded;
    using enum engine::gpu::rhi::BindingAccess;
    Recorded gpu;
    constexpr std::array slots{Slot{.number = 0, .access = sampler}, Slot{.number = 1, .access = sampler, .place = 1, .repeats = true},
                               Slot{.number = 2, .access = sample, .texel = Texel::integer}, Slot{.number = 3, .access = sample, .place = 1, .texel = Texel::exact},
                               Slot{.number = 4, .access = store, .format = Format::rgba32u}};
    const auto pack = gpu.kernel({"pack", "cs", "Pack", slots});
    const auto image = [&](Format format) { return gpu.image({.size = {8, 8}, .format = format, .label = "Texels"}); };
    const auto bits = image(Format::rg32u), depth = image(Format::r32f), out = image(Format::rgba32u), colour = image(Format::rgba8);
    check(engine::gpu::rhi::texelBytes(Format::rgba32u) == 16 && engine::gpu::rhi::texelBytes(Format::rg32u) == 8 &&
              engine::gpu::rhi::texelBytes(Format::rgba16u) == 8 && engine::gpu::rhi::texelBytes(Format::r32f) == 4, "the bytes of a texel");
    auto tables = gpu.tables({1, slots});
    const auto fill = [&](const auto& first, const auto& second, const auto& third) {
        gpu.fill(tables, 0, pack, std::array{gpu.source(first), gpu.source(second), gpu.source(third)});
    };
    fill(bits, depth, out);
    fill(image(Format::rgba16u), depth, out);
    refused("colours as bits", [&] { fill(colour, depth, out); }, "reads texels of another kind");
    refused("bits as numbers", [&] { fill(bits, bits, out); }, "reads texels of another kind");
    refused("a store into another format", [&] { fill(bits, depth, bits); }, "stores texels of another kind");
    refused("two channels that a program stores", [&] { (void)image(Format::rg8); }, "Nothing can write");
    const auto noise = gpu.image({.size = {8, 8}, .format = Format::rg8, .label = "Noise", .shape = Shape::volume, .depth = 8, .copied = true, .stored = false});
    constexpr std::array one{Slot{.number = 0, .access = store, .format = Format::rg8, .shape = Shape::volume}};
    const auto make = gpu.kernel({"make", "cs", "Make", one});
    refused("a store into what copies fill", [&] { gpu.fill(tables, 0, make, std::array{gpu.source(noise)}); }, "stores texels of another kind");
    constexpr std::array odd{Slot{.number = 0, .access = sample, .repeats = true}};
    refused("an image that repeats", [&] { (void)gpu.kernel({"odd", "cs", "Odd", odd}); }, "Only a sampler");
    using engine::gpu::rhi::Filter;
    constexpr std::array filters{Slot{.number = 0, .access = sampler}, Slot{.number = 1, .access = sampler, .place = 1, .filter = Filter::nearest},
                                 Slot{.number = 2, .access = sampler, .place = 2, .repeats = true, .filter = Filter::linear},
                                 Slot{.number = 3, .access = sampler, .place = 3, .repeats = true, .filter = Filter::anisotropic}};
    check(gpu.kernel({"filters", "cs", "Filters", filters}).slots[3] != filters[2], "each sampler of a program has a filter of its own");
    constexpr std::array sharp{Slot{.number = 0, .access = sample, .filter = Filter::nearest}};
    refused("an image with a filter", [&] { (void)gpu.kernel({"sharp", "cs", "Sharp", sharp}); }, "Only a sampler");
    constexpr std::array compared{Slot{.number = 0, .access = sample, .texel = Texel::depth}, Slot{.number = 1, .access = sampler, .compare = true, .filter = Filter::nearest}};
    refused("a comparison with a filter", [&] { (void)gpu.kernel({"near", "cs", "Near", compared}); }, "blends as it does");
}
// A map that a frame in flight still reads gives way to a larger one, and so does the block of its constants.
void retiring() {
    using engine::gpu::rhi::Slot;
    using engine::gpu::test::Recorded;
    using enum engine::gpu::rhi::BindingAccess;
    using State = engine::gpu::rhi::State;
    using Change = engine::gpu::rhi::Change<Recorded>;
    Recorded gpu;
    constexpr auto half = engine::gpu::rhi::Format::rgba16f;
    constexpr std::array slots{Slot{.number = 0, .access = uniform, .block = true}, Slot{.number = 1, .access = store, .format = half}};
    const auto draw = gpu.kernel({"draw", "cs", "Draw", slots});
    const auto image = [&](unsigned size) { return gpu.image({.size = {size, size}, .format = half, .label = "Map"}); };
    auto map = image(8);
    auto block = gpu.block({256, "Constants"});
    Recorded::Recorder recorder(gpu);
    const auto record = [&] {
        auto tables = gpu.tables({1, slots});
        const std::array<std::byte, 16> values{};
        gpu.fill(tables, 0, draw, std::array{gpu.write(block, values, false), gpu.source(map)});
        recorder.begin("Map");
        recorder.part("Draw");
        recorder.order(std::array{Change{.image = &map, .from = State::none, .to = State::write}});
        recorder.dispatch(draw, tables, 0, {1, 1, 1});
        recorder.order(std::array{Change{.image = &map, .from = State::write, .to = State::read}});
        recorder.end();
    };
    const auto before = gpu.alive();
    record();
    gpu.retire(std::exchange(map, image(16)));
    gpu.retire(std::exchange(block, gpu.block({512, "Constants"})));
    for (unsigned i = 1; i < Recorded::flights; ++i)
        gpu.next();
    check(gpu.alive() == before + 1 + int(Recorded::flights), "what submitted work reads went away");
    record();
    for (unsigned i = 0; i <= Recorded::flights; ++i)
        gpu.next();
    check(gpu.alive() == before && recorder.parts == std::vector<std::string>{"Draw", "Draw"}, "what nothing reads any more stayed");
    refused("a part outside of a scope", [&] { recorder.part("Alone"); }, "outside of a scope");

    // A frame that records can still use what it gives up, and the next one cannot.
    const auto buffer = [&] { return gpu.buffer({.bytes = 16, .label = "Bytes", .zeroed = true}); };
    using Piece = engine::gpu::rhi::Piece<Recorded>;
    auto old = buffer();
    const auto from = gpu.source(old);
    recorder.zero(old);
    gpu.next();
    const auto grown = buffer(), late = buffer();
    recorder.zero(grown);
    gpu.retire(std::move(old));
    recorder.load(gpu, grown, std::array{Piece{.from = &from, .size = 16}});
    gpu.next();
    refused("bytes that an earlier frame gave up", [&] { recorder.load(gpu, late, std::array{Piece{.from = &from, .size = 16}}); }, "given up before it");
    // What goes before the first command is gone for that frame too.
    gpu.next();
    auto other = buffer();
    const auto early = gpu.source(other);
    recorder.zero(other);
    gpu.next();
    gpu.retire(std::move(other));
    refused("bytes that went before the frame recorded", [&] { recorder.load(gpu, late, std::array{Piece{.from = &early, .size = 16}}); }, "given up before it");
}
// The graphics card is some submissions behind, and looks at the memory of a frame when it gets there. Views count their frames
// for themselves, so nothing here asks for such a number.
void pending() {
    using Memory = std::shared_ptr<std::vector<unsigned>>;
    struct Sent {
        std::uint64_t serial;
        std::vector<std::pair<Memory, unsigned>> loads;
        std::vector<std::weak_ptr<int>> uses;
    };
    std::uint32_t seed = 3;
    const auto random = [&](std::uint32_t below) { return (seed = seed * 1664525 + 1013904223) / 65536 % below; };
    engine::gpu::rhi::Staging<Memory> staging;
    engine::gpu::rhi::Pending<std::shared_ptr<int>> retired;
    std::vector<Sent> queue;
    std::uint64_t latest = 0, done = 0;
    unsigned made = 0, value = 0;
    auto held = std::make_shared<int>();
    const auto finished = [&](std::uint64_t serial) { return serial <= done; };
    const auto run = [&] { // The first submission of the queue.
        for (const auto& [memory, wrote] : queue.front().loads)
            check(std::ranges::count(*memory, wrote) == std::ptrdiff_t(memory->size()), "The processor wrote over bytes that a sent frame reads");
        for (const auto& use : queue.front().uses)
            check(!use.expired(), "Something went away that a sent frame uses");
        done = queue.front().serial;
        queue.erase(queue.begin());
    };
    enum class End { sent, partly, lost }; // Only the first is reported.
    const auto frame = [&](unsigned loads, unsigned bytes, unsigned gives, End end, bool early = false) {
        staging.begin(latest, finished), retired.begin(latest);
        retired.free(finished);
        if (early) // Before the list opens, so this frame must not use it.
            retired.retire(std::exchange(held, std::make_shared<int>()), latest), retired.free(finished);
        retired.open();
        Sent next{latest + 1, {}, {}};
        for (unsigned i = 0; i < loads; ++i) {
            const auto& memory = staging.take(bytes, finished, [&](std::uint64_t room) {
                ++made;
                return std::make_shared<std::vector<unsigned>>(room);
            });
            check(memory->size() >= bytes, "Too little memory for a frame");
            std::ranges::fill(*memory, ++value);
            next.loads.emplace_back(memory, value);
        }
        next.uses.push_back(held);
        for (unsigned i = 0; i < gives; ++i) {
            retired.retire(std::exchange(held, std::make_shared<int>()), latest);
            retired.free(finished);
            next.uses.push_back(held);
        }
        if (end == End::lost)
            return;
        queue.push_back(std::move(next));
        ++latest;
        if (end == End::sent) {
            staging.submitted(latest), retired.submitted(latest);
            if (gives) // Between two frames.
                retired.retire(std::exchange(held, std::make_shared<int>()), latest), retired.free(finished);
        }
    };
    const auto drain = [&] {
        while (!queue.empty())
            run();
    };
    // Two views with three frames in flight each.
    for (unsigned i = 0; i < 2000; ++i) {
        frame(1 + random(2), 1 + random(64), random(3), std::array{End::sent, End::sent, End::partly, End::lost}[random(4)], random(2));
        while (queue.size() > random(7))
            run();
    }
    // Then nothing grows any more, also when no frame gets out.
    drain();
    const auto steady = [&](End end) {
        for (unsigned i = 0; i < 20; ++i)
            frame(1, 64, 0, end), drain();
        const auto before = made;
        for (unsigned i = 0; i < 100; ++i)
            frame(1, 64, 0, end), drain();
        check(made == before, "A steady frame asks for memory again");
    };
    steady(End::sent), steady(End::partly), steady(End::lost);
    // A few bytes leave the large part to those that need it.
    const auto once = [&](unsigned bytes) {
        return staging.take(bytes, finished, [&](std::uint64_t room) {
            ++made;
            return std::make_shared<std::vector<unsigned>>(room);
        })->size();
    };
    staging.begin(latest, finished);
    check(once(4096) == 4096 && once(16) >= 16, "Too little memory");
    staging.begin(latest, finished);
    const auto kept = made;
    check(once(16) < 4096 && once(4096) == 4096 && made == kept, "A few bytes took the memory of a large load");
    // The memory of a large load goes back when nothing needs it any more, but not before the graphics card has read it.
    std::weak_ptr<std::vector<unsigned>> large;
    const auto small = [&](unsigned frames) {
        for (unsigned i = 0; i < frames; ++i)
            staging.begin(latest, finished), once(16), staging.submitted(++latest);
    };
    staging.begin(latest, finished);
    large = staging.take(8192, finished, [](std::uint64_t room) { return std::make_shared<std::vector<unsigned>>(room); });
    staging.submitted(++latest);
    small(1000);
    check(!large.expired(), "The memory of a load went before the graphics card read it");
    done = latest, small(1);
    check(large.expired(), "The memory of a large load stays for good");
    done = latest;
    // Two whole pictures in one frame. Their memory goes back soon after they were read, and a part that is not large stays.
    engine::gpu::rhi::Staging<unsigned> pictures;
    constexpr auto LARGE = decltype(pictures)::LARGE;
    const auto load = [&](std::uint64_t bytes) { return pictures.take(bytes, finished, [&](std::uint64_t) { return ++made; }); };
    pictures.begin(latest, finished), load(LARGE + 1), load(LARGE + 1), pictures.submitted(++latest);
    pictures.begin(latest, finished);
    check(pictures.extra() == 2 * LARGE, "The memory of a picture went before the graphics card read it");
    pictures.submitted(++latest), done = latest;
    const auto idle = [&](std::uint64_t submissions) {
        for (std::uint64_t i = 0; i < submissions; ++i)
            pictures.begin(latest, finished), pictures.submitted(++latest), done = latest;
    };
    idle(decltype(pictures)::LARGE_REST);
    pictures.begin(latest, finished);
    const auto gone = made; // The sum leaves out the largest part, so one that stayed shows here.
    load(LARGE + 1);
    check(!pictures.extra() && made == gone + 1, "The memory of a picture stays when nothing reads it any more");
    const auto part = load(LARGE);
    pictures.submitted(++latest), done = latest, idle(200), pictures.begin(latest, finished);
    check(load(LARGE) == part, "A part that every frame can use goes away");
    pictures.submitted(++latest), done = latest;
    // They go back as soon when each frame after them loads a few bytes, also while the small parts are all on their way.
    {
        engine::gpu::rhi::Staging<unsigned> mixed;
        std::uint64_t sent = 0, read = 0;
        unsigned pieces = 0;
        const auto over = [&](std::uint64_t serial) { return serial <= read; };
        const auto take = [&](std::uint64_t bytes) { (void)mixed.take(bytes, over, [&](std::uint64_t) { return ++pieces; }); };
        const auto each = [&](unsigned frames, unsigned behind, bool loads) {
            for (unsigned i = 0; i < frames; ++i) {
                mixed.begin(sent, over);
                if (loads)
                    take(16);
                mixed.submitted(++sent), read = sent - behind;
            }
        };
        mixed.begin(sent, over), take(LARGE + 1), take(LARGE + 1), take(16), mixed.submitted(++sent), read = sent;
        each(10, 0, false), each(100, 2, true);
        read = sent, mixed.begin(sent, over);
        const auto before = pieces;
        take(LARGE + 1), take(LARGE + 1);
        check(pieces == before + 2, "A few bytes in every frame keep the memory of two pictures");
    }
    // A world that streams 20 MB in every frame finds them again, however many views the frame has. The memory for the frames in
    // flight and the one that is being recorded is all that it asks for. In the second half each view loads a few bytes first.
    for (const unsigned views : {1u, 2u, 17u}) {
        engine::gpu::rhi::Staging<unsigned> stream;
        std::uint64_t sent = 0;
        unsigned pieces = 0;
        for (unsigned i = 0; i < 40 * views; ++i) {
            const auto read = [&](std::uint64_t serial) { return serial + 3 * views <= sent; };
            stream.begin(sent, read);
            if (i >= 20 * views)
                (void)stream.take(16, read, [](std::uint64_t) { return 0u; });
            if (i % views == 0)
                (void)stream.take(20 << 20, read, [&](std::uint64_t) { return ++pieces; });
            stream.submitted(++sent);
        }
        check(pieces == 4, "A world that streams asks for memory while it plays");
    }
    const std::weak_ptr<int> last = held;
    frame(0, 0, 1, End::lost);
    check(!last.expired(), "A frame lost what it gave up while it was recorded");
    frame(0, 0, 0, End::lost);
    check(last.expired() && !retired.size(), "A frame that was given up keeps its memory");
}
// Programs compile one after the other beside the frames. A pipeline that goes away waits for the one that is being made.
void worker() {
    using engine::gpu::rhi::Worker;
    std::vector<int> done;
    std::set<std::thread::id> threads;
    const auto job = [&](int number) {
        return [&, number] { done.push_back(number), threads.insert(std::this_thread::get_id()); };
    };
    {
        std::promise<void> started, go;
        std::jthread ends;
        {
            Worker worker;
            worker.add([&, wait = go.get_future().share()] {
                started.set_value();
                wait.wait();
                done.push_back(0);
            });
            worker.add(job(1));
            started.get_future().wait();
            check(done.empty(), "a frame waited for a program");
            ends = std::jthread([&] {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                go.set_value();
            });
        }
        check(done == std::vector{0}, "the end did not wait for the program that was being made, or for no other");
    }
    done.clear();
    for (int round = 0; round < 2; ++round) { // Also when it had nothing left to do.
        std::promise<void> last;
        Worker again;
        for (int number = 1; number <= 3; ++number)
            again.add(job(3 * round + number));
        again.add([&] { last.set_value(); });
        last.get_future().wait();
        again.add(job(0));
        std::promise<void> end;
        again.add([&] { end.set_value(); });
        end.get_future().wait();
    }
    check(done == std::vector{1, 2, 3, 0, 4, 5, 6, 0} && !threads.contains(std::this_thread::get_id()), "the programs lost their order");
}
} // namespace

int main() {
    try {
        abandonedViews();
        sequence();
        refusal();
        viewInputs();
        visibleSky();
        parallelCameras();
        farPlane();
        pictures();
        inTheScene();
        behindTheScene();
        ownShapes();
        cubes();
        levels();
        zeros();
        copies();
        formats();
        counted();
        loaded();
    loadedBefore();
        retiring();
        pending();
        worker();
        std::puts("sky schedule: ok");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
