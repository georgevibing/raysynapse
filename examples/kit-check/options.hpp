// SPDX-License-Identifier: MIT
// Exercise feature intersections on the crease fixture. Eight submitted frames
// per pair, with a moving GPU-skinned stalk and a translucent box.
#pragma once
#include "occlusion.hpp"
#include <engine/device/raster-options.hpp>
#include <engine/render/skinning.hpp>

namespace optioncheck {
using namespace engine;
enum Feature : unsigned { fog, occlusionField, reflections, indirect, cascades, terrain, lobes, count };
inline constexpr std::array names{"fog", "occlusion", "reflections", "indirect", "cascades", "terrain", "lobes"};
struct Pair {
    unsigned first, second;
    std::string name;
    unsigned off = count;
    bool has(Feature feature) const { return first == feature || second == feature; }
};
struct Check {
    OcclusionCheck room;
    std::vector<render::SkinWeights> weights;
    std::optional<render::Skinning> skin;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::vector<Pair> pairs;
    unsigned refused = 0;
    int tint = -1, scalar = -1;
    gpu::Config config;
    gpu::Quality quality(const Pair& pair) const {
        gpu::Quality q{.shadowResolution = 512, .photometric = true};
        q.skinning = &*skin;
        q.fogTile = pair.has(fog) ? 16u : 0u;
        q.ambientOcclusion = pair.has(occlusionField);
        q.screenReflections = pair.has(reflections);
        q.indirectSurfaces = pair.has(indirect);
        q.lobes = pair.has(lobes);
        if (pair.has(cascades)) {
            q.sunCascades = 3;
            q.sunDistance = 32;
            if (pair.name == "cascades-prepared")
                q.alternateRaster = gpu::RasterProfile{4, 256};
        }
        // Indirect light currently refuses host surfaces. The same ball uses
        // its stock material there. The terrain pair must exercise that refusal.
        if (!q.indirectSurfaces || pair.has(terrain))
            q.shaders = {"toon"};
        if (pair.has(terrain))
            q.shaders.push_back(gpu::terrainLayersShader);
        return q;
    }
    Check(const std::filesystem::path& root, bool debug)
        : room(root, debug), config{.width = occlusion::width, .height = occlusion::height,
                                   .shaderDirectory = root / "shaders", .canvas = "#view"} {
        config.debug = debug;
        auto& scene = room.scene;
        auto& glass = scene.materials[scene.draws[room.boxNode].material];
        glass.blend = true;
        glass.base.a = .5f;
        // White RGB and linear alpha leave the image unchanged. Different footprints
        // force the independent-map shader, including on an edit after upload.
        tint = int(scene.textures.size());
        scene.textures.push_back({"tint", 2, 1, 1, render::Format::srgb8, {255,255,255,0, 255,255,255,0}});
        scalar = int(scene.textures.size());
        scene.textures.push_back({"strength", 1, 1, 1, render::Format::rgba8, {0,0,0,255}});
        scene.nodes[room.boxNode].local = glm::translate(glm::mat4(1), glm::vec3(.2f, .55f, -1.9f));
        // A strip of polished metal inset in the floor. Keep the layered surface visible
        // on either side. The original crease fixture had only fully rough receivers.
        scene.draws[room.postNode].material = unsigned(scene.materials.size());
        scene.materials.push_back({.name = "Mirror", .base = {.52f, .52f, .52f, 1},
                                   .roughness = .085f, .metallic = .85f});
        scene.nodes[room.postNode].local = glm::scale(
            glm::translate(glm::mat4(1), glm::vec3(.71f, -.012f, -1.32f)), glm::vec3(11.f,.003f,25.f));
        scene.updateWorld();
        weights.resize(room.stalkBind.size());
        for (auto& w : weights)
            w.weights[0] = 1;
        const render::SkinActor actor{.rest = room.stalkBind, .weights = weights, .joints = 1,
                                      .firstVertex = scene.deform.firstVertex};
        skin.emplace(scene, std::span(&actor, 1));
        for (unsigned a = 0; a < count; ++a)
            for (unsigned b = a + 1; b < count; ++b) {
                Pair pair{a, b, std::string(names[a]) + "-" + names[b]};
                auto q = quality(pair);
                const auto options = gpu::detail::rasterOptions(q);
                const auto conflict = std::ranges::find_if(gpu::detail::conflicts, [&](auto rule) {
                    return options.active[unsigned(rule.a)] && options.active[unsigned(rule.b)];
                });
                if (conflict == std::end(gpu::detail::conflicts)) {
                    pairs.push_back(pair);
                    for (auto off : {a, b})
                        pairs.push_back({a, b, pair.name + "-no-" + names[off], off});
                    continue;
                }
                // A nonexistent shader directory must never be reached.
                auto invalid = config;
                invalid.shaderDirectory = root / "missing";
                try {
                    gpu::Pipeline p(scene, invalid, q);
                    throw std::runtime_error("Accepted " + pair.name);
                } catch (const std::invalid_argument& e) {
                    std::string_view text(e.what());
                    if (!text.contains(gpu::detail::optionNames[unsigned(conflict->a)]) ||
                        !text.contains(gpu::detail::optionNames[unsigned(conflict->b)]))
                        throw;
                    ++refused;
                }
            }
        pairs.push_back({cascades, count, "cascades-prepared"});
    }
    void draw(unsigned index) {
        pipeline.reset();
        const auto& pair = pairs.at(index);
        auto q = quality(pair);
        if (pair.off == cascades)
            q.sunCascades = 0, q.sunDistance = 0;
        auto& scene = room.scene;
        scene.nodes[room.postNode].visible = pair.has(reflections);
        scene.materials[scene.draws[room.ballNode].material].shader = q.shaders.empty() ? -1 : 0;
        auto& pane = scene.materials[scene.draws[room.boxNode].material];
        pane.lobes = {};
        if (q.lobes) {
            pane.lobes.transmission = .7f;
            pane.lobes.specular = .6f;
            pane.lobes.specularColourMap = tint;
            if (pair.has(terrain))
                pane.lobes.specularMap = scalar;
        }
        const bool layered = pair.has(terrain) && pair.off != terrain;
        scene.materials[room.groundMaterial].shader = layered ? 1 : -1;
        scene.nodes[room.floorNode].visible = !layered;
        for (int id : room.groundShown)
            scene.nodes[id].visible = layered;
        pipeline = std::make_unique<gpu::Pipeline>(scene, config, q);
        if (layered) {
            render::TerrainLayers layers;
            layers.layers.push_back({{.name = "Grass", .base = {.08f, .45f, .1f, 1}, .roughness = 1}, 2});
            (void)pipeline->setTerrainLayers(room.groundMaterial, layers, *room.ground);
        }
        if (q.indirectSurfaces) {
            const gpu::IndirectSurface panel{{0, 2, -3}, {2, 0, 0}, {0, 2, 0}, {}, {1, .2f, .1f}};
            pipeline->setIndirectSurfaces(std::span(&panel, 1));
        }
        const render::lights::Light lamp{.position = {0, 1, -1}, .intensity = {3, 2, 1}};
        pipeline->setLights(std::span(&lamp, 1));
        gpu::Effects fx;
        fx.ambientOcclusion.enabled = q.ambientOcclusion && pair.off != occlusionField;
        if (q.fogTile && pair.off != fog)
            fx.fog.extinction = .04f;
        fx.reflections = q.screenReflections && pair.off != reflections ? 1.f : 0.f;
        fx.indirect = q.indirectSurfaces && pair.off != indirect ? 1.f : 0.f;
        fx.bounceRadius = q.indirectSurfaces ? 6.f : 0.f;
        for (unsigned k = 0; k < 8; ++k) {
            if (q.alternateRaster) {
                if (k == 3) {
                    const auto previous = pipeline->rasterProfile();
                    try {
                        pipeline->selectRaster({1, 4096}, 4, 20);
                        throw std::runtime_error("Unprepared raster request was accepted");
                    } catch (const std::invalid_argument& error) {
                        if (!std::string_view(error.what()).contains("Quality::alternateRaster") ||
                            previous != pipeline->rasterProfile())
                            throw;
                    }
                }
                const auto next = k % 2 ? *q.alternateRaster : gpu::RasterProfile{1, 512};
                pipeline->selectRaster(next, k % 2 ? 2 : 3, 32, k % 2 ? 128 : 256);
                if (pipeline->rasterProfile() != next)
                    throw std::runtime_error("Wrong raster profile after switch");
            }
            if (q.lobes && pair.has(cascades) && (k == 4 || k == 6)) {
                pane.lobes.specularMap = k == 4 ? scalar : -1;
                (void)pipeline->edit({});
            }
            // Exercise plain, lobed and restored materials without re-creating the pipeline.
            fx.disableLobes = q.lobes && (pair.off == lobes || (k >= 2 && k < 4));
            if (q.lobes && (k == 2 || k == 4))
                pipeline->reset();
            const auto pose = glm::translate(glm::mat4(1), glm::vec3(-.03f * k, 0, 0));
            if (!skin->setPalette(0, std::span(&pose, 1)))
                throw std::runtime_error("Palette rejected");
            render::ViewInput view{.camera = occlusion::lens(occlusion::crease, 0), .width = occlusion::width,
                                   .height = occlusion::height, .time = float(k) / 60,
                                   .sampling = render::Sampling::temporal};
            pipeline->draw(view, {}, fx);
        }
    }
};
} // namespace optioncheck
