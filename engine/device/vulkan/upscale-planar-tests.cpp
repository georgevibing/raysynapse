// SPDX-License-Identifier: MIT
// A planar mirror sees the current marker, including its first moved frame.
// A small volume above the marker also uses the upscaler's shared snapshot.
#include "../tests/vulkan/reflection-scene.hpp"
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <utility>

namespace {
namespace gpu = engine::gpu;
namespace render = engine::render;
namespace fs = std::filesystem;
using Technique = gpu::ReflectionTechnique;
using Level = gpu::ReflectionQuality;

void check(const gpu::Config& config, const fs::path& output, bool reverse) {
    auto scene = gpu::test::markerOverFloor();
    const gpu::ReflectionPlane floor{.center = {0, -.55f, .25f}, .halfExtent = {2.5f, 1.75f}};
    constexpr gpu::Upscale request{gpu::UpscaleMode::quality, gpu::UpscaleTechnique::fsr};
    // Leave temporalScale off. The upscaler alone must reserve mirror history.
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .reversedDepth = reverse,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .volumes = 1,
                            .volumeCells = 16384,
                            .screenReflections = true,
                            .upscale = request,
                            .reflectionPlanes = {&floor, 1}});
    const std::string prefix = reverse ? "upscale-planar-reverse-" : "upscale-planar-forward-";
    std::printf("%s on %s\n", prefix.c_str(), pipeline.adapter().c_str());
    auto view = gpu::test::camera(config);
    view.sampling = render::Sampling::temporal;
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    unsigned frame = 0;
    const auto draw = [&](const char* name, bool right, Technique expected, bool cut, bool moving = false,
                          bool smoke = false) {
        scene.nodes[1].local[3].x = right ? .52f : -.52f;
        scene.updateWorld();
        view.time = float(++frame) / 60;
        view.cut = cut;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        for (;;) {
            gpu::FrameStats::Totals stats{};
            pipeline.draw(view, light, effects, render::ScenePolicy{}, nullptr, &stats);
            const auto& up = pipeline.upscaleState();
            if (!up.preparing && stats.views) {
                if (up.heldLastPicture || up.active != gpu::UpscaleActive::fsr31 || up.requested != request ||
                    up.reason != gpu::UpscaleReason::none || up.width != 2 * view.width / 3 ||
                    up.height != 2 * view.height / 3 || up.outputWidth != view.width ||
                    up.outputHeight != view.height || !up.historyFrames || (cut && !up.reset) ||
                    (!cut && !smoke && up.reset) || !up.gpuBytes)
                    throw std::runtime_error(prefix + name + " did not render with FSR 3.1");
                break;
            }
            if (!up.preparing || std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error(prefix + name + " failed to prepare FSR 3.1. " + up.detail);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto mirror = pipeline.reflectionState();
        const auto volume = pipeline.volumeState();
        std::printf("%s%s, %s, moving %u, %u volumes drawn\n", prefix.c_str(), name,
                    gpu::reflectionName(mirror.technique), unsigned(mirror.movingMirror), volume.drawn);
        if (mirror.technique != expected ||
            mirror.plane != (expected == Technique::planar ? 0u : UINT32_MAX) ||
            mirror.draws != (expected == Technique::off ? 0u : 1u) || mirror.movingMirror != moving ||
            mirror.glassFallback || mirror.probe || volume.drawn != unsigned(smoke))
            throw std::runtime_error(prefix + name + " unexpected mirror or volume state");
        pipeline.capture(output / (prefix + name + ".png"));
    };
    pipeline.setVolumes({}, 0);
    draw("off", false, Technique::off, true);
    effects.reflections = 1;
    effects.screenReflections.quality = Level::low;
    draw("screen", false, Technique::screen, true);

    const gpu::VolumeSource source{.a = {-.18f, .51f, .6f},
                                   .b = {.18f, .51f, .6f},
                                   .radius = .2f,
                                   .strength = 2,
                                   .fuel = .15f,
                                   .heat = 1.3f,
                                   .breakup = 0};
    const gpu::Volume fire{.id = 7,
                           .lower = {-.4f, .24f, .2f},
                           .upper = {.4f, 1.84f, 1},
                           .sources = std::span(&source, 1),
                           .turbulence = 0,
                           .roll = 0,
                           .flame = {.haze = 0},
                           .steady = true};
    // The first picture with this fire goes on with the history before it. So its memory is there before the next cut.
    pipeline.setVolumes(std::span(&fire, 1), 0);
    gpu::test::drawVolumes(pipeline, [&] { pipeline.draw(view, light, effects); });
    pipeline.setVolumes({}, 0);
    effects.screenReflections.quality = Level::high;
    draw("first", false, Technique::planar, true);
    draw("hold", false, Technique::planar, false);
    draw("move", true, Technique::planar, false, true);
    draw("settled", true, Technique::planar, false);

    pipeline.setVolumes(std::span(&fire, 1), 0);
    draw("fire", true, Technique::planar, false, false, true);
    pipeline.setVolumes(std::span(&fire, 1), 1. / 60);
    draw("burn", true, Technique::planar, false, false, true);
    pipeline.setVolumes({}, 0);
    effects.screenReflections.quality = Level::medium;
    draw("compact", true, Technique::planar, true);
    effects.screenReflections.quality = Level::high;
    draw("cut", false, Technique::planar, true);
    pipeline.resize(307, 209);
    view.width = 307;
    view.height = 209;
    view.camera.aspect = float(view.width) / float(view.height);
    draw("resized", true, Technique::planar, true);
    draw("warm", true, Technique::planar, false);
}

// A sheet over the scene begins to blend during play. Direct3D 12 and browsers compile a program for it first and drop the
// frames of the meantime, some of which had already copied the scene for the glass. The next picture starts its history
// again, so its floor has no reflections. It must not show what the copy left in the image of the last picture. The last
// picture begins with a cut, so that its edges are sampled alike with and without dropped frames.
void late(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::markerOverFloor();
    scene.materials.push_back({.name = "glass", .roughness = .05f});
    scene.materials.back().lobes.transmission = 1;
    scene.materials.push_back({.name = "sheet", .base = {0, 0, 1, .5f}, .unlit = true});
    for (const unsigned i : {2u, 3u}) { // Both stand so high that the floor does not show them.
        glm::mat4 place(1);
        place[0][0] = place[1][1] = .2f;
        place[3] = {i == 2 ? .9f : .2f, .9f, 0, 1};
        scene.nodes.push_back({scene.materials[i].name, -1, place});
        scene.draws.push_back({i, i, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    }
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .lobes = true,
                            .screenReflections = true,
                            .upscale = gpu::Upscale{gpu::UpscaleMode::quality, gpu::UpscaleTechnique::fsr},
                            .reflectionTechnique = Technique::screen});
    auto view = gpu::test::camera(config);
    view.sampling = render::Sampling::temporal;
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    const gpu::Effects effects{.indirect = 0, .reflections = 1, .shadows = false};
    unsigned frame = 0;
    const auto draw = [&](const char* name, unsigned frames, bool cut) {
        unsigned waited = 0;
        bool dropped = false;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        for (unsigned shown = 0; shown < frames;) {
            view.time = float(frame + 1) / 60;
            view.cut = cut && !shown;
            gpu::FrameStats::Totals stats{};
            pipeline.draw(view, light, effects, render::ScenePolicy{}, nullptr, &stats);
            const auto& up = pipeline.upscaleState();
            if (!up.preparing && stats.views) {
                if (up.active != gpu::UpscaleActive::fsr31 || pipeline.reflectionState().technique != Technique::screen)
                    throw std::runtime_error(std::string("The late sheet drew another way in ") + name);
                if (std::exchange(dropped, false) && !up.reset)
                    throw std::runtime_error(std::string("The late sheet kept its history after dropped frames in ") + name);
                ++shown, ++frame;
                continue;
            }
            if (!up.preparing || std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error(std::string("The late sheet failed in ") + name + ". " + up.detail);
            ++waited;
            dropped = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::printf("Late sheet %s after %u frames that did not show\n", name, waited);
        pipeline.capture(output / (std::string("upscale-planar-late-") + name + ".png"));
    };
    draw("before", 8, true);
    scene.materials[3].blend = true;
    draw("first", 1, false);
    draw("after", 8, true);
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (bool reverse : {false, true})
        check(config, argv[2], reverse);
    late(config, argv[2]);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Upscale planar test failed. %s\n", e.what());
    return 1;
}
