// SPDX-License-Identifier: MIT
// The same receiver is lit by maps, optional ray shadows and their fallback.
#include "test-scene.hpp"
#include "../../passes/rays.hpp"
#include <cstdio>
#include <string>
#include <utility>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;

struct Casters : render::ScenePolicy {
    void configure(unsigned id, const render::Material& material, render::DrawStyle& style) const {
        style.castsShadow = id == 1 || (id == 2 && material.shader >= 0);
        style.moves = id == 1;
    }
};

void addMixed(render::Scene& scene, bool mapped) {
    // Both APIs keep this off-camera host cutout in the maps. Only the
    // ordinary red blocker belongs in the acceleration structure.
    scene.textures = {{"mask", 2, 1, 1, render::Format::srgb8, {255, 255, 255, 255, 255, 255, 255, 0}}};
    scene.materials.push_back({.name = "mapped", .cutoff = .5f, .albedo = 0});
    if (mapped)
        scene.materials.back().shader = 0;
    scene.nodes.push_back({"mapped"});
    auto& mask = scene.nodes.back().local;
    mask[0].x = .24f;
    mask[1].y = .27f;
    mask[3] = {2.025f, .1f, .65f, 1};
    scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});

    // A stock cutout and a strip over the wall, each on a distinct set of
    // pixels. Two of four samples cover the mask boundary in column 120.
    constexpr float scale = 2.5f / 256;
    scene.materials.push_back(
        {.name = "mask", .base = {1, 0, 0, 1}, .cutoff = .5f, .albedo = 0, .unlit = true});
    scene.nodes.push_back({"mask"});
    auto& visible = scene.nodes.back().local;
    visible[0].x = 12 * scale;
    visible[1].y = 24 * scale;
    visible[3] = {(120.5625f - 192) * scale, 48 * scale, .5f, 1};
    scene.draws.push_back({3, 3, 0, 6, {-1, -1, 0}, {1, 1, 0}});

    scene.materials.push_back({.name = "strip", .base = {1, 0, 0, 1}, .unlit = true});
    scene.nodes.push_back({"strip"});
    scene.thin.resize(scene.vertices.size());
    for (const auto& corner : {glm::vec2(-1, -1), glm::vec2(1, -1), glm::vec2(1, 1), glm::vec2(-1, 1)}) {
        const glm::vec3 p{(-112 + corner.x * .09375f) * scale, corner.y * 80 * scale, .5f};
        scene.vertices.push_back({p, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, glm::vec4(1)});
        scene.thin.push_back({.across = {corner.x, 0, 0, .1875f * scale}});
    }
    scene.indices.insert(scene.indices.end(), {4, 5, 6, 4, 6, 7});
    scene.draws.push_back({4, 4, 6, 6, {-1.1f, -.8f, .5f}, {-1.09f, .8f, .5f}});
}

enum class Profile { stock, light, mixed, mapped, cutout };

void check(const gpu::Config& config, const fs::path& output, unsigned samples, Profile profile) {
    const bool combined = profile == Profile::light;
    const bool cutout = profile == Profile::cutout;
    const bool mapped = profile == Profile::mapped;
    const bool mixed = mapped || profile == Profile::mixed;
    auto scene = gpu::test::receiverAndBlocker();
    if (mixed)
        addMixed(scene, mapped);
    if (cutout) {
        // The only caster is draw 1, TLAS slot 0. Only its nonzero index
        // range has the UVs needed to distinguish the two texels.
        const auto square = scene.vertices;
        for (auto& vertex : scene.vertices)
            vertex.uv = {0, 0};
        scene.vertices.insert(scene.vertices.end(), square.begin(), square.end());
        scene.indices.insert(scene.indices.end(), {4, 5, 6, 4, 6, 7});
        scene.draws[1].firstIndex = 6;
        scene.textures = {{"coverage", 2, 1, 1, render::Format::srgb8, {255, 255, 255, 255, 255, 255, 255, 0}}};
        scene.materials[1] = {
            .name = "cutout", .base = {1, .02f, .01f, 1}, .cutoff = .5f, .albedo = 0, .unlit = true};
    }
    auto& card = scene.nodes[1].local;
    if (cutout)
        card[3].x = .62f;
    card[0] = {cutout ? .28f : .18f, 0, 0, 0};
    card[1] = {0, .27f, 0, 0};
    scene.updateWorld();
    Casters casters;
    auto view = gpu::test::camera(config);
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .25f, 1}};
    gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0};
    if (cutout)
        effects.penumbra = 0;
    const auto options = render::shadows::Options::sun(1, 5);
    const auto prefix = "ray-shadow-" + std::to_string(samples) +
                        (cutout   ? "-cut-"
                         : combined ? "-light-"
                         : mapped ? "-mapped-"
                         : mixed  ? "-mixed-"
                                  : "-");
    gpu::Quality quality{.shadowResolution = 128,
                         .sceneSamples = samples,
                         .photometric = true,
                         .reversedDepth = samples == 4,
                         .shadowPages = 1,
                         .pageSize = 256,
                         .virtualGeometry = 0,
                         .occlusionCulling = false,
                         .sunCache = false};
    effects.rayShadows = {.enabled = true, .lamps = 0, .rays = 8};
    // Host shaders and stock per-sample cutouts are separate raster profiles.
    // Both must keep thin geometry and the traced opaque blocker.
    if (mapped) {
        quality.shaders = {"ray_surface"};
    } else if (mixed) {
        auto plain = scene;
        plain.thin.clear();
        gpu::Pipeline ordinary(plain, config, quality);
        ordinary.setShadowPages(options);
        effects.rayShadows.enabled = false;
        effects.shadows = false;
        ordinary.draw(view, light, effects, casters);
        ordinary.capture(output / (prefix + "plain.png"));
        quality.sampleCutouts = true;
        effects.rayShadows.enabled = true;
    } else if (combined) {
        // Both views need the solid host caster in the acceleration structure.
        // One reads probes and AO before the ray mask in the light list.
        // The other reads baked vertices in a tinted host camera program.
        quality.shaders = {"ray_surface"};
        scene.materials[1].shader = 0;
        quality.ambientOcclusion = true;
        effects.ambientOcclusion.enabled = true;
        if (samples == 1) {
            quality.diffuseGrid = true;
            quality.diffuseDraws = 8;
            effects.indirect = 1;
            effects.diffuseLight = gpu::DiffuseLight::probes;
        } else {
            quality.bakedLight = true;
            scene.materials[0].shader = 0;
            scene.baked.assign(scene.vertices.size(), render::bakeLight(glm::vec3(.02f), 1.f));
        }
    } else if (!cutout) {
        gpu::Pipeline map(scene, config, quality);
        map.setShadowPages(options);
        try {
            map.draw(view, light, effects, casters);
            throw std::runtime_error("Unreserved ray shadows accepted");
        } catch (const std::invalid_argument& error) {
            if (!std::string_view(error.what()).contains("Quality::rayShadows"))
                throw;
        }
        effects.rayShadows.enabled = false;
        map.draw(view, light, effects, casters);
        map.capture(output / (prefix + "fallback.png"));
        effects.rayShadows.enabled = true;
    }

    quality.rayShadows = true;
    gpu::Pipeline pipeline(scene, config, quality);
    pipeline.setShadowPages(options);
    std::printf("Ray shadows %ux on %s\n", samples, pipeline.adapter().c_str());
    const auto save = [&](const char* name) { pipeline.capture(output / (prefix + name + ".png")); };
    const auto draw = [&](const char* name, bool trace) {
        scene.updateWorld();
        pipeline.draw(view, light, effects, casters);
        // The visibility trees may come online over a bounded number of views.
        if (trace)
            for (unsigned i = 0; i < 8 && !pipeline.rayShadows().drawn; ++i)
                pipeline.draw(view, light, effects, casters);
        const auto result = pipeline.rayShadows();
        std::printf("%s drawn %d lamps %u triangles %llu bytes %llu %s\n", name, int(result.drawn),
                    result.lamps, static_cast<unsigned long long>(result.triangles),
                    static_cast<unsigned long long>(result.bytes), std::string(result.reason).c_str());
        if (result.drawn != trace ||
            (pipeline.shadowTechnique() == gpu::ShadowTechnique::rayTraced) != trace || pipeline.tracing() ||
            result.lamps || (trace && (result.triangles != 2 || !result.bytes)) ||
            result.reason.empty() != (trace || !effects.rayShadows.enabled))
            throw std::runtime_error(std::string("Unexpected ray shadow state for ") + name);
        if (combined) {
            const bool points = effects.lightPoints == gpu::LightPoints::automatic;
            const auto technique = samples == 1 ? gpu::DiffuseTechnique::probes : gpu::DiffuseTechnique::off;
            if (pipeline.lightPoints() != gpu::LightPointState{points && samples == 1, points} ||
                pipeline.diffuseLight() != technique || pipeline.diffuseLimited())
                throw std::runtime_error(prefix + name + " lost light points or diffuse lighting");
        }
        save(name);
    };
    effects.shadows = false;
    draw("off", false);
    effects.shadows = true;
    effects.rayShadows.enabled = false;
    draw("maps", false);
    effects.rayShadows.enabled = true;
    if (config.softwareAdapter) {
        draw("unsupported", false);
        return;
    }
    draw("on", true);
    if (combined) {
        effects.lightPoints = gpu::LightPoints::everyPixel;
        draw("pixel", true);
        return;
    }
    draw("held", true);
    if (cutout) {
        const auto mask = [&](bool flipped) {
            const std::uint32_t image = 0;
            auto& pixels = scene.textures[0].bytes;
            pixels = {255, 255, 255, 255, 255, 255, 255, 0};
            if (flipped)
                std::swap(pixels[3], pixels[7]);
            pipeline.edit({.textures = {&image, 1}});
        };
        const auto tint = [&](float alpha) {
            for (unsigned i = 4; i < 8; ++i)
                scene.vertices[i].color.a = alpha;
            const render::SceneEdit::Range corners{4, 4}, caster{1, 1};
            pipeline.edit({.vertices = {&corners, 1}, .draws = {&caster, 1}});
        };
        mask(true);
        draw("flipped", true);
        tint(.25f);
        draw("vertices", true);
        tint(1);
        mask(false);
        draw("restored", true);
    }
    if (mixed || cutout) {
        effects.rayShadows.enabled = false;
        draw("disabled", false);
        return;
    }
    effects.rayShadows.rays = 0;
    try {
        pipeline.draw(view, light, effects, casters);
        throw std::runtime_error("Invalid ray count accepted");
    } catch (const std::invalid_argument&) {
        save("rejected");
    }
    effects.rayShadows.rays = 64;
    draw("reference", true);
    effects.rayShadows.rays = 8;
    card[3].x = -.4f;
    draw("moved", true);
    card[3].x = .4f;
    draw("restored", true);
    const auto resize = [&](unsigned width, unsigned height) {
        pipeline.resize(width, height);
        view.width = width;
        view.height = height;
        view.camera.aspect = float(width) / float(height);
    };
    // The trees do not depend on the size of the picture. The images of the mask do.
    unsigned generation = 0;
    const auto rebuilt = [&](const char* name, unsigned width, unsigned height) {
        const auto before = pipeline.rayShadows().bytes;
        resize(width, height);
        draw(name, true);
        const auto rays = pipeline.rayShadows();
        if (rays.bytes != before)
            throw std::runtime_error("A resize changed the acceleration structures");
        std::printf("Ray targets %s %ux%u, structures %llu bytes, generation %u\n", name, width, height,
                    static_cast<unsigned long long>(rays.bytes), ++generation);
    };
    rebuilt("resized", 307, 209);
    rebuilt("recovered", config.width, config.height);
    const auto technique = [&](const char* step, const char* name) {
        const bool rays = pipeline.shadowTechnique() == gpu::ShadowTechnique::rayTraced;
        std::printf("State ray-shadows %s %s%s: %s\n", step, prefix.c_str(), name, rays ? "ray-shadows" : "portable-fallback");
    };
    technique("on", "recovered");
    effects.rayShadows.enabled = false;
    draw("disabled", false);
    technique("off", "disabled");
    effects.rayShadows.enabled = true;
    draw("again", true);
    technique("again", "again");
}

struct NoCaster : render::ScenePolicy {
    void configure(unsigned, const render::Material&, render::DrawStyle& style) const {
        style.castsShadow = false;
    }
};

// Rays have nothing to hit. The view has to say so and to keep its maps and contact shadows.
void empty(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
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
                            .contactShadows = true,
                            .rayShadows = true,
                            .sunCache = false});
    pipeline.setShadowPages(render::shadows::Options::sun(1, 5));
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .15f, .65f}, .radiance = glm::vec3(4)};
    gpu::Effects effects{.indirect = 0, .reflections = 0};
    const auto draw = [&](const char* name, bool contact, bool trace) {
        effects.contactShadows = {.enabled = contact, .thickness = .015f, .length = .25f, .lamps = 0};
        effects.rayShadows = {.enabled = trace, .lamps = 0, .rays = 8};
        for (unsigned i = 0; i < 3; ++i)
            pipeline.draw(view, light, effects, NoCaster{});
        const auto state = pipeline.rayShadows();
        std::printf("empty %s drawn %d contact %d %s\n", name, int(state.drawn), int(pipeline.contactShadows()),
                    std::string(state.reason).c_str());
        pipeline.capture(output / ("ray-shadow-empty-" + std::string(name) + ".png"));
        const bool named = config.softwareAdapter ? !state.reason.empty() : state.reason == gpu::passes::rays::noCaster;
        if (state.drawn || pipeline.contactShadows() != contact || (trace ? !named : !state.reason.empty()))
            throw std::runtime_error(std::string("Unexpected state without a caster for ") + name);
    };
    draw("off", false, false);
    draw("contact", true, false);
    draw("traced", true, true);
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (unsigned samples : {1u, 4u}) {
        check(config, argv[2], samples, Profile::stock);
        check(config, argv[2], samples, Profile::light);
        check(config, argv[2], samples, Profile::cutout);
    }
    check(config, argv[2], 4, Profile::mixed);
    check(config, argv[2], 4, Profile::mapped);
    empty(config, argv[2]);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Ray shadow test failed. %s\n", error.what());
    return 1;
}
