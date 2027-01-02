// SPDX-License-Identifier: MIT
// A card 20 cm in front of a receiver. It contributes to camera depth only,
// so the ambient effect and the contact shadows of the sun and of a lamp can be measured independently.
#include "test-scene.hpp"
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;

struct CameraOnly : render::ScenePolicy {
    void configure(unsigned, const render::Material&, render::DrawStyle& style) const {
        style.castsShadow = false;
    }
};

enum class Shade { ambient, sun, lamp };

// A contact shadow covers the same part of the picture in a `large` view, which has twice the width and height.
void check(gpu::Config config, const fs::path& output, unsigned samples, Shade shade, bool large = false) {
    if (large)
        config.width *= 2, config.height *= 2;
    const bool contact = shade != Shade::ambient, lit = shade == Shade::lamp;
    auto scene = gpu::test::receiverAndBlocker();
    auto& block = scene.nodes[1].local;
    block = glm::mat4(1);
    block[0][0] = .26f;
    block[1][1] = .42f;
    block[3] = {.12f, .12f, .2f, 1};
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .shadowPages = contact ? 1u : 0u,
                            .pageSize = 256,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .ambientOcclusion = !contact,
                            .contactShadows = contact,
                            .sunCache = false});
    if (shade == Shade::sun)
        pipeline.setSunCascades(1, 5);
    if (lit) {
        // From here the card's shadow falls on the receiver as far to the left as with the sun below.
        const render::lights::Light lamp{.position = {1.2f, .3f, 1.07f},
                                         .range = 8,
                                         .intensity = glm::vec3(30),
                                         .direction = glm::normalize(glm::vec3(-1.6f, -.3f, -1.07f)),
                                         .outer = .9f,
                                         .inner = .8f};
        pipeline.setLights({&lamp, 1});
        pipeline.setShadowPages({.lights = {0}, .divisions = 1});
    }
    const std::string base = lit ? "contact-lamp" : contact ? "contact" : "ambient";
    const std::string profile = base + (samples == 1 ? "" : "4") + (large ? "-large" : "");
    std::printf("%s on %s\n", profile.c_str(), pipeline.adapter().c_str());
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.ambient = glm::vec3(contact ? .08f : 1.f),
                              .direction = {1, .15f, .65f},
                              .radiance = glm::vec3(shade == Shade::sun ? 4.f : 0.f)};
    // Without shadow pages only a browser would choose light points here. Compare one technique.
    gpu::Effects effects{
        .indirect = 0, .reflections = 0, .shadows = contact, .lightPoints = gpu::LightPoints::everyPixel};
    const auto draw = [&](bool enabled, const char* name, float length = .25f) {
        if (contact)
            effects.contactShadows = {.enabled = enabled, .thickness = .015f, .length = length, .lamps = lit ? 1u : 0u};
        else
            effects.ambientOcclusion = {
                .enabled = enabled, .radius = .6f, .quality = gpu::OcclusionQuality::high};
        // The ambient field from frame N is read during shading on frame N+1.
        for (unsigned i = 0; i < 3; ++i)
            pipeline.draw(view, light, effects, CameraOnly{});
        if (pipeline.contactShadows() != (contact && enabled) ||
            pipeline.contactLamps() != (lit && enabled ? 1u : 0u) || pipeline.occlusionTraced() ||
            (contact && !lit && !pipeline.shadowStats().sunCascades))
            throw std::runtime_error("Unexpected shadow or occlusion path in " + profile);
        pipeline.capture(output / ("occlusion-" + profile + "-" + name + ".png"));
    };
    draw(false, "off");
    draw(true, "on");
    draw(false, "reset");
    // The card is about a tenth of the height of the view away from the shadow that it casts.
    if (shade == Shade::sun && samples == 1) {
        draw(true, "reach", .14f);
        draw(true, "short", .05f);
    }
}
} // namespace

int main(int argc, char** argv) try {
    auto config = raysynapse::gpu::test::captureConfig(argc, argv);
    for (const auto shade : {Shade::ambient, Shade::sun})
        for (const auto samples : {1u, 4u})
            check(config, argv[2], samples, shade);
    check(config, argv[2], 1, Shade::sun, true);
    check(config, argv[2], 1, Shade::lamp);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Occlusion test failed. %s\n", error.what());
    return 1;
}
