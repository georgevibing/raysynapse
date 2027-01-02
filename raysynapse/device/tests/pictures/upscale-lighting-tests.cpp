// SPDX-License-Identifier: MIT
// With FSR the scene attachments are larger than their populated viewport.
// Match fog attenuation, camera-only sun blockers and automatic point lighting.
#include "test-scene.hpp"
#include "../../../render/primitives.hpp"
#include <array>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;

// Keep the sun map clear for contact checks. Other controls use the ordinary
// caster policy, so the emitter behind the camera-facing card still bounces.
struct CameraOnly : render::ScenePolicy {
    void configure(unsigned, const render::Material&, render::DrawStyle& style) const {
        style.castsShadow = false;
    }
};

void check(const gpu::Config& config, const fs::path& output, bool reverse) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials[1].base = {0, 0, 0, 1};
    scene.materials[1].doubleSided = true;
    scene.materials.push_back({.name = "panel", .emissive = {7, 1, 0}});
    glm::mat4 panel(1);
    panel[0][0] = -.55f;
    panel[1][1] = .65f;
    panel[2][2] = -1;
    panel[3] = {-.82f, 0, 1.1f, 1};
    scene.nodes.push_back({"panel", -1, panel});
    scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    auto& block = scene.nodes[1].local;
    block = glm::mat4(1);
    block[0][0] = .26f;
    block[1][1] = .42f;
    block[3] = {.12f, .12f, .2f, 1};
    scene.updateWorld();
    constexpr gpu::Upscale request{gpu::UpscaleMode::quality, gpu::UpscaleTechnique::fsr};
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .reversedDepth = reverse,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .ambientOcclusion = true,
                            .contactShadows = true,
                            .fogTile = 8,
                            .fogSlices = 48,
                            .sunCache = false,
                            .diffuseGrid = true,
                            .diffuseDraws = 8,
                            .upscale = request});
    pipeline.setSunCascades(1, 5);
    const std::string prefix = reverse ? "upscale-lighting-reverse-" : "upscale-lighting-forward-";
    std::printf("%s on %s\n", prefix.c_str(), pipeline.adapter().c_str());
    auto view = gpu::test::camera(config);
    view.sampling = render::Sampling::temporal;
    gpu::Lighting light{.clear = {0, 0, 0, 1},
                        .ambient = glm::vec3(1),
                        .direction = {1, .15f, .65f},
                        .radiance = glm::vec3(0)};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    unsigned tick = 0;
    const auto draw = [&](const char* name, gpu::LightPointState expected = {}, bool traced = false) {
        view.time = float(++tick) / 60;
        view.cut = true;
#ifdef __EMSCRIPTEN__
        constexpr bool slow = true; // A browser without a cache compiles the programs for longer than five seconds.
#else
        const bool slow = config.softwareAdapter;
#endif
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(slow ? 45 : 5);
        for (;;) {
            gpu::FrameStats::Totals stats{};
            if (effects.shadows)
                pipeline.draw(view, light, effects, CameraOnly{}, nullptr, &stats);
            else
                pipeline.draw(view, light, effects, render::ScenePolicy{}, nullptr, &stats);
            const auto state = pipeline.upscaleState();
            if (!state.preparing && stats.views) {
                if (state.heldLastPicture || state.active != gpu::UpscaleActive::fsr31 ||
                    state.requested != request || state.reason != gpu::UpscaleReason::none ||
                    state.width != 2 * view.width / 3 || state.height != 2 * view.height / 3 ||
                    state.outputWidth != view.width || state.outputHeight != view.height ||
                    state.historyFrames != 1 || !state.reset || !state.gpuBytes)
                    throw std::runtime_error(prefix + name + " did not render with FSR 3.1");
                if (effects.indirect == 0 && expected.occlusion &&
                    pipeline.diffuseBytes() != gpu::detail::pointLayout(state.width, state.height).bytes())
                    throw std::runtime_error(prefix + name +
                                             " did not size light points to the render viewport");
                break;
            }
            if (!state.preparing || std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error(prefix + name + " could not finish preparation. " + state.detail);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        const auto technique =
            effects.indirect > 0 ? gpu::DiffuseTechnique::probes : gpu::DiffuseTechnique::off;
        if (pipeline.lightPoints() != expected || pipeline.occlusionTraced() != traced ||
            pipeline.contactShadows() != effects.contactShadows.enabled || pipeline.contactLamps() ||
            pipeline.diffuseLight() != technique || pipeline.diffuseLimited())
            throw std::runtime_error(prefix + name + " selected unexpected lighting");
        pipeline.capture(output / (prefix + name + ".png"));
    };
    draw("clear");
    effects.fog = {.extinction = .64f, .albedo = glm::vec3(0), .distance = 6};
    draw("fog");
    effects.fog = {};
    draw("restored");
    effects.ambientOcclusion = {.enabled = true, .radius = .6f, .quality = gpu::OcclusionQuality::high};
    draw("ambient", {.occlusion = true});
    effects.ambientOcclusion.enabled = false;
    light.ambient = glm::vec3(.08f);
    light.radiance = glm::vec3(4);
    effects.shadows = true;
    draw("sun");
    effects.contactShadows = {.enabled = true, .thickness = .015f, .length = .25f, .lamps = 0};
    draw("contact");
    effects.ambientOcclusion.enabled = true;
    draw("combined", {.occlusion = true});
    effects.shadows = false;
    effects.contactShadows.enabled = effects.ambientOcclusion.enabled = false;
    light.ambient = light.radiance = glm::vec3(0);
    block[3].x = .58f;
    scene.updateWorld();
    draw("dark");
    effects.indirect = 1;
    effects.diffuseLight = gpu::DiffuseLight::probes;
    draw("probes", {.probes = true});
    effects.ambientOcclusion.enabled = true;
    draw("both", {.probes = true, .occlusion = true});
    effects.lightPoints = gpu::LightPoints::everyPixel;
    draw("pixel");
    effects.lightPoints = gpu::LightPoints::automatic;
    effects.ambientOcclusion.quality = gpu::OcclusionQuality::traced;
    draw("trace", {.probes = true}, true);
}

// Draws the small card as a blended one. Nothing asks for that program before.
struct Faded : render::ScenePolicy {
    bool on = false;
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        style.blend = on && id == 2;
    }
};

// Two views beside the window share the store of bounce light, and the first keeps what it worked out there while
// nothing changes. Then the second one draws once under another sun, with a program that a browser still has to compile.
// The browser sends its list, bounce light and all, and shows no picture. The first view must not take that light for
// its own. The other APIs compile at once and draw both.
void keptLight(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials[1] = {.name = "shelf", .base = {.9f, .05f, .02f, 1}};
    // A plank with six sides. The surface grid gets no bounced sunlight from a sheet without thickness.
    const auto plank = render::box(1.8f, .04f, 1);
    const auto first = unsigned(scene.vertices.size());
    scene.draws[1] = {1, 1, unsigned(scene.indices.size()), unsigned(plank.indices.size()), {-.9f, -.02f, -.5f}, {.9f, .02f, .5f}};
    scene.vertices.insert(scene.vertices.end(), plank.vertices.begin(), plank.vertices.end());
    for (const auto i : plank.indices)
        scene.indices.push_back(first + i);
    scene.nodes[1].local = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, -.47f, .55f, 1}};
    scene.materials.push_back({.name = "card"});
    scene.nodes.push_back({"card", -1, {{.2f, 0, 0, 0}, {0, .2f, 0, 0}, {0, 0, .2f, 0}, {1.1f, .5f, .3f, 1}}});
    scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .diffuseGrid = true,
                            .diffuseDraws = 8,
                            .upscale = gpu::Upscale{gpu::UpscaleMode::off, gpu::UpscaleTechnique::fsr}});
    const gpu::RenderTarget feed{.width = config.width, .height = config.height, .clearHint = {0, 0, 0, 1}};
    pipeline.setTargets(std::array{feed, feed});
    pipeline.setUpscale(1, {gpu::UpscaleMode::quality, gpu::UpscaleTechnique::fsr});
    gpu::Hud panel;
    panel.target(0, {0, 0, float(config.width), float(config.height)});
    const auto view = gpu::test::camera(config);
    auto beside = view;
    beside.sampling = render::Sampling::temporal;
    beside.cut = true;
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .direction = {0, 1, .15f}, .radiance = glm::vec3(2)};
    auto other = light;
    other.radiance = {0, 0, 12};
    gpu::Effects effects{.indirect = 1, .reflections = 0, .shadows = false, .diffuseLight = gpu::DiffuseLight::shared, .diffuseSamples = 4};
    Faded faded;
    unsigned tick = 0;
    // One frame of the window. The answer tells whether every view that it asked for has a new picture.
    const auto frame = [&](bool both) {
        gpu::FrameStats::Totals first{}, second{};
        pipeline.renderTo(0, view, light, effects, render::ScenePolicy{}, &first);
        if (first.views && both) {
            beside.time = float(++tick) / 60;
            pipeline.renderTo(1, beside, other, effects, faded, &second);
        }
        if (first.views)
            pipeline.present(panel);
        gpu::test::nextFrame();
        return first.views && (!both || second.views);
    };
    const auto keep = [&](const char* name) {
        if (!frame(false) || !frame(false))
            throw std::runtime_error(std::string("The first view did not draw in ") + name);
        const auto technique = effects.indirect > 0 ? gpu::DiffuseTechnique::surface : gpu::DiffuseTechnique::off;
        if (pipeline.diffuseLight() != technique || pipeline.diffuseLimited())
            throw std::runtime_error(std::string("Unexpected bounce light in ") + name);
        pipeline.capture(output / (std::string("upscale-lighting-") + name + ".png"));
    };
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
    while (!frame(true) || pipeline.upscaleState(1).preparing || pipeline.upscaleState(1).active != gpu::UpscaleActive::fsr31) {
        if (std::chrono::steady_clock::now() >= deadline)
            throw std::runtime_error("The second view could not finish preparation. " + pipeline.upscaleState(1).detail);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    keep("kept");
    faded.on = true;
    const bool drew = frame(true);
    std::printf("Kept bounce light: the second view %s\n", drew ? "drew" : pipeline.upscaleState(1).detail.c_str());
#ifdef __EMSCRIPTEN__
    if (drew || !pipeline.upscaleState(1).preparing)
        throw std::runtime_error("The second view had to wait for a program");
#endif
    keep("kept-again");
    effects.indirect = 0;
    keep("kept-off");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (bool reverse : {false, true})
        check(config, argv[2], reverse);
    keptLight(config, argv[2]);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Upscaling lighting failed. %s\n", e.what());
    return 1;
}
