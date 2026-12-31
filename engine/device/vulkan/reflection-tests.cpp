// SPDX-License-Identifier: MIT
// A red marker stands over a black metallic floor. Its reflected image
// at y = -1 m comes from the previous resolved view, including in motion.
#include "reflection-scene.hpp"
#include <cstdio>
#include <string>

namespace {
namespace gpu = engine::gpu;
namespace fs = std::filesystem;
using Technique = gpu::ReflectionTechnique;

// Throw after trace recording but before queue submission. The next
// accepted image must use the same march dither as the direct path.
void retry(const gpu::Config& config, const fs::path& output, unsigned samples) {
    struct Refused {};
    struct Panel final : gpu::LastPass {
        bool refuse = false;
        void draw(const Frame&) override {
            if (refuse)
                throw Refused{};
        }
    } panel;
    auto scene = gpu::test::markerOverFloor();
    // Above 0.2 the shader rotates four rays per pixel on every accepted frame.
    scene.materials[0].roughness = .28f;
    const auto prefix = "reflection-" + std::to_string(samples) + "-";
    for (bool reject : {false, true}) {
        gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .sceneSamples = samples,
                                               .photometric = true, .weather = true, .outputPass = true,
                                               .screenReflections = true,
                                               .reflectionTechnique = Technique::screen});
        auto view = gpu::test::camera(config);
        view.shot = 7;
        view.jitter = false;
        const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
        gpu::Effects effects{.indirect = 0, .reflections = 1, .shadows = false};
        effects.screenReflections.quality = gpu::ReflectionQuality::low;
        effects.lastPass = &panel;
        const auto draw = [&] {
            pipeline.draw(view, light, effects);
            if (pipeline.reflectionState().technique != Technique::screen)
                throw std::runtime_error("Missing reflection on retry");
        };
        draw();
        draw();
        if (reject) {
            panel.refuse = true;
            try {
                draw();
                throw std::runtime_error("Expected a refused reflection");
            } catch (const Refused&) {
                panel.refuse = false;
            }
        }
        draw();
        pipeline.capture(output / (prefix + (reject ? "retry.png" : "direct.png")));
        if (!reject) {
            draw();
            pipeline.capture(output / (prefix + "next.png"));
            // Wet ground uses the weather shader and a shorter march. The
            // next dry frame must restore the ordinary trace constants.
            effects.groundWater.wetness = 1;
            draw();
            draw();
            if (!pipeline.weatherState().sheltered)
                throw std::runtime_error("Wet reflection missed the ground pass");
            pipeline.capture(output / (prefix + "wet.png"));
            effects.groundWater = {};
            draw();
            draw();
            pipeline.capture(output / (prefix + "dry.png"));
        }
    }
}

void check(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::markerOverFloor();
    auto& marker = scene.nodes[1].local;
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .screenReflections = true,
                            .reflectionTechnique = Technique::screen});
    if (!pipeline.hasScreenReflections() || !pipeline.viewProfile().screenReflections)
        throw std::runtime_error("Missing screen reflection reservation");
    std::printf("%u-sample screen reflections on %s\n", samples, pipeline.adapter().c_str());
    auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto capture = [&](const char* name) {
        pipeline.capture(output / ("reflection-" + std::to_string(samples) + "-" + name + ".png"));
    };
    const auto draw = [&](const char* name, bool enabled = true) {
        pipeline.draw(view, light, effects);
        const auto state = pipeline.reflectionState();
        if (state.technique != (enabled ? Technique::screen : Technique::off) ||
            state.draws != (enabled ? 1u : 0u) || state.triangles != (enabled ? 2u : 0u) ||
            state.target != UINT32_MAX || state.plane != UINT32_MAX || state.probe || state.movingMirror)
            throw std::runtime_error(std::string("Unexpected screen reflection path in ") + name);
        capture(name);
    };
    draw("off", false);
    effects.reflections = 1;
    effects.screenReflections.quality = gpu::ReflectionQuality::high;
    draw("cold");
    draw("warm");
    effects.screenReflections.thickness = 0;
    try {
        pipeline.draw(view, light, effects);
        throw std::runtime_error("Accepted zero reflection thickness");
    } catch (const std::invalid_argument&) {
        effects.screenReflections.thickness = gpu::ScreenReflections{}.thickness;
    }
    capture("rejected");
    draw("retained");
    marker[3].x = .52f;
    scene.updateWorld();
    draw("move");
    draw("settled");
    effects.reflections = 0;
    draw("disabled", false);
    effects.reflections = 1;
    draw("restart");
    draw("again");

    // Both dimensions are odd. No texels from the old pyramid can
    // contribute to the first picture at the new size.
    pipeline.resize(307, 209);
    view.width = 307;
    view.height = 209;
    view.camera.aspect = float(view.width) / float(view.height);
    draw("resize");
    draw("resized");
    effects.screenReflections = {};
    pipeline.selectViews({});
    draw("released", false);
    pipeline.selectViews({.screenReflections = true});
    draw("recreated");
    draw("ready");
}

// Four samples, a floor that may become a mirror and a reconstructed view:
// the trace then reads a mirror of one sample. Wet ground adds its own
// version of that program, for the mirror and for the picture before.
void wetHistory(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::markerOverFloor();
    const gpu::ReflectionPlane floor{.center = {0, -.55f, .25f}, .halfExtent = {2.5f, 1.75f}};
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = 4,
                            .photometric = true,
                            .weather = true,
                            .outputPass = true,
                            .screenReflections = true,
                            .temporalScale = gpu::TemporalScale::percent67,
                            .temporalHistory = gpu::TemporalHistory::output,
                            .reflectionPlanes = {&floor, 1}});
    auto view = gpu::test::camera(config);
    view.sampling = engine::render::Sampling::temporal;
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    effects.groundWater.wetness = 1;
    const auto draw = [&](const char* name, Technique expected, gpu::ReflectionQuality quality) {
        effects.reflections = expected == Technique::off ? 0.f : 1.f;
        effects.screenReflections.quality = quality;
        pipeline.reset();
        for (unsigned i = 0; i < 3; ++i)
            pipeline.draw(view, light, effects);
        const auto state = pipeline.reflectionState();
        std::printf("Wet history %s: technique %s\n", name, gpu::reflectionName(state.technique));
        if (state.technique != expected || pipeline.weatherState().sheltered != (effects.groundWater.wetness > 0))
            throw std::runtime_error(std::string("Unexpected wet reflection in ") + name);
        pipeline.capture(output / ("reflection-wet-history-" + std::string(name) + ".png"));
    };
    using Level = gpu::ReflectionQuality;
    draw("off", Technique::off, Level::high);
    draw("mirror", Technique::planar, Level::high);
    draw("screen", Technique::screen, Level::low);
    effects.groundWater.wetness = 0;
    draw("dry", Technique::screen, Level::low);
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = engine::gpu::test::captureConfig(argc, argv);
    for (const auto samples : {1u, 4u}) {
        check(config, argv[2], samples);
        retry(config, argv[2], samples);
    }
    wetHistory(config, argv[2]);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Screen reflections: %s\n", e.what());
    return 1;
}
