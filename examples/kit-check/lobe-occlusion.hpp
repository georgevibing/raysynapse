// SPDX-License-Identifier: MIT
// Material lobes with ambient occlusion in one pipeline. A lobed surface darkens as a stock one in its
// place does. On WebGPU every scene pass binds the same group 0, so a blended surface drawn after glass
// (in the transmissive and transparent pass) reads the field too.
//
// A floor meets a wall. A stock ball and one each of paint, hair, sheen, skin and an eye stand in the
// crease; a blended grey card
// lies on the floor in front of the ball, and a tinted glass pane hangs away from both. Ambient light
// only, so occlusion is all that darkens the crease. Each step draws `aoFrames` frames from a cut
// (the first frame has no field) and every frame is captured; lobes.mjs reads the last.
//   ao-lobes     lobes and occlusion on
//   ao-stock     occlusion on, lobes off: every ball draws the stock surface
//   ao-idle      ao-lobes, and the lobed balls have a coat of strength zero, which draws the stock surface
//   ao-none      lobes on, occlusion off (no Quality::ambientOcclusion)
//   ao-plain     both off: the control that the crease is occluded where the spheres stand
//   ao-glass     ao-lobes with the pane shown: the card draws after the glass
//   ao-blur      ao-lobes with the skin blur, and ao-blur-none the same without occlusion
//   ao-points, ao-points-stock, -idle, -blur and -glass   the same with the light points of the frame
//   ao-window, ao-window-none and ao-points-window   a sheet of glass a hand from the crease of floor and
//                wall that lets hardly any light through: the shade behind it is not its own
//   ao-points-cut and -4x, each with -stock   balls with idle lobes and holes, and four samples a pixel
//   ao-probes, -stock, -every and -none   idle lobes under a sun with probe light: at light points, as
//                stock balls, at every pixel, and without the probes; -traced adds rays to them
//   ao-mask      unlit: stock surfaces blue, lobed balls green, card red, pane yellow, window cyan
// Included by main.cpp.
#pragma once
#include "lobes.hpp"

namespace lobecheck {
enum AoFlag : unsigned {
    aoLobes = 1,
    aoOcclusion = 2,
    aoGlass = 4,
    aoMask = 8,
    aoIdle = 16,
    aoBlur = 32,
    aoPoints = 64,
    aoCut = 128,
    aoFour = 256,
    aoProbes = 512,
    aoEvery = 1024,
    aoDark = 2048,
    aoTraced = 4096,
    aoWindow = 8192,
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
        {"ao-idle", aoLobes | aoOcclusion | aoIdle},
        {"ao-blur", aoLobes | aoOcclusion | aoBlur},
        {"ao-blur-none", aoLobes | aoBlur},
        {"ao-points", aoLobes | aoOcclusion | aoPoints},
        {"ao-points-stock", aoOcclusion | aoPoints},
        {"ao-points-idle", aoLobes | aoOcclusion | aoPoints | aoIdle},
        {"ao-points-blur", aoLobes | aoOcclusion | aoPoints | aoBlur},
        {"ao-points-glass", aoLobes | aoOcclusion | aoPoints | aoGlass},
        {"ao-window", aoLobes | aoOcclusion | aoWindow},
        {"ao-window-none", aoLobes | aoWindow},
        {"ao-points-window", aoLobes | aoOcclusion | aoPoints | aoWindow},
        {"ao-points-cut", aoLobes | aoOcclusion | aoPoints | aoIdle | aoCut},
        {"ao-points-cut-stock", aoOcclusion | aoPoints | aoCut},
        {"ao-points-4x", aoLobes | aoOcclusion | aoPoints | aoIdle | aoFour},
        {"ao-points-4x-stock", aoOcclusion | aoPoints | aoFour},
        {"ao-probes", aoLobes | aoPoints | aoIdle | aoProbes},
        {"ao-probes-stock", aoPoints | aoProbes},
        {"ao-probes-every", aoLobes | aoPoints | aoIdle | aoProbes | aoEvery},
        {"ao-probes-none", aoPoints | aoProbes | aoDark},
        {"ao-probes-traced", aoLobes | aoOcclusion | aoPoints | aoIdle | aoProbes | aoTraced},
        {"ao-probes-traced-stock", aoOcclusion | aoPoints | aoProbes | aoTraced},
    };
    for (const auto& [name, flags] : runs)
        for (unsigned i = 0; i < aoFrames; ++i)
            out.push_back({std::string(name) + "-" + std::to_string(i), flags, i});
    out.push_back({"ao-mask", aoMask, 0});
    return out;
}

struct OcclusionLobes {
    static constexpr float albedo = .5f, aoRadius = .5f;
    static constexpr glm::vec3 ballAt{-.3f, .4f, -2.5f}, cardAt{-.3f, .005f, -2.2f},
        paneAt{-1.6f, 1.1f, -1.f}, windowAt{.35f, .22f, -2.96f};
    fs::path root;
    bool debug = false;
    render::Scene scene;
    std::vector<render::Material> original;
    std::vector<std::uint32_t> lobedMats;
    std::uint32_t ballMat = 0, cardMat = 0, paneMat = 0, windowMat = 0, floorMat = 0;
    std::size_t paneNode = 0, windowNode = 0;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::optional<unsigned> current;
    int holes = -1;
    std::string points; // Whether each step had light points, as JSON.

    OcclusionLobes(const fs::path& directory, bool debugLayer) : root(directory), debug(debugLayer) {
        render::MeshBuilder b;
        const auto at = [](glm::vec3 p) { return glm::translate(glm::mat4(1), p); };
        const auto up = glm::rotate(glm::mat4(1), -glm::half_pi<float>(), {1, 0, 0});
        const auto grey = b.material({.name = "Grey", .base = {albedo, albedo, albedo, 1}, .roughness = 1});
        (void)b.mesh(b.geometry(render::plane(40, 40, 4, 4)), grey, up);
        (void)b.mesh(b.geometry(render::plane(12, 5)), grey, at({0, 2.5f, -3}));
        const auto ball = b.material({.name = "Stock ball", .base = {albedo, albedo, albedo, 1}, .roughness = 1});
        (void)b.mesh(b.geometry(render::sphere(.4f, 96, 48)), ball, at(ballAt));
        const std::tuple<const char*, float, render::MaterialLobes> lobed[]{
            {"Paint", -2.1f, {.coatRoughness = .1f}},
            {"Hair", -1.2f, {.ior = 1.55f, .hair = .02f}},
            {"Sheen", 1.f, {.sheenColour = {.9f, .7f, .8f}, .sheenRoughness = .5f}},
            {"Skin", 1.9f, {.scatter = 1, .scatterDistance = {.004f, .002f, .001f}}},
            {"Eye", 2.95f, {.ior = 1.336f, .iris = .2f}},
        };
        for (const auto& [name, x, lobes] : lobed) {
            render::Material m{.name = name, .base = {albedo, albedo, albedo, 1}, .roughness = 1, .lobes = lobes};
            m.coat = lobes.coatRoughness > 0 ? 1.f : 0.f;
            const auto id = b.material(m);
            lobedMats.push_back(id.index());
            (void)b.mesh(b.geometry(render::sphere(.4f, 96, 48)), id, at({x, .4f, -2.55f}));
        }
        const auto card = b.material({.name = "Blended card", .base = {.3f, .3f, .3f, .6f}, .roughness = 1,
                                      .blend = true, .doubleSided = true});
        (void)b.mesh(b.geometry(render::plane(.9f, .9f)), card, at(cardAt) * up);
        // Tinted so the pane check sees that it drew.
        render::Material clear{.name = "Glass pane", .base = {.8f, .8f, .8f, 1}, .roughness = 0};
        clear.lobes.transmission = 1;
        clear.lobes.specular = 0;
        const auto pane = b.material(clear);
        paneNode = b.mesh(b.geometry(render::plane(.8f, .8f)), pane, at(paneAt)).index();
        render::Material sheet{.name = "Window", .base = {albedo, albedo, albedo, 1}, .roughness = 1};
        sheet.lobes.transmission = .01f;
        const auto window = b.material(sheet);
        windowNode = b.mesh(b.geometry(render::plane(.4f, .4f)), window, at(windowAt)).index();
        render::Texture checker{"Holes", 32, 32, 1, render::Format::rgba8, std::vector<std::uint8_t>(32 * 32 * 4, 255)};
        for (unsigned i = 0; i < 32 * 32; ++i)
            checker.bytes[i * 4 + 3] = (i % 32 / 4 + i / 32 / 4) % 2 ? 255 : 0;
        holes = int(b.texture(checker).index());
        scene = b.finish();
        floorMat = grey.index();
        ballMat = ball.index();
        cardMat = card.index();
        paneMat = pane.index();
        windowMat = window.index();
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
            for (const auto m : lobedMats)
                paint(m, {0, 1, 0});
            paint(cardMat, {1, 0, 0});
            paint(paneMat, {1, 1, 0});
            paint(windowMat, {0, 1, 1});
        }
        if (flags & aoIdle)
            for (const auto m : lobedMats) {
                scene.materials[m].lobes = {.coatRoughness = .5f};
                scene.materials[m].coat = 0;
            }
        if (!(flags & (aoLobes | aoMask))) // Without lobes a coat and the brush would still draw.
            for (const auto m : lobedMats)
                scene.materials[m] = original[ballMat];
        if (flags & aoCut)
            for (const auto m : lobedMats) {
                scene.materials[m].albedo = holes;
                scene.materials[m].cutoff = .5f;
            }
        scene.nodes[paneNode].visible = (flags & (aoGlass | aoMask)) != 0;
        scene.nodes[windowNode].visible = (flags & (aoWindow | aoMask)) != 0;
        scene.updateWorld();
        gpu::Config config{.width = W, .height = H, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        gpu::Quality quality{.photometric = true, .outputPass = true};
        quality.lobes = (flags & aoLobes) != 0;
        quality.shadowPages = flags & aoPoints ? 4 : 0; // Light points need the programs that test depth first.
        quality.sceneSamples = flags & aoFour ? 4 : 1;
        quality.scatterBlur = (flags & aoBlur) != 0;
        quality.ambientOcclusion = (flags & aoOcclusion) != 0;
        quality.diffuseGrid = (flags & aoProbes) != 0;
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
        if (step.flags & aoTraced)
            effects.ambientOcclusion.quality = gpu::OcclusionQuality::traced;
        const bool probes = step.flags & aoProbes, every = !(step.flags & aoPoints) || step.flags & aoEvery;
        effects.lightPoints = every ? gpu::LightPoints::everyPixel : gpu::LightPoints::automatic;
        if (probes) {
            light.direction = glm::normalize(glm::vec3(.3f, 1, .6f));
            light.radiance = glm::vec3(2);
            light.ambient = glm::vec3(.2f);
            effects.diffuseLight = gpu::DiffuseLight::probes;
            effects.indirect = step.flags & aoDark ? 0.f : 1.f;
        }
        // The probes gather their light over many frames.
        for (unsigned i = 0, warm = probes && step.frame + 1 == aoFrames ? 60 : 1; i < warm; ++i)
            pipeline->draw(view(i ? 1 : step.frame), light, effects);
        const auto state = pipeline->lightPoints();
        points += (points.empty() ? "\"" : ",\"") + step.name + "\":" + ((probes ? state.probes : state.occlusion) ? "true" : "false");
    }
    std::string describe() const { return "{" + points + "}"; }
};
} // namespace lobecheck
