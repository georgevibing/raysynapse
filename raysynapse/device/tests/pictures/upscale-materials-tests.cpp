// SPDX-License-Identifier: MIT
// A scene copy read by glass and by a moving host shader, a depth-tested
// foreground strip, then far lamps in front of a wall that moves. All controls must reach the portable FSR 3.1 path.
#include "../../../render/emitter.hpp"
#include "../../../render/primitives.hpp"
#include "test-scene.hpp"

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;
constexpr gpu::Upscale request{gpu::UpscaleMode::quality, gpu::UpscaleTechnique::fsr};

struct Capture {
    gpu::Pipeline& pipeline;
    const fs::path& output;
    render::ViewInput view;
    gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    unsigned frame{};
    const render::ScenePolicy& policy = plain;
    inline static const render::ScenePolicy plain{};

    void draw(const char* label, bool cut = true) {
        step(label, cut);
        pipeline.capture(output / (std::string("upscale-materials-") + label + ".png"));
    }
    void step(const char* label, bool cut) {
        const auto name = std::string("upscale-materials-") + label;
        view.time = float(++frame) / 60;
        view.cut = cut;
        view.sampling = render::Sampling::temporal;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
        for (;;) {
            gpu::FrameStats::Totals stats{};
            pipeline.draw(view, light, effects, policy, nullptr, &stats);
            const auto state = pipeline.upscaleState();
            if (!state.preparing && stats.views) {
                if (state.heldLastPicture || state.active != gpu::UpscaleActive::fsr31 ||
                    state.requested != request || state.reason != gpu::UpscaleReason::none ||
                    state.width != 2 * view.width / 3 || state.height != 2 * view.height / 3 ||
                    state.outputWidth != view.width || state.outputHeight != view.height ||
                    !state.historyFrames || (cut && !state.reset) || !state.gpuBytes)
                    throw std::runtime_error(name + " did not draw with FSR 3.1. " + state.detail);
                break;
            }
            if (!state.preparing || std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error(name + " preparation failed. " + state.detail);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
};

void panels(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "wall", .base = {0, 0, 1, 1}, .unlit = true},
                       {.name = "pane", .roughness = .05f},
                       {.name = "window", .shader = 0, .parameters = {3, 0, 0, 0}, .displacement = .5f}};
    scene.materials[1].lobes.transmission = 1;
    scene.materials[2].lobes.sheenColour = glm::vec3(.2f);
    glm::mat4 transform(1);
    transform[0][0] = .6f;
    transform[1][1] = .8f;
    transform[3] = {-.7f, 0, .6f, 1};
    scene.nodes[1].local = transform;
    transform[3].x = .7f;
    scene.nodes.push_back({"window", -1, transform});
    scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .shaders = {"fsr_window"},
                            .fixedMaterials = true,
                            .lobes = true,
                            .scatterBlur = true,
                            .upscale = request});
    std::printf("Upscaled scene readers on %s\n", pipeline.adapter().c_str());
    Capture shot{pipeline, output, gpu::test::camera(config)};
    shot.effects.disableLobes = true;
    shot.draw("opaque");
    shot.effects.disableLobes = false;
    shot.draw("glass");
    shot.draw("warm", false);
    scene.materials[0].base = {0, 1, 0, 1};
    scene.materials[2].parameters.w = .5f;
    shot.draw("shift", false);
    scene.materials[0].base = {0, 0, 1, 1};
    scene.materials[2].parameters.w = 0;
    shot.draw("restore");
    scene.materials[2].blend = true;
    scene.materials[2].base.a = .5f;
    shot.draw("blend");
    scene.nodes[2].visible = false;
    scene.updateWorld();
    scene.materials[1].roughness = .8f;
    scene.materials[1].lobes = {.scatter = 1, .scatterDistance = {.075f, .018f, .005f}};
    shot.light.ambient = glm::vec3(.8f);
    shot.light.radiance = glm::vec3(2);
    shot.light.direction = {0, 0, 1};
    shot.effects.scatterBlur = false;
    shot.draw("edge");
    if (pipeline.scatterMode() != gpu::ScatterMode::edge)
        throw std::runtime_error("Missing scattering edge with FSR");
    shot.effects.scatterBlur = true;
    shot.draw("skin");
    if (pipeline.scatterMode() != gpu::ScatterMode::blur)
        throw std::runtime_error("Missing scattering blur with FSR");
}

void strip(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "wire", .base = {1, 0, 0, 1}, .unlit = true},
                       {.name = "screen", .base = {0, 1, 1, 1}, .unlit = true}};
    const auto quad = scene.vertices;
    scene.vertices.insert(scene.vertices.end(), quad.begin(), quad.end());
    scene.indices.insert(scene.indices.end(), {4, 5, 6, 4, 6, 7});
    scene.draws[1].firstIndex = 6;
    scene.nodes[0].local = glm::mat4(1);
    scene.thin.resize(scene.vertices.size());
    constexpr float width = .25f * 3 / 256;
    for (unsigned i = 0; i < 4; ++i) {
        auto& pos = scene.vertices[i].position;
        scene.thin[i].across = {pos.x, 0, 0, width};
        pos.x *= width * .5f;
    }
    auto& screen = scene.nodes[1].local;
    screen = glm::mat4(1);
    screen[0][0] = .4f;
    screen[1][1] = .2f;
    screen[3].z = .6f;
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .reversedDepth = true,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .fixedMaterials = true,
                            .outputPass = true,
                            .upscale = request});
    Capture shot{pipeline, output, gpu::test::camera(config)};
    shot.draw("wire");
    shot.draw("wire-warm", false);
    scene.nodes[0].local[3].x = .75f;
    scene.updateWorld();
    shot.draw("wire-shift");
}

// Lamps so far away that their light is nearly nothing, in front of a striped wall that moves. A lamp covers three pixels
// at least and has no motion of its own. So the wall behind it has to keep its motion, and the picture is the one without
// lamps. The upscaler looks for the last picture in the wrong place otherwise.
struct Lamps : render::ScenePolicy {
    static constexpr unsigned wall = 2, columns = 8, rows = 5;
    static constexpr float depth = .5f, radius = .0003f;
    mutable const render::FrameView* view = nullptr;
    static glm::vec3 centre(unsigned lamp) {
        const glm::vec2 pixel{24 + 48 * (lamp % columns), 28 + 50 * (lamp / columns)};
        return {(pixel.x - 192) * (3 - depth) / 256, (128 - pixel.y) * (3 - depth) / 256, depth};
    }
    void begin(const render::FrameView& next, const render::Frustum&) const { view = &next; }
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        if (id >= wall && !render::filterEmissiveSphere(style, *view, centre(id - wall), radius))
            throw std::runtime_error("A far lamp was drawn as an ordinary sphere");
    }
};

void lamps(const gpu::Config& config, const fs::path& output, bool shown) {
    render::Scene scene;
    scene.materials = {{.name = "light", .base = {.8f, .8f, .8f, 1}, .unlit = true},
                       {.name = "dark", .base = {.05f, .1f, .3f, 1}, .unlit = true},
                       {.name = "lamp", .base = {0, 0, 0, 1}, .emissive = glm::vec3(1e-3f)},
                       {.name = "shaded lamp", .base = {0, 0, 0, 1}, .emissive = glm::vec3(1e-3f), .shader = 0, .parameters = {5, 0, 0, 0}}};
    scene.nodes = {{"wall"}};
    for (const unsigned odd : {0u, 1u}) {
        const auto first = unsigned(scene.indices.size());
        for (int stripe = -8; stripe < 24; stripe += 2)
            gpu::test::rectangle(scene, {24 * (stripe + int(odd)), 128}, {24, 320}, 0, 0);
        scene.draws.push_back({0, odd, first, unsigned(scene.indices.size()) - first, {-6, -2, 0}, {6, 2, 0}});
    }
    scene.thin.clear();
    const auto ball = render::sphere(Lamps::radius, 8, 4);
    const auto start = unsigned(scene.vertices.size()), first = unsigned(scene.indices.size());
    scene.vertices.insert(scene.vertices.end(), ball.vertices.begin(), ball.vertices.end());
    for (const auto index : ball.indices)
        scene.indices.push_back(start + index);
    for (unsigned lamp = 0; lamp < Lamps::columns * Lamps::rows; ++lamp) {
        scene.nodes.push_back({"lamp", -1, glm::translate(glm::mat4(1), Lamps::centre(lamp))});
        scene.nodes.back().visible = shown;
        scene.draws.push_back({lamp + 1, 2 + lamp % 2, first, unsigned(ball.indices.size()), glm::vec3(-Lamps::radius), glm::vec3(Lamps::radius)});
    }
    scene.updateWorld();
    const Lamps policy;
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .reversedDepth = true,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .shaders = {"fsr_window"},
                            .upscale = request});
    Capture shot{.pipeline = pipeline, .output = output, .view = gpu::test::camera(config), .policy = policy};
    const auto name = shown ? "lamps" : "lamps-away";
    for (unsigned i = 0; i < 12; ++i) {
        shot.step(name, i == 0);
        scene.nodes[0].local[3].x += 5 * 3.f / 256; // Five pixels of the picture.
        scene.updateWorld();
    }
    shot.draw(name, false);
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    panels(config, argv[2]);
    strip(config, argv[2]);
    for (const bool shown : {false, true})
        lamps(config, argv[2], shown);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Upscale materials test failed. %s\n", error.what());
    return 1;
}
