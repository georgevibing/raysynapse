// SPDX-License-Identifier: MIT
// The back of the emitter faces the camera. Only its bounced light reaches
// the white receiver, with the sun, ambient term and direct lamps off.
#include "test-sky.hpp"
#include <cstdio>
#include <string>

namespace {
namespace render = raysynapse::render;
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;
using Mode = gpu::DiffuseLight;
using Technique = gpu::DiffuseTechnique;

void check(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "receiver"}, {.name = "panel", .emissive = {7, 1, 0}}};
    auto& panel = scene.nodes[1].local;
    panel = glm::mat4(1);
    panel[0][0] = -.55f;
    panel[1][1] = .65f;
    panel[2][2] = -1;
    panel[3] = {-.82f, 0, 1.1f, 1};
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .ambientOcclusion = true,
                            .diffuseGrid = true,
                            .diffuseDraws = 8});
    std::printf("Diffuse lighting on %s\n", pipeline.adapter().c_str());
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    gpu::Effects effects{.indirect = 0,
                         .reflections = 0,
                         .shadows = false,
                         .lightPoints = gpu::LightPoints::everyPixel,
                         .diffuseSamples = 4};
    const auto draw = [&](Mode mode, const char* name) {
        effects.diffuseLight = mode;
        effects.indirect = mode == Mode::off ? 0.f : 1.f;
        pipeline.draw(view, light, effects);
        const auto technique = pipeline.diffuseLight();
        const auto expected = mode == Mode::off      ? Technique::off
                              : mode == Mode::probes ? Technique::probes
                                                     : Technique::surface;
        const auto bytes = pipeline.diffuseBytes();
        std::printf("%s: technique %u, %llu bytes, limited %u\n", name, unsigned(technique),
                    static_cast<unsigned long long>(bytes), unsigned(pipeline.diffuseLimited()));
        if (technique != expected || pipeline.diffuseLimited() || (mode != Mode::off && !bytes) ||
            pipeline.lightPoints().probes)
            throw std::runtime_error(std::string("Unexpected diffuse light path in ") + name);
        pipeline.capture(output / (std::string("diffuse-") + name + ".png"));
    };
    draw(Mode::off, "off");
    draw(Mode::low, "low");
    draw(Mode::shared, "shared");
    const auto surfaceBytes = pipeline.diffuseBytes();
    draw(Mode::shared, "retained");
    panel[3].x = .82f;
    scene.updateWorld();
    draw(Mode::shared, "moved");
    panel[3].x = -.82f;
    scene.updateWorld();
    draw(Mode::probes, "probes");
    if (pipeline.diffuseBytes() <= surfaceBytes)
        throw std::runtime_error("Probe snapshot is missing from diffuse storage");
    draw(Mode::off, "restored");
}

// Two fresh views follow identical probe schedules. The dark, two-sided
// card stands 20 cm in front of the receiver and blocks incoming sky light.
void contact(const gpu::Config& config, const fs::path& output, bool enabled) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials[1].base = {0, 0, 0, 1};
    scene.materials[1].doubleSided = true;
    auto& block = scene.nodes[1].local;
    block = glm::mat4(1);
    block[0][0] = .26f;
    block[1][1] = .42f;
    block[3] = {.12f, .12f, .2f, 1};
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .ambientOcclusion = true,
                            .diffuseGrid = true,
                            .diffuseDraws = 8});
    const gpu::Lighting light{.ambient = glm::vec3(1), .radiance = glm::vec3(0)};
    gpu::Effects effects{.indirect = 1,
                         .reflections = 0,
                         .shadows = false,
                         .diffuseLight = Mode::probes,
                         .lightPoints = gpu::LightPoints::everyPixel};
    effects.ambientOcclusion = {.enabled = enabled, .quality = gpu::OcclusionQuality::traced};
    auto view = gpu::test::camera(config);
    const std::string prefix = enabled ? "diffuse-contact-" : "diffuse-control-";
    for (unsigned tick = 0; tick < 3; ++tick) {
        view.time = float(tick) / 60;
        pipeline.draw(view, light, effects);
        if (pipeline.diffuseLight() != Technique::probes || pipeline.occlusionTraced() != enabled ||
            pipeline.lightPoints() != gpu::LightPointState{} || pipeline.diffuseLimited())
            throw std::runtime_error("Expected per-pixel probes with the selected contact setting");
        pipeline.capture(output / (prefix + std::to_string(tick) + ".png"));
    }
}

// The sun stands behind the wall and shines over it. It reaches only the
// far side of a red shelf, which no camera sees, so every picture shows
// light that bounced or came from the sky. A closed layer of clouds then
// leaves little of the sun, also where the rays of these passes end.
void underClouds(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.nodes[0].local[0][0] = 2.4f;
    scene.nodes[0].local[1][1] = 1.7f;
    scene.materials[1].base = {0, 0, 0, 1};
    scene.materials[1].doubleSided = true;
    auto& block = scene.nodes[1].local;
    block = glm::mat4(1);
    block[0][0] = .26f;
    block[1][1] = .42f;
    block[3] = {.12f, .12f, .2f, 1};
    scene.materials.push_back({.name = "shelf", .base = {.9f, .05f, .02f, 1}});
    scene.nodes.push_back({"shelf", -1,
                           {{-.55f, 0, 0, 0}, {0, .28f, .28f, 0}, {0, .7071068f, -.7071068f, 0}, {-.82f, -.3f, .45f, 1}}});
    scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .shadowPages = 1, // Light points need them on Direct3D 12 and Vulkan.
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .openSky = true,
                            .outputPass = true,
                            .ambientOcclusion = true,
                            .diffuseGrid = true,
                            .diffuseDraws = 8});
    auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false, .diffuseSamples = 4};
    auto& sky = effects.openSky;
    sky = {.tier = render::SkyTier::low, .sun = {0, 1, -.15f}, .stars = 0};
    const auto draw = [&](const char* name, Mode mode, bool traced = false, unsigned frames = 1) {
        effects.diffuseLight = mode;
        effects.indirect = mode == Mode::off ? 0.f : 1.f;
        effects.ambientOcclusion = {.enabled = traced, .quality = gpu::OcclusionQuality::traced};
        for (unsigned i = 0; i < frames; ++i)
            pipeline.draw(view, light, effects);
        const auto expected = mode == Mode::off      ? Technique::off
                              : mode == Mode::probes ? Technique::probes
                                                     : Technique::surface;
        const auto& state = pipeline.openSkyState();
        const auto points = pipeline.lightPoints();
        std::printf("%s: technique %u, traced %u, at points %u\n", name, unsigned(pipeline.diffuseLight()),
                    unsigned(pipeline.occlusionTraced()), unsigned(points.occlusion));
        if (pipeline.diffuseLight() != expected || pipeline.occlusionTraced() != traced ||
            points.occlusion != (traced && view.width > config.width) || state.tier != sky.tier ||
            !state.reason.empty() || state.cloudsComing)
            throw std::runtime_error(std::string("Unexpected light under the open sky in ") + name);
        pipeline.capture(output / (std::string("diffuse-") + name + ".png"));
    };
    // The light of the sky moves on in every frame, also while the programs of the clouds are made. Have them first. Clear
    // air behind a cut then starts that light again, so every picture below comes at the same frame of it.
    const render::SkyClouds closed{.cover = 1, .heaps = 0, .height = 100, .thickness = 900, .density = 4};
    sky.clouds = closed;
    gpu::test::waitForClouds(pipeline, view, light, effects);
    sky.clouds = {};
    gpu::test::settleClearAir(pipeline, view, light, effects);
    draw("sun-shared", Mode::shared);
    draw("sun-probes", Mode::probes);
    const auto under = [&](const render::SkyClouds& clouds) {
        effects.diffuseLight = Mode::off;
        effects.indirect = 0;
        sky.clouds = clouds;
        gpu::test::waitForClouds(pipeline, view, light, effects);
    };
    under(closed);
    draw("cloud-off", Mode::off);
    draw("cloud-shared", Mode::shared);
    draw("cloud-probes", Mode::probes);
    // The camera reads the field of the frame before. A larger view traces
    // it at light points, with programs of their own.
    draw("cloud-contact", Mode::probes, true, 2);
    draw("cloud-control", Mode::probes);
    view.width = 768;
    view.height = 512;
    pipeline.resize(view.width, view.height);
    draw("cloud-points", Mode::probes, true, 2);
    draw("cloud-points-off", Mode::probes);
    // A thin layer lets a part of the sun through. Its map is whole at once behind clear air, and late behind other clouds.
    view.width = config.width;
    view.height = config.height;
    pipeline.resize(view.width, view.height);
    sky.clouds = {};
    gpu::test::settleClearAir(pipeline, view, light, effects);
    auto thin = closed;
    thin.density = .06f;
    under(thin);
    draw("thin-off", Mode::off);
    draw("thin-shared", Mode::shared);
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = raysynapse::gpu::test::captureConfig(argc, argv);
    check(config, argv[2]);
    contact(config, argv[2], false);
    contact(config, argv[2], true);
    underClouds(config, argv[2]);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Diffuse lighting: %s\n", e.what());
    return 1;
}
