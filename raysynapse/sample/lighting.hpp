#pragma once
#include <raysynapse/animation/import.hpp>
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/materials/library.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <iostream>

namespace {
using namespace raysynapse;

// A moving ribbon, a painted receiver and an emissive reflector.
// Keep all three on the same live device throughout the sequence.
class LightingStudio {
    render::Scene scene;
    animation::Actor actor;
    animation::Player player;
    struct Finishes : materials::Policy {
        using Policy::Policy;
        bool mirror = false, hide = false;
        void configure(unsigned id, const render::Material& material, render::DrawStyle& style) const {
            Policy::configure(id, material, style);
            if (mirror && id == 1)
                style.castsShadow = false;
            if (hide && id == 1)
                style.visible = false;
        }
    } finishes{scene};
    materials::Library library;
    std::unique_ptr<gpu::Pipeline> pipe;
    unsigned width = 360, height = 240;
    bool compute;
#ifdef RAYSYNAPSE_MATERIAL_MAPS
    gpu::MaterialMapVersion version;
#endif

  public:
    static constexpr unsigned count = 32, bendCount = 9;
    LightingStudio(const std::filesystem::path& dir, gpu::Tracing tracing, bool debug = false,
                   bool computeBend = false, gpu::Quality quality = {}, bool software = false)
        : scene(assets::loadScene(dir / "studio.pack")),
          actor(animation::appendActor(scene, dir / "ribbon.rig")), compute(computeBend) {
        if (!player.bind(actor.rig) || !player.play(actor.rig.clip("bend"), false))
            throw std::runtime_error("Invalid ribbon animation");
        library.define("paint", {.base = glm::vec4(.65f, .65f, .65f, 1), .roughness = .65f});
        library.define("mirror", {.roughness = .055f, .metallic = 1.f}, "paint");
        library.define("satin", {.roughness = .42f, .coat = .3f, .anisotropy = .93f}, "mirror");
        library.define("cross", {.rotation = glm::radians(90.f)}, "satin");
        library.define("flat", {.unlit = true}, "paint");
        library.define("lamp", {.base = glm::vec4(.5f, .04f, .02f, 1),
                                .emissive = glm::vec3(5, .08f, .04f),
                                .doubleSided = true});
        finishes.apply(0, library.resolve("paint"));
        finishes.apply(1, library.resolve("lamp"));
        scene.nodes[0].local = glm::scale(glm::mat4(1), {4.6f, 2.4f, 1});

        scene.updateWorld();
        gpu::Config config{.width = width,
                           .height = height,
                           .shaderDirectory = dir / "shaders",
                           .canvas = "#proof",
                           .debug = debug,
                           .softwareAdapter = software,
                           .repeatable = true}; // The images are compared, including the first one after a resize.
        quality.shadowResolution = 512;
        quality.tracing = tracing;
        quality.computeBend = compute;
        pipe = std::make_unique<gpu::Pipeline>(scene, config, quality);
#ifdef RAYSYNAPSE_VULKAN
        constexpr auto rays = "Vulkan ray queries";
#else
        constexpr auto rays = "DXR 1.1";
#endif
        std::cout << (pipe->tracing() ? rays : "Raster") << " on " << pipe->adapter() << '\n';
    }
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    const gpu::Pipeline& pipeline() const { return *pipe; }
#endif
    bool tracing() const { return pipe->tracing(); }

#ifdef RAYSYNAPSE_MATERIAL_MAPS
    // Draw 0 through 4 in order. Never retain the caller's pixels.
    void drawVersion(unsigned step) {
        if (step == 1) {
            const render::Texture ink{"Ink", 1, 1, 1, render::Format::srgb8, {34, 101, 218, 255}};
            version = pipe->cacheMaterialMaps(std::array{gpu::MaterialMap{0, gpu::Channel::albedo, &ink}});
        } else if (step == 2 || step == 3) {
            if (!pipe->selectMaterialMaps(version, step == 3))
                throw std::logic_error("Draw the new ink before switching versions");
        } else if (step == 0 || step == 4) {
            pipe->setMaterialMaps({});
        } else
            throw std::out_of_range("Material version step");
        draw(0);
    }
#endif

    // On a fresh surface compare two ways to move the ribbon. Preserve the
    // skeleton example's shot numbers and history on its own surface.
    void drawBend(unsigned shot) {
        constexpr float loads[bendCount]{0, 1, 1, -1, 0, 1, -1, -1, 1};
        if (shot >= bendCount)
            throw std::out_of_range("Bend shot");
        const auto t = loads[shot];
        const render::Bend field{.pivotScale = {0, 0, .3f, 1},
                                 .reach = {1.8f, -1.8f, .3f, .2f},
                                 .top = {.14f * t, -.35f * t, .005f * t, 0},
                                 .bottom = {-.06f * t, .14f * t, 0, 0},
                                 .collar = .015f};
        scene.nodes[1].visible = false;
        scene.nodes[actor.node].local = field.carrier();
        scene.updateWorld();
        auto& bounds = scene.draws[actor.firstDraw];
        bounds.minimum = glm::vec3(-1);
        bounds.maximum = glm::vec3(1);
        if (!compute) {
            auto out = std::span(scene.vertices).subspan(actor.firstVertex, actor.rig.vertices.size());
            for (size_t i = 0; i < out.size(); ++i)
                out[i].color.w = render::Bend::pack(glm::vec3(actor.rig.vertices[i].color));
            field.apply(actor.rig.vertices, out);
            ++scene.deform.revision;
        }
        render::ViewInput input{
            .camera = {{0, 0, 3}, {0, 0, -1}, glm::radians(60.f), float(width) / float(height), .1f, 30},
            .width = width,
            .height = height,
            .sampling = shot >= 5 ? render::Sampling::temporal : render::Sampling::single,
            .jitter = false,
            .cut = shot == 8};
        gpu::Lighting light{.ambient = glm::vec3(.025f), .direction = {1, 0, 1}};
        gpu::Effects effects{.extent = 2.65f,
                             .penumbra = 1,
                             .indirect = 0,
                             .reflections = 0,
                             .shadows = shot != 2,
                             .samples = 32,
                             .packedMotion = true};
        pipe->draw(input, light, effects, finishes, compute ? &field : nullptr);
    }

    void draw(unsigned shot, double seconds = -1) {
        if (shot >= count)
            throw std::out_of_range("Lighting shot");
        const auto w = shot == 13 ? 480u : 360u, h = shot == 13 ? 270u : 240u;
        if (w != width || h != height) {
            pipe->resize(w, h);
            width = w;
            height = h;
        }
        // Keep the emitter and its reflection spatially distinct in mirror shots.
        const bool mirror = shot == 15 || shot == 16 || shot == 31;
        finishes.hide = shot == 31;
        const bool glass = shot >= 28 && shot <= 30;
        finishes.mirror = mirror;
        scene.nodes[1].local = mirror
                                   ? glm::scale(glm::translate(glm::mat4(1), {-.85f, 0, 1.3f}), {.55f, 1, 1})
                                   : glm::scale(glm::rotate(glm::translate(glm::mat4(1), {-1.05f, 0, .7f}),
                                                            glm::radians(65.f), {0, 1, 0}),
                                                {1.5f, 2, 1});
        // Repeat the sequence with identical jitter and no feedback.
        const bool control = shot >= 22 && shot < 28;
        if (control)
            shot -= 16;
        auto lamp = library.resolve("lamp");
        if (shot == 5)
            lamp.emissive = glm::vec3(0);
        if (glass) {
            scene.nodes[1].local = glm::translate(glm::mat4(1), {shot == 28 ? -.45f : .65f, 0, 1.3f});
            lamp.alpha = materials::Alpha::blend;
            lamp.base.a = .4f;
        }
        if (shot == 20) {
            lamp.alpha = materials::Alpha::mask;
            lamp.base.a = .1f;
        }
        finishes.apply(1, lamp, false);
        const auto finish = mirror       ? "mirror"
                            : shot == 17 ? "satin"
                            : shot == 18 ? "cross"
                            : shot == 19 ? "flat"
                                         : "paint";
        finishes.apply(0, library.resolve(finish), false);
        if (!player.seek(seconds >= 0 ? seconds : (shot == 2 || shot == 11 ? 1. : 0.)) ||
            !actor.skin(scene, player, true))
            throw std::runtime_error("Cannot pose the ribbon");
        scene.updateWorld();
        const bool temporal = (shot >= 6 && shot <= 14) || glass;
        render::ViewInput input{
            .camera = {{0, 0, 3}, {0, 0, -1}, glm::radians(60.f), float(w) / float(h), .1f, 30},
            .width = w,
            .height = h,
            .sampling = temporal ? render::Sampling::temporal : render::Sampling::single,
            .jitter = !glass,
            .cut = shot == 12 || shot == 30};
        gpu::Lighting light{.ambient = glm::vec3(.025f), .direction = {1, 0, 1}};
        if (shot == 17 || shot == 18)
            light.direction = {.3f, .05f, 1};
        gpu::Effects effects{.extent = 2.65f,
                             .penumbra = 1,
                             .indirect = (shot >= 4 && shot <= 14) || shot == 20 || shot == 21 ? 1.f : 0.f,
                             .bounceRadius = 1.8f,
                             .feedback = control ? 0.f : .9f,
                             .reflections = shot == 16 || shot == 31 ? 1.f : 0.f,
                             .shadows = shot != 0,
                             .samples = 32,
                             .packedMotion = true};
        pipe->draw(input, light, effects, finishes);
    }
#ifndef __EMSCRIPTEN__
    void capture(const std::filesystem::path& path) const { pipe->capture(path); }
#endif
};
} // namespace
