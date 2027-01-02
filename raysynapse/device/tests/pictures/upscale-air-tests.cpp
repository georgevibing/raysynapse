// SPDX-License-Identifier: MIT
// Compare a generated atmosphere, high cloud drift, low cloud composition
// and precipitation that reads the FSR display-size depth buffer.
#include "test-sky.hpp"
#include "../../../render/atmosphere.hpp"
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;
constexpr gpu::Upscale request{gpu::UpscaleMode::quality, gpu::UpscaleTechnique::fsr};

// Even a prepared but disabled upscaler has history to reset on
// abandonment. Its retry must keep the rain shutter of the previous view.
void retryRain(const gpu::Config& config, const fs::path& output, render::Scene& scene,
               gpu::Quality quality, const std::string& prefix) {
    struct Refused {};
    struct Panel final : gpu::LastPass {
        bool refuse = false;
        void draw(const Frame&) override {
            if (refuse)
                throw Refused{};
        }
    } panel;
    quality.upscale = gpu::Upscale{};
    for (bool reject : {false, true}) {
        gpu::Pipeline pipeline(scene, config, quality);
        auto view = gpu::test::camera(config);
        view.shot = 7;
        view.jitter = false;
        const gpu::Lighting light{.clear = {.003f, .01f, .026f, 1}, .ambient = glm::vec3(.25f),
                                  .direction = {.45f, 1, .2f}, .radiance = glm::vec3(2)};
        gpu::Effects effects{.extent = 8, .indirect = 0, .reflections = 0, .shadows = false};
        effects.lastPass = &panel;
        effects.weather = {.precipitation = 28, .wind = {2, .3f}, .gustiness = 0, .seconds = 2};
        effects.weatherLook = {.brightness = 3, .veil = 3, .shutter = 1.f / 60, .detail = .5f, .splashes = false};
        auto draw = [&](unsigned tick, bool cut = false) {
            view.cut = tick == 0 || cut;
            effects.weather.seconds = 2 + tick / 60.;
            view.time = float(effects.weather.seconds);
            gpu::FrameStats::Totals submitted{};
            pipeline.draw(view, light, effects, render::ScenePolicy{}, nullptr, &submitted);
            if (submitted.views != 1 || !pipeline.weatherState().drops)
                throw std::runtime_error("Rain view did not reach the output");
        };
        for (unsigned tick = 0; tick < 3; ++tick)
            draw(tick);
        view.camera.eye.x = .135f;
        view.camera.forward = glm::normalize(glm::vec3(.04f, 0, -1));
        auto refuse = [&](unsigned tick, bool cut) {
            panel.refuse = true;
            try {
                draw(tick, cut);
                throw std::runtime_error("Expected a refused rain view");
            } catch (const Refused&) {
                panel.refuse = false;
            }
        };
        if (reject)
            refuse(3, false);
        draw(3);
        pipeline.capture(output / (prefix + (reject ? "rain-retry.png" : "rain-direct.png")));
        draw(3);
        if (!reject)
            pipeline.capture(output / (prefix + "rain-still.png"));

        // Hosts without a shot identifier can emit a cut for just one
        // tick. The next accepted view must not bridge two camera shots.
        view.shot = 0;
        view.camera.eye.x = -.35f;
        if (reject)
            refuse(4, true);
        draw(5, !reject);
        pipeline.capture(output / (prefix + (reject ? "cut-retry.png" : "cut-direct.png")));

        // A resize can reject the input before recording even begins.
        view.camera.eye.x = .27f;
        if (reject) {
            --view.width;
            try {
                draw(6, true);
                throw std::runtime_error("Mismatched rain view was accepted");
            } catch (const std::invalid_argument&) {
                ++view.width;
            }
        }
        draw(7, !reject);
        pipeline.capture(output / (prefix + (reject ? "resize-retry.png" : "resize-direct.png")));
    }
}

struct Shot {
    const fs::path& output;
    std::string prefix;
    gpu::Pipeline& pipeline;
    render::ViewInput view;
    gpu::Lighting light{
        .clear = {0, 0, 0, 1}, .ambient = glm::vec3(.02f), .direction = {1, 1, 1}, .radiance = glm::vec3(4)};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    unsigned frame = 0;

    void draw(const char* label, bool cut = true, bool small = false) {
        const auto name = prefix + label;
        view.time = float(++frame) / 60;
        view.cut = cut;
        view.sampling = render::Sampling::temporal;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
        unsigned pending = 0;
        for (;;) {
            gpu::FrameStats::Totals stats{};
            pipeline.draw(view, light, effects, render::ScenePolicy{}, nullptr, &stats);
            const auto& state = pipeline.upscaleState();
            const auto& sky = pipeline.openSkyState();
            if (stats.views && sky.cloudsComing) {
                ++pending;
                if (sky.tier != effects.openSky.tier || !sky.bytes || !sky.reason.empty())
                    throw std::runtime_error(name + " invalid sky while preparing clouds");
            }
            if (!state.preparing && stats.views && !sky.cloudsComing)
                break;
            if (std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error(name + " could not finish preparation. " + state.detail);
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        const auto& state = pipeline.upscaleState();
        const auto& sky = pipeline.openSkyState();
        if (pending)
            std::printf("%s drew %u views while preparing clouds\n", name.c_str(), pending);
        const auto size = [&](unsigned n) { return small ? (n * 67 + 99) / 100 : 2 * n / 3; };
        std::printf("%s on %s, %ux%u, active %u history %llu, %s\n", name.c_str(), pipeline.adapter().c_str(),
                    state.width, state.height, unsigned(state.active),
                    static_cast<unsigned long long>(state.historyFrames), state.detail.c_str());
        if (state.heldLastPicture || state.requested != request ||
            state.active != (small ? gpu::UpscaleActive::temporal : gpu::UpscaleActive::fsr31) ||
            state.reason != (small ? gpu::UpscaleReason::combinationUnsupported : gpu::UpscaleReason::none) ||
            state.width != size(view.width) || state.height != size(view.height) ||
            state.outputWidth != view.width || state.outputHeight != view.height || state.reset != cut ||
            (cut ? state.historyFrames != 1 : state.historyFrames < 2) || (!small && !state.gpuBytes))
            throw std::runtime_error(name + " unexpected resolution, fallback or history");
        if (effects.openSky.enabled() &&
            (sky.tier != effects.openSky.tier || !sky.reason.empty() || !sky.bytes))
            throw std::runtime_error(name + " open sky unavailable. " + sky.reason);
        const auto& weather = pipeline.weatherState();
        const bool drops = effects.weather.precipitation > 0 && effects.weatherLook.detail > 0;
        if ((weather.drops > 0) != drops || (drops && (!weather.sheltered || !weather.bytes)))
            throw std::runtime_error(name + " invalid precipitation state. " + weather.reason);
        pipeline.capture(output / (name + ".png"));
    }
};

void check(const gpu::Config& config, const fs::path& output, const render::atmosphere::Atlas& atlas,
           bool reverse) {
    const std::string prefix = reverse ? "upscale-air-reverse-" : "upscale-air-forward-";
    const auto camera = gpu::test::camera(config);
    gpu::Quality quality{.shadowResolution = 128,
                         .photometric = true,
                         .reversedDepth = reverse,
                         .virtualGeometry = 0,
                         .occlusionCulling = false,
                         .atmosphere = &atlas,
                         .outputPass = true,
                         .upscale = request};
    auto scene = gpu::test::receiverAndBlocker();
    // Grey before grey clouds would leave the upscaler's colour box without width in one axis, and rounding would decide there.
    scene.materials[0].base = {.6f, .66f, .6f, 1};
    {
        gpu::Pipeline pipeline(scene, config, quality);
        Shot shot{output, prefix, pipeline, camera};
        shot.view.camera.forward = glm::normalize(glm::vec3(0, .4f, -1));
        shot.effects.seaLevel = -2;
        shot.effects.atmosphereSteps = 16;
        shot.draw("day");
        shot.light.direction.y = -.4f;
        shot.draw("night");
        shot.light.direction.y = 1;
        shot.draw("restored");
    }
    {
        quality.atmosphere = nullptr;
        quality.openSky = true;
        gpu::Pipeline pipeline(scene, config, quality);
        Shot shot{output, prefix, pipeline, camera};
        shot.view.camera.forward = glm::normalize(glm::vec3(0, .4f, -1));
        shot.light.radiance = glm::vec3(0);
        auto& sky = shot.effects.openSky;
        shot.draw("off");
        sky = {.tier = render::SkyTier::low, .sun = {.6f, .8f, .5f}, .stars = 0};
        shot.draw("clear");
        const auto bytes = pipeline.openSkyState().bytes;
        gpu::test::settleClearAir(pipeline, shot.view, shot.light, shot.effects);
        sky.highClouds = {.cirrus = .6f, .veil = .45f};
        shot.draw("high");
        if (pipeline.openSkyState().bytes <= bytes)
            throw std::runtime_error("No high cloud storage");
        sky.time += .0625;
        sky.driftX += .5;
        sky.highClouds.veil = .8f;
        shot.draw("drift", false);
        shot.draw("cut");
        sky.clouds = {.cover = .8f, .heaps = .45f, .height = 1200, .thickness = 1100};
        // Where no picture of these clouds hangs on a ray that rounding moves. See "One ray at a torn cloud edge" in the test log.
        sky.driftX += 28000;
        shot.draw("low");
        shot.draw("held", false);
        // FSR needs a view-owned cloud picture at least 256 render pixels across.
        shot.view.width = 381;
        shot.view.camera.aspect = float(shot.view.width) / float(shot.view.height);
        pipeline.resize(shot.view.width, shot.view.height);
        shot.draw("small", true, true);
        shot.view.width = camera.width;
        shot.view.camera.aspect = camera.camera.aspect;
        pipeline.resize(camera.width, camera.height);
        sky = {};
        shot.draw("disabled");
    }
    {
        quality.openSky = false;
        quality.weather = true;
        scene.nodes[0].local = glm::mat4({6, 0, 0, 0}, {0, 0, -4, 0}, {0, 1, 0, 0}, {0, -1, -2, 1});
        scene.nodes[1].visible = false;
        scene.materials[0].base = {.23f, .23f, .23f, 1};
        scene.updateWorld();
        retryRain(config, output, scene, quality, prefix);
        gpu::Pipeline pipeline(scene, config, quality);
        Shot shot{output, prefix, pipeline, camera};
        shot.light = {.clear = {.003f, .01f, .026f, 1},
                      .ambient = glm::vec3(.25f),
                      .direction = {.45f, 1, .2f},
                      .radiance = glm::vec3(2)};
        shot.draw("dry");
        shot.effects.groundWater.wetness = 1;
        shot.draw("wet");
        shot.effects.weather = {.precipitation = 18, .gustiness = 0, .seconds = 2};
        shot.effects.weatherLook.detail = 0;
        shot.draw("mist");
        shot.effects.weatherLook = {.brightness = 2, .detail = .5f};
        shot.draw("rain");
        shot.effects.weather.seconds += .0625;
        shot.draw("tick", false);
        shot.effects.weather.seconds = 2;
        shot.draw("replay");
    }
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    const auto atlas = render::atmosphere::bake();
    for (bool reverse : {false, true})
        check(config, argv[2], atlas, reverse);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Upscale sky and weather test failed. %s\n", e.what());
    return 1;
}
