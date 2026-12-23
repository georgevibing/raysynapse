// SPDX-License-Identifier: MIT
// Material lobes with ambient occlusion in one pipeline (S6, merge round). The lobe programs
// have no occlusion term, so lobed surfaces draw unoccluded while stock surfaces in the same
// frame are occluded as before. On WebGPU every scene pass binds the same group 0, so a blended
// surface drawn after glass (in the transmissive and transparent pass) reads the field too.
//
// A floor meets a wall. A stock ball and a sheen sphere stand in the crease; a blended grey card
// lies on the floor in front of the ball, and a tinted glass pane hangs away from both. Ambient light
// only, so occlusion is all that darkens the crease. Each step draws `aoFrames` frames from a cut
// (the first frame has no field) and every frame is captured; lobes.mjs reads the last.
//   ao-lobes     lobes and occlusion on
//   ao-stock     occlusion on, lobes off: the sheen sphere draws the stock surface
//   ao-none      lobes on, occlusion off (no Quality::ambientOcclusion)
//   ao-plain     both off: the control that the crease is occluded where the spheres stand
//   ao-glass     ao-lobes with the pane shown: the card draws after the glass
//   ao-mask      unlit: stock surfaces blue, sphere green, card red, pane yellow
// Included by main.cpp.
#pragma once
#include "lobes.hpp"

namespace lobecheck {
enum AoFlag : unsigned {
    aoLobes = 1,
    aoOcclusion = 2,
    aoGlass = 4,
    aoMask = 8,
};
struct AoStep {
    std::string name;
    unsigned flags;
    unsigned frame;
};
constexpr unsigned aoFrames = 6;
inline std::vector<AoStep> occlusionSteps() {
    std::vector<AoStep> out;
    const std::pair<const char*, unsigned> runs[]{
        {"ao-lobes", aoLobes | aoOcclusion}, {"ao-stock", aoOcclusion}, {"ao-none", aoLobes},
        {"ao-plain", 0},                     {"ao-glass", aoLobes | aoOcclusion | aoGlass},
    };
    for (const auto& [name, flags] : runs)
        for (unsigned i = 0; i < aoFrames; ++i)
            out.push_back({std::string(name) + "-" + std::to_string(i), flags, i});
    out.push_back({"ao-mask", aoMask, 0});
    return out;
}

struct OcclusionLobes {
    static constexpr float albedo = .5f, aoRadius = .5f;
    static constexpr glm::vec3 ballAt{-.3f, .4f, -2.5f}, sphereAt{1.f, .4f, -2.55f}, cardAt{-.3f, .005f, -2.2f},
        paneAt{-1.6f, 1.1f, -1.f};
    fs::path root;
    bool debug = false;
    render::Scene scene;
    std::vector<render::Material> original;
    std::uint32_t ballMat = 0, sphereMat = 0, cardMat = 0, paneMat = 0, floorMat = 0;
    std::size_t paneNode = 0;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::optional<unsigned> current;

    OcclusionLobes(const fs::path& directory, bool debugLayer) : root(directory), debug(debugLayer) {
        render::MeshBuilder b;
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        const auto up = glm::rotate(glm::mat4(1), -glm::half_pi<float>(), {1, 0, 0});
        const auto grey = b.material({.name = "Grey", .base = {albedo, albedo, albedo, 1}, .roughness = 1});
        (void)b.mesh(b.geometry(render::plane(40, 40, 4, 4)), grey, up);
        (void)b.mesh(b.geometry(render::plane(12, 5)), grey, at({0, 2.5f, -3}));
        const auto ball = b.material({.name = "Stock ball", .base = {albedo, albedo, albedo, 1}, .roughness = 1});
        (void)b.mesh(b.geometry(render::sphere(.4f, 96, 48)), ball, at(ballAt));
        render::Material sheen{.name = "Sheen sphere", .base = {albedo, albedo, albedo, 1}, .roughness = 1};
        sheen.lobes.sheenColour = {.9f, .7f, .8f};
        sheen.lobes.sheenRoughness = .5f;
        const auto sphere = b.material(sheen);
        (void)b.mesh(b.geometry(render::sphere(.4f, 96, 48)), sphere, at(sphereAt));
        const auto card = b.material({.name = "Blended card", .base = {.3f, .3f, .3f, .6f}, .roughness = 1,
                                      .blend = true, .doubleSided = true});
        (void)b.mesh(b.geometry(render::plane(.9f, .9f)), card, at(cardAt) * up);
        // Tinted so the pane check sees that it drew.
        render::Material clear{.name = "Glass pane", .base = {.8f, .8f, .8f, 1}, .roughness = 0};
        clear.lobes.transmission = 1;
        clear.lobes.specular = 0;
        const auto pane = b.material(clear);
        paneNode = b.mesh(b.geometry(render::plane(.8f, .8f)), pane, at(paneAt)).index();
        scene = b.finish();
        floorMat = grey.index();
        ballMat = ball.index();
        sphereMat = sphere.index();
        cardMat = card.index();
        paneMat = pane.index();
        original = scene.materials;
    }

    static render::ViewInput view(unsigned frame) {
        const glm::vec3 eye{0, 1.2f, 1.5f}, target{0, .3f, -2.5f};
        return {.camera = {eye, glm::normalize(target - eye), .9f, float(W) / H, .1f, 60},
                .width = W, .height = H, .sampling = render::Sampling::single, .jitter = false, .cut = frame == 0};
    }

    void release() {
        pipeline.reset();
        current.reset();
    }
    void use(unsigned flags) {
        if (current == flags && pipeline)
            return;
        pipeline.reset();
        scene.materials = original;
        if (flags & aoMask) {
            const auto paint = [&](std::uint32_t m, glm::vec3 c) {
                scene.materials[m] = {.name = original[m].name, .base = {c, 1}, .doubleSided = true, .unlit = true};
            };
            paint(floorMat, {0, 0, 1});
            paint(ballMat, {0, 0, 1});
            paint(sphereMat, {0, 1, 0});
            paint(cardMat, {1, 0, 0});
            paint(paneMat, {1, 1, 0});
        }
        scene.nodes[paneNode].visible = (flags & (aoGlass | aoMask)) != 0;
        scene.updateWorld();
        gpu::Config config{.width = W, .height = H, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        gpu::Quality quality{.photometric = true, .outputPass = true};
        quality.lobes = (flags & aoLobes) != 0;
        quality.ambientOcclusion = (flags & aoOcclusion) != 0;
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, quality);
        current = flags;
    }
    void draw(const AoStep& step) {
        use(step.flags);
        gpu::Lighting light;
        light.clear = {0, 0, 0, 1};
        light.radiance = glm::vec3(0);
        light.ambient = glm::vec3(1);
        light.exposure = .6f;
        gpu::Effects effects{.extent = 30, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.ambientOcclusion = {.enabled = (step.flags & aoOcclusion) != 0, .radius = aoRadius};
        // A lobed surface sends its view back to every pixel. Draw the frames beside it the same way.
        effects.lightPoints = gpu::LightPoints::everyPixel;
        pipeline->draw(view(step.frame), light, effects);
    }
};
} // namespace lobecheck
