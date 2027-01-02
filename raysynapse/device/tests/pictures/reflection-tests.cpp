// SPDX-License-Identifier: MIT
// A red marker stands over a black metallic floor. Its reflected image
// at y = -1 m comes from the previous resolved view, including in motion.
#include "cluster-panel.hpp"
#include "reflection-scene.hpp"
#include <cstdio>
#include <string>
#include <utility>

namespace {
namespace gpu = raysynapse::gpu;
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
    effects.screenReflections.maxThickness = 0;
    try {
        pipeline.draw(view, light, effects);
        throw std::runtime_error("Accepted zero reflection thickness");
    } catch (const std::invalid_argument&) {
        effects.screenReflections.maxThickness = gpu::ScreenReflections{}.maxThickness;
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
    view.sampling = raysynapse::render::Sampling::temporal;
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

// A mirror in the floor, drawn from clusters, behind a low wall. The eye rises over the wall between two frames. The first
// one that shows the mirror has to show the marker in it. Without `mirror` nothing reflects, and the wall alone decides.
void appears(const gpu::Config& config, const fs::path& output, bool mirror) {
    auto scene = gpu::test::markerOverFloor();
    const glm::vec3 middle{-.52f, -.55f, .35f};
    constexpr float half = .3f;
    scene.nodes[0].local = glm::mat4(glm::vec4(half, 0, 0, 0), glm::vec4(0, 0, -half, 0), glm::vec4(0, half, 0, 0), glm::vec4(middle, 1));
    scene.materials.push_back({.name = "wall", .base = {0, 0, 1, 1}, .roughness = 1, .unlit = true});
    glm::mat4 wall(1);
    wall[0][0] = .3f;
    wall[1][1] = .28f;
    wall[3] = {-.2f, -.22f, 2, 1};
    scene.nodes.push_back({"wall", -1, wall});
    scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.clusters.meshes = {gpu::test::clusterPanel(false)};
    scene.clusters.draws = {0, raysynapse::render::clusters::NONE, raysynapse::render::clusters::NONE};
    scene.updateWorld();
    // So few hidden clusters are looked for in some frames only. Here every frame does.
    const auto usual = std::exchange(gpu::clusters::Second::rest, 1u);
    const gpu::ReflectionPlane floor{.center = middle, .halfExtent = {half, half}};
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 8,
                            .occlusionCulling = false,
                            .screenReflections = mirror,
                            .sunCache = false,
                            .reflectionPlanes = {&floor, mirror ? 1u : 0u}});
    pipeline.setSunCascades(1, 5);
    auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    gpu::Effects effects{.indirect = 0, .feedback = 0, .reflections = mirror ? 1.f : 0.f, .shadows = false};
    if (mirror) // A pipeline without reflections refuses settings for them.
        effects.screenReflections.quality = gpu::ReflectionQuality::high;
    struct Tile : raysynapse::render::ScenePolicy {
        void configure(unsigned id, const raysynapse::render::Material&, raysynapse::render::DrawStyle& style) const {
            style.clusters = id ? raysynapse::render::clusters::NONE : 0u;
            style.clusterError = 1;
        }
    };
    const auto draw = [&](const char* name, unsigned frames, unsigned shown) {
        const auto frame = [&] {
            gpu::test::nextFrame();
            pipeline.draw(view, light, effects, Tile{});
        };
        frame();
        for (unsigned i = 0; i < 600 && gpu::test::clustersComing(pipeline); ++i)
            frame();
        for (unsigned i = 1; i < frames; ++i) // The counts are those of a frame a few back.
            frame();
        const auto state = pipeline.reflectionState();
        const auto g = pipeline.virtualGeometry();
        std::printf("Mirror of clusters %s: %s, %u draws, %u clusters\n", name, gpu::reflectionName(state.technique), g.draws, g.clusters);
        if (state.technique != (mirror ? Technique::planar : Technique::off) || g.technique != gpu::GeometryTechnique::clusters || g.draws != 1 ||
            (frames > 1 && g.clusters != shown))
            throw std::runtime_error(std::string("Unexpected mirror of clusters ") + name + " " + g.reason + g.error);
        pipeline.capture(output / ("reflection-clusters-" + std::string(name) + ".png"));
    };
    draw(mirror ? "behind" : "covered", 8, 0);
    view.camera.eye = {0, 1, 3};
    view.camera.forward = glm::normalize(middle - view.camera.eye);
    if (mirror)
        draw("appear", 1, 1);
    draw(mirror ? "stay" : "open", 8, 1);
    gpu::clusters::Second::rest = usual;
}

// A pane of glass in front of the marker, the floor and the background. The surfaces that a trace starts from are drawn
// first, and their depth stays for the camera. The glass must not be in it, or nothing behind the pane draws. The marker
// hides a blended card, which shows nowhere. But the camera draws a depth of its own then, so both pictures are the same.
void behindGlass(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = gpu::test::markerOverFloor();
    scene.materials.push_back({.name = "pane", .roughness = .05f});
    scene.materials.back().lobes.transmission = 1;
    scene.materials.push_back({.name = "card", .base = {0, 1, 0, .5f}, .roughness = .05f, .blend = true});
    const auto place = [](float x, float y, glm::vec3 at) {
        return glm::mat4(glm::vec4(x, 0, 0, 0), glm::vec4(0, y, 0, 0), glm::vec4(0, 0, 1, 0), glm::vec4(at, 1));
    };
    scene.nodes.push_back({"pane", -1, place(1.2f, .8f, {0, 0, 1})});
    scene.nodes.push_back({"card", -1, place(.1f, .1f, {-.52f, -.1f, -.4f})});
    for (unsigned i : {2u, 3u})
        scene.draws.push_back({i, i, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {.1f, .3f, .6f, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    const gpu::Effects effects{.indirect = 0, .reflections = 1, .shadows = false};
    for (const bool card : {false, true}) {
        scene.nodes[3].visible = card;
        scene.updateWorld();
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = 128,
                                .sceneSamples = samples,
                                .photometric = true,
                                .shadowPages = 1,
                                .pageSize = 256,
                                .lobes = true,
                                .screenReflections = true,
                                .sunCache = false});
        pipeline.setSunCascades(1, 5);
        for (unsigned i = 0; i < 2; ++i)
            pipeline.draw(view, light, effects);
        const auto state = pipeline.reflectionState();
        if (state.technique != Technique::screen || state.draws != (card ? 3u : 2u) || !pipeline.hasLobes() || pipeline.plainLobes())
            throw std::runtime_error("The glass is not among the surfaces that reflect");
        pipeline.capture(output / ("reflection-" + std::to_string(samples) + (card ? "-glass-card.png" : "-glass.png")));
    }
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = raysynapse::gpu::test::captureConfig(argc, argv);
    for (const auto samples : {1u, 4u}) {
        check(config, argv[2], samples);
        retry(config, argv[2], samples);
        behindGlass(config, argv[2], samples);
    }
    wetHistory(config, argv[2]);
    appears(config, argv[2], false);
    appears(config, argv[2], true);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Screen reflections: %s\n", e.what());
    return 1;
}
