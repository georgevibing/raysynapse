// SPDX-License-Identifier: MIT
// A narrow card casts a shadow on a sheet that spreads red farther than
// green or blue. Its shadow moves independently of the visible silhouette.
#include "test-scene.hpp"
#include <cstdio>
#include <string>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;
using Mode = gpu::ScatterMode;

void check(const gpu::Config& config, const fs::path& output, unsigned samples, bool independent) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials[0].base = {.65f, .52f, .42f, 1};
    scene.materials[0].lobes = {.scatter = 1, .scatterDistance = {.075f, .018f, .005f}};
    if (independent) {
        // Force separate maps with no change to the specular response.
        // Both backends draw edge scattering without the blur reservation.
        scene.textures = {{"white", 1, 1, 1, render::Format::srgb8, {255, 255, 255, 255}},
                          {"wide", 2, 1, 1, render::Format::rgba8, {0, 0, 0, 255, 0, 0, 0, 255}}};
        scene.materials[0].lobes.specularColourMap = 0;
        scene.materials[0].lobes.specularMap = 1;
    }
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 512,
                            .sceneSamples = samples,
                            .photometric = true,
                            .layerInspection = true,
                            .lobes = true,
                            .scatterBlur = !independent});
    const auto prefix = "scatter-" + std::to_string(samples) + "-";
    std::printf("Scattering %ux on %s\n", samples, pipeline.adapter().c_str());
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1},
                              .ambient = glm::vec3(.04f),
                              .direction = {1, .25f, 1},
                              .radiance = {3.6f, 3.8f, 4}};
    gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0};
    const auto draw = [&](const char* name, Mode expected) {
        scene.updateWorld();
        pipeline.draw(view, light, effects);
        if (pipeline.scatterMode() != expected || pipeline.plainLobes())
            throw std::runtime_error(prefix + name + " unexpected scatter mode");
        pipeline.capture(output / (prefix + name + ".png"));
    };
    if (independent) {
        draw("independent", Mode::edge);
        return;
    }
    effects.disableLobes = true;
    draw("stock", Mode::none);
    effects.disableLobes = false;
    effects.scatterBlur = false;
    draw("edge", Mode::edge);
    effects.scatterBlur = true;
    draw("blur", Mode::blur);
    scene.nodes[1].local[3].x = -.4f;
    draw("moved", Mode::blur);
    effects.scatterBlur = false;
    draw("moved-edge", Mode::edge);
    effects.disableLobes = true;
    draw("moved-stock", Mode::none);
    effects.disableLobes = false;
    effects.scatterBlur = true;
    scene.nodes[1].local[3].x = .4f;
    draw("restored", Mode::blur);
    effects.scatterBlur = false;
    draw("fallback", Mode::edge);
    effects.disableLobes = true;
    draw("off", Mode::none);
    effects.disableLobes = false;
    effects.scatterBlur = true;
    effects.finish.debug = gpu::Finish::layers;
    draw("layers", Mode::edge); // There is no light to blur.
    effects.finish = {};
    draw("light", Mode::blur);
}

struct CameraOnly : render::ScenePolicy {
    void configure(unsigned, const render::Material&, render::DrawStyle& style) const {
        style.castsShadow = false;
    }
};

// A card close in front of a scattering sheet. It is left out of the shadow
// map, so only the search in the camera depth can darken the sheet beside it.
// The search needs the depth of the sheet, which shades after the other surfaces.
void contact(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials[0].lobes = {.scatter = 1, .scatterDistance = {.02f, .01f, .005f}};
    auto& block = scene.nodes[1].local;
    block = glm::mat4(1);
    block[0][0] = .26f;
    block[1][1] = .42f;
    block[3] = {.12f, .12f, .2f, 1};
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .lobes = true,
                            .scatterBlur = true,
                            .contactShadows = true,
                            .sunCache = false});
    pipeline.setSunCascades(1, 5);
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .15f, .65f}, .radiance = glm::vec3(4)};
    gpu::Effects effects{.indirect = 0, .reflections = 0};
    const auto draw = [&](bool enabled, const char* name) {
        effects.contactShadows = {.enabled = enabled, .thickness = .015f, .length = .25f, .lamps = 0};
        for (unsigned i = 0; i < 3; ++i)
            pipeline.draw(view, light, effects, CameraOnly{});
        if (pipeline.scatterMode() != Mode::blur || pipeline.contactShadows() != enabled)
            throw std::runtime_error("Unexpected scatter mode or contact shadow path");
        pipeline.capture(output / ("scatter-contact-" + std::string(name) + ".png"));
    };
    draw(false, "off");
    draw(true, "on");
    draw(false, "reset");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    check(config, argv[2], 1, false);
    check(config, argv[2], 4, false);
    check(config, argv[2], 1, true);
    contact(config, argv[2]);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Scattering test failed. %s\n", error.what());
    return 1;
}
