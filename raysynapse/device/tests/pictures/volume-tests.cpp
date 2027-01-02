// SPDX-License-Identifier: MIT
// A short burner spans a black wall. A cyan screen in front hides part of
// the flame. Advance by one fixed tick, pause and reproduce the first step.
#include "test-scene.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;
using Technique = gpu::VolumeTechnique;

void check(const gpu::Config& config, const fs::path& output, unsigned samples, Technique technique) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "wall", .base = {0, 0, 0, 1}, .unlit = true},
                       {.name = "screen", .base = {0, 1, 1, 1}, .unlit = true}};
    auto& screen = scene.nodes[1].local;
    screen = glm::mat4(1);
    screen[0][0] = .06f;
    screen[1][1] = .3f;
    screen[3] = {.09f, 0, 1.5f, 1};
    scene.updateWorld();
    constexpr unsigned cells = 16384;
    const bool reduced = technique == Technique::reduced;
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .volumes = 1,
                            .volumeCells = cells,
                            .volumeTechnique = technique});
    const std::string profile = "volume-" + std::to_string(samples) + (reduced ? "-reduced-" : "-full-");
    std::printf("%s on %s\n", profile.c_str(), pipeline.adapter().c_str());
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    // At 60 Hz a strength of two admits about 59% of the fuel in one
    // tick. Feed a lean, hot mixture so the first frame already contains
    // a luminous reaction front.
    const gpu::VolumeSource source{.a = {-.18f, -.21f, .6f},
                                   .b = {.18f, -.21f, .6f},
                                   .radius = .2f,
                                   .strength = 2,
                                   .fuel = .15f,
                                   .heat = 1.3f,
                                   .breakup = 0};
    gpu::Volume fire{.id = 7,
                     .lower = {-.4f, -.48f, .2f},
                     .upper = {.4f, 1.12f, 1},
                     .sources = std::span(&source, 1),
                     .turbulence = 0,
                     .roll = 0,
                     .flame = {.haze = 0},
                     .steady = true};
    const auto grid = gpu::detail::volumeCells(fire, reduced ? gpu::detail::reducedCells(cells) : cells);
    const auto draw = [&](const char* name, unsigned count, unsigned steps) {
        gpu::test::drawVolumes(pipeline, [&] { pipeline.draw(view, light, effects); });
        const auto state = pipeline.volumeState();
        std::printf("%s%s technique %u, %u drawn, %u steps, %ux%ux%u, %llu bytes\n", profile.c_str(), name,
                    unsigned(state.technique), state.drawn, state.steps, state.cells.x, state.cells.y,
                    state.cells.z, static_cast<unsigned long long>(state.bytes));
        if (state.technique != technique || state.volumes != count || state.drawn != count ||
            state.steps != steps || state.slowed || state.reason.empty() == reduced ||
            (count && (state.cells != grid.count || !state.bytes)))
            throw std::runtime_error(profile + name + " unexpected volume state");
        pipeline.capture(output / (profile + name + ".png"));
    };
    pipeline.setVolumes({}, 0);
    draw("off", 0, 0);
    const auto list = std::span(&fire, 1);
    // A fresh volume takes a single step even when no time has elapsed.
    pipeline.setVolumes(list, 0);
    draw("first", 1, 1);
    pipeline.setVolumes(list, 1. / 60);
    draw("next", 1, 1);
    pipeline.setVolumes(list, 0);
    draw("hold", 1, 0);
    auto bad = fire;
    bad.upper.x = bad.lower.x;
    try {
        pipeline.setVolumes(std::span(&bad, 1), 0);
        throw std::runtime_error("A volume with a collapsed box was accepted");
    } catch (const std::invalid_argument&) {
        draw("rejected", 1, 0);
    }
    fire.reset = true;
    pipeline.setVolumes(list, 0);
    draw("reset", 1, 1);
    pipeline.setVolumes({}, 0);
    draw("clear", 0, 0);
}

struct TempCapture {
    fs::path path;
    ~TempCapture() {
        std::error_code ec;
        fs::remove(path, ec);
    }
};

std::vector<std::uint8_t> captureBytes(const gpu::Pipeline& pipeline, const fs::path& path) {
    pipeline.capture(path);
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("Cannot open temporary volume capture " + path.string());
    std::vector<std::uint8_t> bytes(std::istreambuf_iterator<char>(in), {});
    if (bytes.empty())
        throw std::runtime_error("Temporary volume capture is empty");
    return bytes;
}

// The pane fills the view and writes depth. The far flame can only reach
// the camera through transmission. The near one must survive the reload.
void transmission(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "wall", .base = {0, 0, 0, 1}, .unlit = true},
                       {.name = "pane", .roughness = .05f}};
    scene.materials[1].lobes.transmission = 1;
    auto& pane = scene.nodes[1].local;
    pane = glm::mat4(1);
    pane[0][0] = 2;
    pane[1][1] = 1.5f;
    pane[3].z = 1.2f;
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .lobes = true,
                            .volumes = 2,
                            .volumeCells = 16384});
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    const auto source = [](float x, float z) {
        return gpu::VolumeSource{.a = {x, -.12f, z},
                                 .b = {x, .06f, z},
                                 .radius = .14f,
                                 .strength = 2,
                                 .fuel = .15f,
                                 .heat = 1.3f,
                                 .breakup = 0};
    };
    const auto fire = [](unsigned id, const gpu::VolumeSource& burner) {
        return gpu::Volume{.id = id,
                           .lower = burner.a - glm::vec3(.3f),
                           .upper = burner.a + glm::vec3(.3f, .9f, .3f),
                           .sources = std::span(&burner, 1),
                           .turbulence = 0,
                           .roll = 0,
                           .flame = {.haze = 0},
                           .steady = true,
                           .reset = true};
    };
    const auto front = source(.28f, 1.85f), back = source(-.5f, .55f);
    const std::array fires{fire(1, front), fire(2, back)};
    const auto nearOnly = std::span(fires).first(1), farOnly = std::span(fires).last(1);
    const auto prefix = "volume-glass-" + std::to_string(samples) + "-";
    const auto draw = [&](const char* name, std::span<const gpu::Volume> list, bool opaque = false) {
        pipeline.setVolumes(list, 0);
        const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false, .disableLobes = opaque};
        gpu::test::drawVolumes(pipeline, [&] { pipeline.draw(view, light, effects); });
        if (!pipeline.hasLobes() || pipeline.plainLobes() || pipeline.volumeState().drawn != list.size())
            throw std::runtime_error("Missing glass or smoke in transmission test");
        return captureBytes(pipeline, output / (prefix + name + ".png"));
    };
    const auto solid = draw("solid", {}, true);
    if (draw("blocked", farOnly, true) != solid)
        throw std::runtime_error("The far flame leaked through an opaque pane");
    const auto empty = draw("empty", {}), behind = draw("behind", farOnly);
    const auto inFront = draw("front", nearOnly), both = draw("both", fires);
    if (behind == empty || both == inFront)
        throw std::runtime_error("Transmission missed the flame behind the pane");
    if (inFront == empty || both == behind)
        throw std::runtime_error("Smoke in front of the pane disappeared");
    // The box centre sorts in front, but its fuel lies behind the pane.
    // A cached depth layer from the first group would expose it.
    const auto hidden = source(.5f, .65f);
    auto straddling = fires;
    straddling.front() = fire(1, hidden);
    straddling.front().upper.z = 2.45f;
    if (draw("clipped", straddling) != behind)
        throw std::runtime_error("Smoke reused depth from before the glass");
    if (draw("clear", {}) != empty)
        throw std::runtime_error("Smoke survived clearing the volume list");
    std::printf("Transmission %ux on %s preserved flames on both sides of glass\n", samples,
                pipeline.adapter().c_str());
}

// The near pane covers only the right burner. The far pane covers only the
// left one. Toggling either pane must not change the order on the other side.
void mixedTransmission(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "wall", .base = {0, 0, .15f, 1}, .unlit = true},
                       {.name = "blend", .base = {0, 1, 0, .65f}, .blend = true, .unlit = true},
                       {.name = "right", .base = {1, .2f, .1f, 1}, .roughness = .05f},
                       {.name = "left", .base = {.1f, .2f, .1f, 1}, .roughness = .05f}};
    scene.materials[2].lobes.transmission = scene.materials[3].lobes.transmission = 1;
    // At alpha one the blended pane must show exactly the same transmitted
    // picture as its depth-writing twin. Direct alpha cannot reveal the fire.
    scene.materials.push_back(scene.materials[2]);
    scene.materials[4].name = "blended glass";
    scene.materials[4].blend = true;
    scene.nodes[1].local = scene.nodes[0].local;
    scene.nodes[1].local[3].z = .25f;
    const auto pane = [&](unsigned id, float x, float z, float halfWidth, float halfHeight) {
        glm::mat4 pose(1);
        pose[0][0] = halfWidth;
        pose[1][1] = halfHeight;
        pose[3] = {x, 0, z, 1};
        scene.nodes.push_back({scene.materials[id].name, -1, pose});
        scene.nodes.back().visible = false;
        scene.draws.push_back({id, id, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    };
    pane(2, .48f, 1.75f, .38f, .44f);
    pane(3, -.95f, .35f, .81f, .92f);
    pane(4, .48f, 1.75f, .38f, .44f);
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .lobes = true,
                            .volumes = 2,
                            .volumeCells = 16384});
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto source = [](float x) {
        return gpu::VolumeSource{.a = {x, -.12f, 1},
                                 .b = {x, .06f, 1},
                                 .radius = .14f,
                                 .strength = 2,
                                 .fuel = .15f,
                                 .heat = 1.3f,
                                 .breakup = 0};
    };
    const std::array burners{source(-.5f), source(.5f)};
    const gpu::Volume wide{.id = 1,
                           .lower = {-.8f, -.42f, .7f},
                           .upper = {.8f, .78f, 1.3f},
                           .sources = burners,
                           .turbulence = 0,
                           .roll = 0,
                           .flame = {.haze = 0},
                           .steady = true,
                           .reset = true};
    auto left = wide;
    left.upper.x = -.2f;
    left.sources = std::span(burners).first(1);
    const auto prefix = "volume-order-" + std::to_string(samples) + "-";
    const auto draw = [&](const char* name, const gpu::Volume* fire, unsigned layers = 1) {
        scene.updateWorld();
        pipeline.setVolumes(fire ? std::span(fire, layers) : std::span<const gpu::Volume>{}, 0);
        gpu::FrameStats::Totals stats{};
        gpu::test::drawVolumes(pipeline, [&] { pipeline.draw(view, light, effects, raysynapse::render::ScenePolicy{}, nullptr, &stats); });
        const auto state = pipeline.volumeState();
        const auto count = fire ? layers : 0u;
        const auto blends = unsigned(scene.nodes[1].visible) + unsigned(scene.nodes[4].visible);
        if (!pipeline.hasLobes() || pipeline.plainLobes() || stats.views != 1 ||
            stats.transparent.calls != blends || state.technique != Technique::full || state.drawn != count ||
            state.steps != count || state.slowed)
            throw std::runtime_error(prefix + name + " missing a surface or a full-rate volume");
        pipeline.capture(output / (prefix + name + ".png"));
    };
    draw("blend-empty", nullptr);
    draw("blend", &wide);
    scene.nodes[2].visible = true;
    draw("blend-glass", &wide);
    scene.nodes[1].visible = false;
    draw("right-empty", nullptr);
    draw("right", &wide);
    scene.nodes[2].visible = false;
    scene.nodes[4].visible = true;
    draw("blended", &wide);
    draw("blended-empty", nullptr);
    scene.nodes[4].visible = false;
    scene.nodes[3].visible = true;
    draw("left", &left);
    scene.nodes[2].visible = true;
    draw("panes", &left);
    scene.nodes[2].visible = false;
    draw("left-again", &left);

    // The right burner needs the near pane's snapshot. A green blend on
    // the left sits in front of the far pane and must keep drawing after it.
    auto right = wide;
    right.lower.x = .2f;
    right.sources = std::span(burners).last(1);
    auto& overlay = scene.nodes[1];
    overlay.local = glm::mat4(1);
    overlay.local[0][0] = .4f;
    overlay.local[1][1] = .5f;
    overlay.local[3] = {-.8f, 0, .6f, 1};
    overlay.visible = true;
    scene.nodes[2].visible = true;
    draw("left-overlay", nullptr);
    draw("left-overlay-fire", &right);

    // Put the blended reader where the far pane was. Its draw must stay
    // late without preventing the unrelated right burner from entering the copy.
    overlay.visible = false;
    scene.nodes[3].visible = false;
    draw("right-only", &right);
    scene.nodes[4].local = scene.nodes[3].local;
    scene.nodes[4].visible = true;
    draw("left-reader", &right);

    // Left fire, green blend, right fire, right window in depth order.
    // Switching the right window on must keep the blend in front of its fire.
    scene.nodes[4].visible = false;
    scene.nodes[2].visible = false;
    overlay.visible = true;
    auto back = burners.front();
    back.a.z = back.b.z = .3f;
    left.lower.z = 0;
    left.upper.z = .6f;
    left.sources = std::span(&back, 1);
    right.id = 2;
    const std::array pair{left, right};
    draw("two-open", pair.data(), 2);
    scene.nodes[2].visible = true;
    draw("two-window", pair.data(), 2);
    scene.nodes[2].visible = false;
    draw("two-recovered", pair.data(), 2);
    std::printf("Mixed transmission %ux on %s\n", samples, pipeline.adapter().c_str());
}

// A green pane stands between two flames. Drawn in two halves of the samples,
// it must keep its place: over the far flame and under the near one.
void halves(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "wall", .base = {0, 0, .15f, 1}, .unlit = true},
                       {.name = "pane", .base = {0, 1, 0, .65f}, .blend = true, .unlit = true}};
    auto& pane = scene.nodes[1].local;
    pane[3] = {0, 0, .6f, 1};
    scene.updateWorld();
    const auto source = [](float x, float z) {
        return gpu::VolumeSource{.a = {x, -.12f, z}, .b = {x, .06f, z}, .radius = .14f, .strength = 2,
                                 .fuel = .15f, .heat = 1.3f, .breakup = 0};
    };
    const std::array burners{source(-.12f, .25f), source(.12f, 1.f)};
    std::array<gpu::Volume, 2> fires;
    for (unsigned i = 0; i < 2; ++i)
        fires[i] = {.id = i + 1,
                    .lower = burners[i].a - glm::vec3(.25f),
                    .upper = burners[i].a + glm::vec3(.25f, .9f, .25f),
                    .sources = std::span(&burners[i], 1),
                    .turbulence = 0,
                    .roll = 0,
                    .flame = {.haze = 0},
                    .steady = true,
                    .reset = true};
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    for (const bool separate : {false, true}) {
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = 128,
                                .sceneSamples = 4,
                                .photometric = true,
                                .separateCoverage = separate,
                                .volumes = 2,
                                .volumeCells = 16384});
        pipeline.setVolumes(fires, 0);
        gpu::FrameStats::Totals stats{};
        gpu::test::drawVolumes(pipeline, [&] { pipeline.draw(gpu::test::camera(config), light, effects, raysynapse::render::ScenePolicy{}, nullptr, &stats); });
        if (pipeline.volumeState().drawn != 2 || stats.transparent.calls != (separate ? 2u : 1u))
            throw std::runtime_error("Half of the pane's samples or a flame is missing");
        pipeline.capture(output / (std::string("volume-pane-") + (separate ? "halves" : "whole") + ".png"));
    }
}

// Consecutive offscreen + main frames with an active main volume following a
// lamp and an alternate offscreen camera with zero lamps and no visible
// volumes, returning to main each frame. Must match serialized draws.
void overlapOffscreen(const gpu::Config& config, const fs::path& output) {
    const TempCapture temp{output / ".overlap-volume-tmp.png"};
    const auto run = [&](bool serialize) {
        auto scene = gpu::test::receiverAndBlocker();
        scene.materials = {{.name = "wall", .base = {.35f, .35f, .35f, 1}},
                           {.name = "screen", .base = {0, 1, 1, 1}, .unlit = true}};
        auto& screen = scene.nodes[1].local;
        screen = glm::mat4(1);
        screen[0][0] = .06f;
        screen[1][1] = .3f;
        screen[3] = {.09f, 0, 1.5f, 1};
        scene.updateWorld();
        constexpr unsigned cells = 16384;
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = 128,
                                .sceneSamples = 1,
                                .photometric = true,
                                .volumes = 1,
                                .volumeCells = cells,
                                .volumeTechnique = Technique::full});
        const gpu::RenderTarget feed{96, 64};
        pipeline.setTargets({&feed, 1});
        auto mainView = gpu::test::camera(config);
        auto altView = mainView;
        altView.width = feed.width;
        altView.height = feed.height;
        altView.camera.eye = {0, 0, -2.5f};
        altView.camera.forward = {0, 0, -1};
        const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
        const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
        const raysynapse::render::lights::Light lamp{
            .position = {0, .1f, 1.1f}, .range = 4.f, .intensity = {2.f, 1.f, .4f}};
        const unsigned lampId = 0;
        const gpu::VolumeSource source{.a = {-.18f, -.21f, .6f},
                                       .b = {.18f, -.21f, .6f},
                                       .radius = .2f,
                                       .strength = 2,
                                       .fuel = .15f,
                                       .heat = 1.3f,
                                       .breakup = 0};
        const gpu::Volume fire{.id = 9,
                               .lower = {-.4f, -.48f, .2f},
                               .upper = {.4f, 1.12f, 1},
                               .sources = std::span(&source, 1),
                               .turbulence = 0,
                               .roll = 0,
                               .lamps = std::span(&lampId, 1),
                               .flame = {.haze = 0},
                               .steady = true};
        const auto list = std::span(&fire, 1);
        const auto grid = gpu::detail::volumeCells(fire, cells);

        // Warmup initializes the volume and lamp so capture is valid.
        pipeline.setLights(std::span(&lamp, 1));
        pipeline.setVolumes(list, 0);
        gpu::FrameStats::Totals mainStats{};
        gpu::test::drawVolumes(pipeline, [&] { pipeline.draw(mainView, light, effects, raysynapse::render::ScenePolicy{}, nullptr, &mainStats); });
        const auto initial = pipeline.volumeState();
        if (mainStats.views != 1 || mainStats.opaque.calls != 2 || initial.technique != Technique::full ||
            initial.volumes != 1 || initial.drawn != 1 || initial.steps != 1 || initial.slowed ||
            initial.cells != grid.count || !initial.bytes)
            throw std::runtime_error("Unexpected initial state in volume overlap test");
        const auto startPng = captureBytes(pipeline, temp.path);

        for (unsigned tick = 1; tick <= 4; ++tick) {
            pipeline.setLights({});
            altView.camera.eye.x = .05f * float(tick);
            altView.time = float(tick) / 60.f;
            gpu::FrameStats::Totals altStats{};
            pipeline.renderTo(0, altView, light, effects, raysynapse::render::ScenePolicy{}, &altStats);
            const auto altState = pipeline.volumeState();
            if (altStats.views != 1 || altState.technique != Technique::full || altState.volumes != 1 ||
                altState.drawn != 0 || altState.cells != grid.count || !altState.bytes)
                throw std::runtime_error("Unexpected offscreen state in volume overlap test");
            if (serialize)
                pipeline.capture(temp.path);

            pipeline.setLights(std::span(&lamp, 1));
            screen[3].x = .09f + .02f * float(tick);
            scene.updateWorld();
            mainView.camera.eye.x = .01f * float(tick);
            mainView.time = float(tick) / 60.f;
            pipeline.setVolumes(list, 1. / 60);
            pipeline.draw(mainView, light, effects, raysynapse::render::ScenePolicy{}, nullptr, &mainStats);
            const auto mainState = pipeline.volumeState();
            if (mainStats.views != 1 || mainStats.opaque.calls != 2 ||
                mainState.technique != Technique::full || mainState.volumes != 1 || mainState.drawn != 1 ||
                mainState.steps != 1 || mainState.slowed || mainState.cells != grid.count || !mainState.bytes)
                throw std::runtime_error("Unexpected main state in volume overlap test");
            if (serialize)
                pipeline.capture(temp.path);
        }
        return std::pair{startPng, captureBytes(pipeline, temp.path)};
    };

    const auto [overlappedStart, overlappedFinal] = run(false);
    const auto [serializedStart, serializedFinal] = run(true);
    if (overlappedStart != serializedStart)
        throw std::runtime_error("Volume overlap warmup diverged from serialized baseline");
    if (overlappedFinal == overlappedStart)
        throw std::runtime_error("Volume overlap output stayed on the initial frame");
    if (overlappedFinal != serializedFinal)
        throw std::runtime_error("Overlapped volume+offscreen output diverged from serialized path");
    std::puts("Overlapped volume and offscreen zero-lamp view matched serialized output");
}

// A fire in front of bars, drawn into an offscreen picture that fills the
// window. Heat bends the bars above it and sparks fly out of it. Each of the
// two is drawn alone and with the other.
void heatAndSparks(gpu::Config config, const fs::path& output, unsigned samples) {
    config.width = 192;
    config.height = 128;
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "wall", .base = {0, 0, .1f, 1}, .unlit = true},
                       {.name = "bar", .base = {.1f, .5f, .5f, 1}, .unlit = true}};
    scene.nodes.resize(1);
    scene.draws.resize(1);
    for (int i = -8; i <= 8; ++i) {
        glm::mat4 bar(1);
        bar[0][0] = .04f;
        bar[1][1] = 1.1f;
        bar[3] = {.16f * float(i), 0, .05f, 1};
        scene.nodes.push_back({"bar", -1, bar});
        scene.draws.push_back({unsigned(scene.nodes.size() - 1), 1, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    }
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .volumes = 1,
                            .volumeCells = 16384});
    const gpu::RenderTarget target{config.width, config.height};
    pipeline.setTargets({&target, 1});
    gpu::Hud hud;
    hud.target(0, {0, 0, config.width, config.height});
    pipeline.setHud(hud);
    const auto view = gpu::test::camera(config);
    auto window = view; // Behind the picture. Its own place shows that the two views keep apart.
    window.camera.eye.x = .4f;
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const gpu::VolumeSource source{.a = {-.18f, -.21f, .6f},
                                   .b = {.18f, -.21f, .6f},
                                   .radius = .2f,
                                   .strength = 2,
                                   .fuel = .15f,
                                   .heat = 1,
                                   .breakup = 0};
    const auto prefix = "volume-target-" + std::to_string(samples) + "-";
    const auto draw = [&](const char* name, bool burns, float haze, unsigned sparks) {
        gpu::Volume fire{.id = 5,
                         .lower = {-.4f, -.48f, .2f},
                         .upper = {.4f, 1.12f, 1},
                         .sources = std::span(&source, 1),
                         .turbulence = 0,
                         .roll = 0,
                         .flame = {.haze = haze},
                         .sparks = {.count = sparks, .size = .012f, .ash = 0},
                         .steady = true,
                         .reset = true};
        const auto list = std::span<const gpu::Volume>(&fire, burns);
        for (unsigned i = 0; i < (burns ? 10u : 1u); ++i) {
            pipeline.setVolumes(list, i ? 1. / 60 : 0);
            gpu::test::drawVolumes(pipeline, [&] { pipeline.renderTo(0, view, light, effects); });
            const auto state = pipeline.volumeState();
            if (state.technique != Technique::full || state.drawn != list.size() ||
                state.steps != list.size())
                throw std::runtime_error(prefix + name + " unexpected volume state");
            pipeline.draw(window, light, effects);
            fire.reset = false;
        }
        pipeline.capture(output / (prefix + name + ".png"));
    };
    draw("off", false, 0, 0);
    draw("fire", true, 0, 0);
    draw("sparks", true, 0, 256);
    draw("haze", true, 20, 0);
    draw("both", true, 20, 256);
    draw("clear", false, 0, 0);
    std::printf("Heat and sparks in a target at %ux on %s\n", samples, pipeline.adapter().c_str());
}

// The same fire and bars in the view of the window. Then a pane of glass stands between the camera and the fire, and the
// bent bars are what it has to look through. "cool" is the same fire without heat.
void heatBehindGlass(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "wall", .base = {0, 0, .1f, 1}, .unlit = true},
                       {.name = "bar", .base = {.1f, .5f, .5f, 1}, .unlit = true},
                       {.name = "pane", .roughness = .05f}};
    scene.materials[2].lobes.transmission = 1;
    scene.nodes.resize(1);
    scene.draws.resize(1);
    const auto place = [&](const char* name, unsigned material, glm::vec2 half, glm::vec3 at) {
        glm::mat4 pose(1);
        pose[0][0] = half.x;
        pose[1][1] = half.y;
        pose[3] = glm::vec4(at, 1);
        scene.nodes.push_back({name, -1, pose});
        scene.draws.push_back({unsigned(scene.nodes.size() - 1), material, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    };
    for (int i = -8; i <= 8; ++i)
        place("bar", 1, {.04f, 1.1f}, {.16f * float(i), 0, .05f});
    place("pane", 2, {1.6f, 1.1f}, {0, 0, 1.4f}); // In front of the box of the fire and apart from it.
    const auto pane = scene.nodes.size() - 1;
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .lobes = true,
                            .volumes = 1,
                            .volumeCells = 16384});
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const gpu::VolumeSource source{.a = {-.18f, -.21f, .6f},
                                   .b = {.18f, -.21f, .6f},
                                   .radius = .2f,
                                   .strength = 2,
                                   .fuel = .15f,
                                   .heat = 1,
                                   .breakup = 0};
    const auto prefix = "volume-heat-" + std::to_string(samples) + "-";
    const auto draw = [&](const char* name, bool glass, bool burns, float haze) {
        scene.nodes[pane].visible = glass;
        scene.updateWorld();
        gpu::Volume fire{.id = 5,
                         .lower = {-.4f, -.48f, .2f},
                         .upper = {.4f, 1.12f, 1},
                         .sources = std::span(&source, 1),
                         .turbulence = 0,
                         .roll = 0,
                         .flame = {.haze = haze},
                         .steady = true,
                         .reset = true};
        const auto list = std::span<const gpu::Volume>(&fire, burns);
        for (unsigned i = 0; i < (burns ? 10u : 1u); ++i) {
            pipeline.setVolumes(list, i ? 1. / 60 : 0);
            gpu::test::drawVolumes(pipeline, [&] { pipeline.draw(view, light, effects); });
            const auto state = pipeline.volumeState();
            if (state.technique != Technique::full || state.drawn != list.size() || state.steps != list.size() ||
                !pipeline.hasLobes() || pipeline.plainLobes())
                throw std::runtime_error(prefix + name + " missing the glass or a full-rate volume");
            fire.reset = false;
        }
        pipeline.capture(output / (prefix + name + ".png"));
    };
    draw("off", false, false, 0);
    draw("cool", false, true, 0);
    draw("haze", false, true, 20);
    draw("glass-off", true, false, 0);
    draw("glass-cool", true, true, 0);
    draw("glass-haze", true, true, 20);
    draw("clear", false, false, 0);
    std::printf("Heat in the window and behind glass at %ux on %s\n", samples, pipeline.adapter().c_str());
}

// Sparks fly out of the low box of a fire, to where smoke was a frame before it. Nothing of that smoke may be in front of
// them, so "after" has to look like "fresh", which never had it. "quiet" is the fire without sparks. The smoke lets some light
// through: a layer that nobody cleared holds nothing at first, which dims a spark as much as smoke that lets none through.
void sparksOutside(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "wall", .base = {0, 0, .3f, 1}, .unlit = true}};
    scene.nodes.resize(1);
    scene.draws.resize(1);
    scene.updateWorld();
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const gpu::VolumeSource cloud{.a = {-.5f, .2f, .8f}, .b = {.5f, .2f, .8f}, .radius = .45f, .strength = 4, .fuel = 0, .heat = .1f, .soot = 1, .breakup = 0};
    const gpu::VolumeSource burner{.a = {-.18f, -.3f, .6f}, .b = {.18f, -.3f, .6f}, .radius = .12f, .strength = 2, .fuel = .15f, .heat = 1, .breakup = 0};
    const gpu::Volume smoke{.id = 1,
                            .lower = {-1, -.4f, .1f},
                            .upper = {1, 1, 1.5f},
                            .sources = std::span(&cloud, 1),
                            .turbulence = 0,
                            .roll = 0,
                            .smoke = {.albedo = glm::vec3(.2f), .density = .3f},
                            .steady = true};
    gpu::Volume fire{.id = 2,
                     .lower = {-.4f, -.48f, .2f},
                     .upper = {.4f, -.12f, 1},
                     .sources = std::span(&burner, 1),
                     .turbulence = 0,
                     .roll = 0,
                     .flame = {.haze = 0},
                     .sparks = {.size = .012f, .life = .6f, .ash = 0, .brightness = .1f}, // Brighter ones turn the rounding of an edge into colour.
                     .steady = true};
    const auto prefix = "volume-sparks-" + std::to_string(samples) + "-";
    const auto make = [&] {
        return std::make_unique<gpu::Pipeline>(scene, config,
                                               gpu::Quality{.shadowResolution = 128,
                                                            .sceneSamples = samples,
                                                            .photometric = true,
                                                            .volumes = 1,
                                                            .volumeCells = 16384});
    };
    const auto draw = [&](gpu::Pipeline& pipeline, const char* name, gpu::Volume gas) {
        gas.reset = true;
        for (unsigned i = 0; i < 14; ++i) {
            pipeline.setVolumes(std::span(&gas, 1), i ? 1. / 60 : 0);
            gpu::test::drawVolumes(pipeline, [&] { pipeline.draw(view, light, effects); });
            const auto state = pipeline.volumeState();
            if (state.technique != Technique::full || state.drawn != 1 || state.steps != 1)
                throw std::runtime_error(prefix + name + " unexpected volume state");
            gas.reset = false;
        }
        pipeline.capture(output / (prefix + name + ".png"));
    };
    auto pipeline = make();
    std::printf("Sparks outside of their box at %ux on %s\n", samples, pipeline->adapter().c_str());
    draw(*pipeline, "smoke", smoke);
    fire.sparks.count = 1024;
    draw(*pipeline, "after", fire);
    pipeline.reset();
    pipeline = make();
    fire.sparks.count = 0;
    draw(*pipeline, "quiet", fire);
    fire.sparks.count = 1024;
    draw(*pipeline, "fresh", fire);
}

// A camera that stands still averages its frames while nothing moves. A fire that burns must not enter that, or it stays for
// seconds after it went out. Without smoke, and with gas that rests, the view still averages.
void still(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "wall", .base = {0, 0, 0, 1}, .unlit = true},
                       {.name = "screen", .base = {0, 1, 1, 1}, .unlit = true}};
    scene.nodes[1].local = glm::translate(glm::mat4(1), glm::vec3(.09f, 0, 1.5f)) * glm::scale(glm::mat4(1), glm::vec3(.06f, .3f, 1));
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .volumes = 1,
                            .volumeCells = 16384,
                            .temporalScale = gpu::TemporalScale::native,
                            .temporalHistory = gpu::TemporalHistory::surface});
    auto view = gpu::test::camera(config);
    view.sampling = raysynapse::render::Sampling::temporal;
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const gpu::VolumeSource source{.a = {-.18f, -.21f, .6f}, .b = {.18f, -.21f, .6f}, .radius = .2f, .strength = 2, .fuel = .15f, .heat = 1.3f, .breakup = 0};
    const gpu::Volume fire{.id = 7,
                           .lower = {-.4f, -.48f, .2f},
                           .upper = {.4f, 1.12f, 1},
                           .sources = std::span(&source, 1),
                           .turbulence = 0,
                           .roll = 0,
                           .flame = {.haze = 0},
                           .steady = true};
    const auto list = std::span(&fire, 1);
    const auto draw = [&](const char* name, std::span<const gpu::Volume> volumes, double seconds, unsigned frames, bool averages) {
        for (unsigned i = 0; i < frames; ++i) {
            pipeline.setVolumes(volumes, seconds);
            gpu::test::drawVolumes(pipeline, [&] { pipeline.draw(view, light, effects); });
            view.cut = false;
        }
        const bool averaged = pipeline.temporalState().coverage != gpu::TemporalCoverage::none;
        std::printf("volume-still-%s averages %d, %u volumes, %u steps, %u frames\n", name, averaged, pipeline.volumeState().volumes,
                    pipeline.volumeState().steps, pipeline.temporalState().historyFrames);
        if (averaged != averages)
            throw std::runtime_error(std::string("volume-still-") + name + (averaged ? " averages a fire that burns" : " no longer averages a still view"));
        pipeline.capture(output / (std::string("volume-still-") + name + ".png"));
    };
    // A browser takes some frames to say whether it has memory for the gas. They come before the cut, so that every device draws
    // as many after it and averages the same samples.
    pipeline.setVolumes(list, 0);
    gpu::test::drawVolumes(pipeline, [&] { pipeline.draw(view, light, effects); });
    view.cut = true;
    draw("empty", {}, 1. / 60, 4, true);
    draw("fire", list, 1. / 60, 16, false);
    draw("gone", {}, 1. / 60, 12, true);
    draw("again", list, 1. / 60, 2, false);
    draw("held", list, 0, 4, true);
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    check(config, argv[2], 1, Technique::full);
    check(config, argv[2], 4, Technique::full);
    check(config, argv[2], 1, Technique::reduced);
    transmission(config, argv[2], 1);
    transmission(config, argv[2], 4);
    mixedTransmission(config, argv[2], 1);
    mixedTransmission(config, argv[2], 4);
    halves(config, argv[2]);
    overlapOffscreen(config, argv[2]);
    heatAndSparks(config, argv[2], 1);
    heatAndSparks(config, argv[2], 4);
    heatBehindGlass(config, argv[2], 1);
    heatBehindGlass(config, argv[2], 4);
    sparksOutside(config, argv[2], 1);
    sparksOutside(config, argv[2], 4);
    still(config, argv[2]);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Volume test failed. %s\n", error.what());
    return 1;
}
