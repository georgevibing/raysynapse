// SPDX-License-Identifier: MIT
// Exercise feature intersections on the crease fixture. Eight submitted frames
// per pair, with a moving GPU-skinned stalk and a translucent box.
#pragma once
#include "occlusion.hpp"
#include "indirect-room.hpp"
#include <raysynapse/device/raster-options.hpp>
#include <raysynapse/render/skinning.hpp>

namespace optioncheck {
using namespace raysynapse;
#ifdef KIT_CHECK_TEMPORAL_EFFECTS
// Both the measurement and its one-effect-off controls use the same scene viewport.
inline void requireTemporal(const gpu::Pipeline& pipeline, const render::ViewInput& view,
                            std::string_view name, bool first) {
    const auto state = pipeline.temporalState();
    const auto scaled = [](unsigned n) { return (n * 67 + 99) / 100; };
    const bool enhanced = state.technique == gpu::TemporalTechnique::supersampled;
    const auto bytes = std::uint64_t(view.width) * view.height * (enhanced ? 80 : 16);
    if ((!enhanced && state.technique != gpu::TemporalTechnique::shared) ||
        state.scale != gpu::TemporalScale::percent67 || state.historyBytes != bytes ||
        state.width != scaled(view.width) || state.height != scaled(view.height))
        throw std::runtime_error("Expected 67% temporal reconstruction in " + std::string(name));
    if (first)
        std::cout << name << (enhanced ? " supersampled " : " shared ") << state.width << 'x' << state.height
                  << ", history " << state.historyBytes << " bytes\n";
}
#endif
enum Feature : unsigned {
    fog, occlusionField, reflections, indirect, cascades, terrain, lobes, fire, behind, diffuse, cloth, brush, host, vertex, pose, count
};
inline constexpr std::array names{"fog", "occlusion", "reflections", "indirect", "cascades", "terrain", "lobes", "volumes",
                                  "behind", "diffuse", "cloth", "brush", "host", "vertex", "skin"};
struct Pair {
    unsigned first, second;
    std::string name;
    unsigned off = count;
    roomcheck::Mode mode = roomcheck::Mode::shared;
    bool has(Feature feature) const { return first == feature || second == feature; }
};
struct Check {
    OcclusionCheck room;
    roomcheck::Room shadowScene;
    std::vector<render::SkinWeights> weights;
    std::optional<render::Skinning> skin;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::vector<Pair> pairs;
    unsigned refused = 0, emitter = 0;
    bool waits = false; // For the answer of a browser. See draw().
    int tint = -1, scalar = -1;
    gpu::Config config;
    gpu::Quality quality(const Pair& pair) const {
        gpu::Quality q{.shadowResolution = 512, .photometric = true};
        q.skinning = &*skin;
        q.fogTile = pair.has(fog) ? 16u : 0u;
        q.ambientOcclusion = pair.has(occlusionField);
        q.screenReflections = pair.has(reflections);
#ifdef KIT_CHECK_TEMPORAL_EFFECTS
        if ((q.fogTile && (q.ambientOcclusion || q.screenReflections)) ||
            (q.ambientOcclusion && q.screenReflections))
            q.temporalScale = gpu::TemporalScale::percent67;
#endif
        q.indirectSurfaces = pair.has(indirect);
        q.diffuseGrid = pair.has(diffuse);
        q.volumes = pair.has(fire) ? 1u : 0u;
        q.volumeCells = 1u << 15;
        q.lobes = pair.has(lobes) || pair.has(cloth) || pair.has(brush);
        if (pair.has(cascades)) {
            q.sunCascades = 3;
            q.sunDistance = 32;
            if (pair.name == "cascades-prepared")
                q.alternateRaster = gpu::RasterProfile{4, 256};
        }
        // Supplied panels also light host materials. Exercise their shared path.
        q.shaders = {"toon"};
        if (pair.has(terrain))
            q.shaders.push_back(gpu::terrainLayersShader);
        if (pair.has(behind))
            q.shaders.push_back("behind");
        if (pair.has(vertex))
            q.shaders = {"wave"};
        return q;
    }
    Check(const std::filesystem::path& root, bool debug)
        : room(root, debug), config{.width = occlusion::width, .height = occlusion::height,
                                   .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true} {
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
        emitter = unsigned(scene.materials.size());
        scene.materials.push_back({.name = "Emitter", .base = {0, 0, 0, 1}, .emissive = {8, 3, 1}});
        weights.resize(room.stalkBind.size());
        for (auto& w : weights)
            w.weights[0] = 1;
        const render::SkinActor actor{.rest = room.stalkBind, .weights = weights, .joints = 1,
                                      .firstVertex = scene.deform.firstVertex};
        skin.emplace(scene, std::span(&actor, 1));
        for (unsigned a = 0; a <= diffuse; ++a)
            for (unsigned b = a + 1; b < count; ++b) {
                if ((a < diffuse && b > diffuse) || (a == indirect && b == diffuse))
                    continue;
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
        for (const auto* name : {"views-switched", "views-alone", "views-off", "views-stock"})
            pairs.push_back({reflections, cascades, name});
        pairs.push_back({count, count, "automatic-shadows"});
        pairs.push_back({count, count, "automatic-unshadowed"});
        for (auto mode : roomcheck::modes)
            pairs.push_back({diffuse, host, std::string("diffuse-mode-") + roomcheck::name(mode), count, mode});
    }
    // The group of each picture, in the order of options.mjs. The check compares the pictures of a group with each other.
    std::vector<unsigned> groups() const {
        std::vector<unsigned> out;
        unsigned next = 0;
        for (const auto& pair : pairs) {
            const bool more = pair.off != count || pair.name == "views-alone" || pair.name == "views-stock" || pair.name == "automatic-unshadowed" ||
                              (pair.name.starts_with("diffuse-mode-") && pair.mode != roomcheck::modes.front());
            out.push_back(more ? next - 1 : next++);
        }
        return out;
    }
    // Four frames that select other views, then four of the last one. "alone" and "stock" draw the
    // same frames with a pipeline that never held anything else, so the pictures must match.
    void selectViews(const Pair& pair, const gpu::Quality& q, unsigned k) {
        using Scale = gpu::TemporalScale;
        using History = gpu::TemporalHistory;
        const bool off = pair.name == "views-off" || pair.name == "views-stock";
        const gpu::ViewProfile last = off ? gpu::ViewProfile{} : gpu::ViewProfile{Scale::percent67, History::output, true};
        const std::array others{gpu::ViewProfile{Scale::native, History::automatic, true}, gpu::ViewProfile{},
                                gpu::ViewProfile{Scale::percent67, History::output}, gpu::ViewProfile{Scale::native, History::automatic}};
        const bool switched = pair.name == "views-switched" || pair.name == "views-off";
        if (k >= 4 && !switched) {
            if (k == 4)
                pipeline->reset();
            return;
        }
        if (!switched)
            return;
        const auto next = k < 4 ? others[k] : last;
        pipeline->selectViews(next);
        if (pipeline->viewProfile() != next)
            throw std::runtime_error("Wrong view profile after a switch");
        if (k)
            return;
        // A pipeline refuses what it did not prepare and keeps drawing the old profile.
        auto plain = q;
        plain.temporalScale = Scale::off;
        plain.screenReflections = false;
        gpu::Pipeline other(room.scene, config, plain);
        for (const auto& [wanted, field] : {std::pair{gpu::ViewProfile{Scale::native}, "Quality::temporalScale"},
                                            std::pair{gpu::ViewProfile{.screenReflections = true}, "Quality::screenReflections"}}) {
            try {
                other.selectViews(wanted);
                throw std::runtime_error("Unprepared views were accepted");
            } catch (const std::invalid_argument& error) {
                if (!std::string_view(error.what()).contains(field) || other.viewProfile() != gpu::ViewProfile{})
                    throw;
            }
        }
    }
    // What the views hold is what the profile asked for, and nothing of the last one.
    void requireViews(const Pair& pair, const render::ViewInput& view) const {
        const auto& profile = pipeline->viewProfile();
        const auto state = pipeline->temporalState();
        const auto storage = pipeline->rasterStorage();
        const auto pixels = std::uint64_t(view.width) * view.height;
        const bool on = profile.temporalScale != gpu::TemporalScale::off;
        const auto bytes = !on ? 0 : profile.temporalHistory == gpu::TemporalHistory::output ? 16 : 80;
        const auto images = pixels * (20 * pipeline->rasterProfile().sceneSamples) +
                            (profile.screenReflections ? gpu::detail::reflectionBytes(view.width, view.height) : 0);
        if (state.historyBytes != pixels * bytes || storage.histories != pixels * (16 + bytes) || storage.window != images ||
            (state.technique == gpu::TemporalTechnique::stock) == on || state.scale != profile.temporalScale)
            throw std::runtime_error("Wrong view storage in " + pair.name + ": history " + std::to_string(state.historyBytes) +
                                     ", histories " + std::to_string(storage.histories) + ", window " + std::to_string(storage.window));
    }
    // The history grows by one each frame, also while a declared sunset dims the sky. The same dimming
    // without Effects::continuousLighting restarts it every time, and temporalState() says so.
    void requireHistory(const gpu::Quality& q) {
        gpu::Pipeline dusk(room.scene, config, q);
        render::ViewInput view{.camera = occlusion::lens(occlusion::crease, 0), .width = occlusion::width,
                               .height = occlusion::height, .sampling = render::Sampling::temporal};
        for (const bool declared : {true, false}) {
            dusk.reset();
            for (unsigned k = 0; k < 5; ++k) {
                view.time = float(k) / 60;
                view.cut = declared && k == 4;
                dusk.draw(view, {}, {.environmentScale = 1 - .1f * k, .continuousLighting = declared});
                const auto expected = declared && k < 4 ? k : 0;
                if (dusk.temporalState().historyFrames != expected)
                    throw std::runtime_error("Wrong history age in frame " + std::to_string(k) + ": " +
                                             std::to_string(dusk.temporalState().historyFrames));
            }
        }
    }
    // Whether the page has to call it again, after a browser had time to say whether it has memory for the flame.
    bool draw(unsigned index) {
        const bool again = std::exchange(waits, false);
        if (!again)
            pipeline.reset();
        const auto& pair = pairs.at(index);
        const bool views = pair.name.starts_with("views-");
        if (pair.name == "views-stock" && !again)
            requireHistory(quality(pair));
        if (pair.name.starts_with("automatic-")) {
            const gpu::Quality automatic{.tracing = gpu::Tracing::automatic, .photometric = true};
#if defined(__EMSCRIPTEN__)
            // A required request must refuse before allocating the canvas.
            // Recover on the same scene with the automatic raster route.
            if (pair.name == "automatic-shadows") {
                auto required = automatic;
                required.tracing = gpu::Tracing::required;
                try {
                    gpu::Pipeline rejected(shadowScene.scene, config, required);
                    throw std::runtime_error("WebGPU accepted required ray queries");
                } catch (const std::invalid_argument& error) {
                    if (!std::string_view(error.what()).contains("Inline ray queries are unavailable on WebGPU"))
                        throw;
                }
            }
#endif
            pipeline = std::make_unique<gpu::Pipeline>(shadowScene.scene, config, automatic);
            // The automatic fallback's internal pool must not accept manual overrides.
            for (bool sun : {false, true}) {
                try {
                    if (sun)
                        pipeline->setSunCascades(1, 10);
                    else
                        pipeline->setShadowPages({});
                    throw std::runtime_error("Automatic shadows accepted a manual reservation");
                } catch (const std::invalid_argument& error) {
                    if (std::string_view(error.what()).find("Quality::shadowPages") == std::string_view::npos)
                        throw;
                }
            }
            const render::lights::Light point{.position = {0, 3.8f, 0}, .intensity = {24, 24, 24}};
            pipeline->setLights(std::span(&point, 1));
            const render::ViewInput view{.camera = roomcheck::camera(), .width = config.width, .height = config.height};
            const bool enabled = pair.name == "automatic-shadows";
            pipeline->draw(view, roomcheck::lighting(),
                           {.indirect = 0, .reflections = 0, .traceLocalShadows = enabled});
            const auto technique = pipeline->shadowTechnique();
#if defined(__EMSCRIPTEN__)
            if (pipeline->tracing() || technique != gpu::ShadowTechnique::raster)
                throw std::runtime_error("WebGPU automatic tracing did not fall back to raster");
#endif
            if (technique != (pipeline->tracing() ? gpu::ShadowTechnique::rayTraced : gpu::ShadowTechnique::raster))
                throw std::runtime_error("Wrong automatic shadow technique");
            std::cout << pair.name << ' ' << (pipeline->tracing() ? "rayTraced" : "raster") << '\n';
            return false;
        }
        auto q = quality(pair);
        if (pair.off == cascades)
            q.sunCascades = 0, q.sunDistance = 0;
        if (pair.name == "views-alone")
            q.temporalScale = gpu::TemporalScale::percent67, q.temporalHistory = gpu::TemporalHistory::output;
        else if (pair.name == "views-stock")
            q.temporalScale = gpu::TemporalScale::off, q.screenReflections = false;
        else if (views)
            q.temporalScale = gpu::TemporalScale::native;
        auto& scene = room.scene;
        scene.nodes[room.postNode].visible = pair.has(reflections);
        auto& ball = scene.materials[scene.draws[room.ballNode].material];
        ball.shader = q.shaders.empty() || pair.off == host || pair.off == vertex ||
                              pair.has(cloth) || pair.has(brush) ? -1 : 0;
        ball.parameters = {.3f, 0, 0, glm::half_pi<float>()};
        ball.displacement = pair.has(vertex) && pair.off != vertex ? .3f : 0;
        if (!pair.has(vertex))
            ball.parameters = {};
        if (pair.has(behind) && pair.off != behind) // Clear water in the shape of the ball.
            ball.shader = int(q.shaders.size()) - 1, ball.parameters = {9, 0, 0, 0};
        ball.lobes = {};
        ball.roughness = pair.has(brush) ? .4f : .6f;
        ball.metallic = pair.has(brush) ? .95f : 0;
        if (pair.has(cloth)) {
            ball.lobes.sheenColour = {1, .1f, 1};
            ball.lobes.sheenRoughness = .65f;
        }
        if (pair.has(brush))
            ball.lobes.anisotropy = .92f;
        // The unused remote plane becomes a downward emitter above the crease.
        // Leave it in both views. Only the diffuse setting changes in its off control.
        if (pair.has(diffuse)) {
            auto& far = scene.nodes[room.farNode];
            far.local = glm::scale(glm::rotate(roomcheck::Room::at({0, 2.8f, -1.6f}), glm::half_pi<float>(),
                                               glm::vec3(1, 0, 0)), glm::vec3(.055f, .08f, 1));
            scene.draws[room.farNode].material = emitter;
        } else {
            scene.nodes[room.farNode].local = roomcheck::Room::at({-30, 15, -22});
            scene.draws[room.farNode].material = scene.draws[room.floorNode].material;
        }
        scene.updateWorld();
        auto& pane = scene.materials[scene.draws[room.boxNode].material];
        pane.lobes = {};
        if (pair.has(lobes)) {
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
        if (!again)
            pipeline = std::make_unique<gpu::Pipeline>(scene, config, q);
        if (layered && !again) {
            render::TerrainLayers layers;
            layers.layers.push_back({{.name = "Grass", .base = {.08f, .45f, .1f, 1}, .roughness = 1}, 2});
            (void)pipeline->setTerrainLayers(room.groundMaterial, layers, *room.ground);
        }
        if (q.indirectSurfaces && !again) {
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
        if (pair.has(diffuse) && pair.off != diffuse && pair.mode != roomcheck::Mode::off) {
            fx.diffuseLight = pair.mode;
            fx.indirect = 1;
        }
        // A flame between the crease and the camera, half a second old in the last frame.
        const gpu::VolumeSource burner{.a = {-.65f, .15f, -1.5f}, .b = {-.35f, .15f, -1.5f}, .radius = .12f};
        const unsigned lit = 0;
        gpu::Volume burning{.lower = {-.9f, 0, -1.9f}, .upper = {-.1f, 1.2f, -1.1f}, .sources = std::span(&burner, 1),
                                  .lamps = std::span(&lit, 1), .lampScale = 12};
        for (unsigned k = 0; k < 8; ++k) {
            burning.reset = k == 0;
            if (q.volumes)
                pipeline->setVolumes(std::span(&burning, pair.off == fire ? 0 : 1), 1. / 15);
            if (views)
                selectViews(pair, q, k);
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
            if (!q.shadowPages && !q.sunCascades && k == 1) {
                // A quality row may name a page size although no row casts a sun shadow from pages.
                pipeline->selectRaster(pipeline->rasterProfile(), 0, 0, 512);
                try {
                    pipeline->selectRaster(pipeline->rasterProfile(), 0, 0, 300);
                    throw std::runtime_error("A page side of 300 was accepted");
                } catch (const std::invalid_argument&) {
                }
            }
            if (q.lobes && pair.has(cascades) && (k == 4 || k == 6)) {
                pane.lobes.specularMap = k == 4 ? scalar : -1;
                (void)pipeline->edit({});
            }
            // Exercise plain, lobed and restored materials without re-creating the pipeline.
            fx.disableLobes = q.lobes && (pair.off == lobes || pair.off == cloth || pair.off == brush ||
                                          (k >= 2 && k < 4));
            if (q.lobes && (k == 2 || k == 4))
                pipeline->reset();
            const auto transform = glm::translate(glm::mat4(1), glm::vec3(pair.off == pose ? 0.f : -.03f * k, 0, 0));
            if (!skin->setPalette(0, std::span(&transform, 1)))
                throw std::runtime_error("Palette rejected");
            render::ViewInput view{.camera = occlusion::lens(occlusion::crease, 0), .width = occlusion::width,
                                   .height = occlusion::height, .time = float(k) / 60,
                                   .sampling = render::Sampling::temporal, .cut = again && k == 0};
#ifdef KIT_CHECK_TEMPORAL_EFFECTS
            if (q.temporalScale != gpu::TemporalScale::off)
                view.cut = view.cut || k == 4;
#endif
            pipeline->draw(view, {}, fx);
            const auto gas = pipeline->volumeState();
            waits = k == 0 && (gas.waiting || gas.hazeWaiting);
            if (waits)
                return true;
            if (views)
                requireViews(pair, view);
            if (const auto state = pipeline->volumeState(); q.volumes && (state.technique != gpu::VolumeTechnique::full ||
                                                                         state.drawn != (pair.off == fire ? 0 : 1)))
                throw std::runtime_error("The fire of " + pair.name + " did not draw");
#ifdef KIT_CHECK_TEMPORAL_EFFECTS
            if (q.temporalScale != gpu::TemporalScale::off)
                requireTemporal(*pipeline, view, pair.name, k == 0);
#endif
            if (pair.has(diffuse)) {
                const auto active = pipeline->diffuseLight();
                const auto expected = fx.diffuseLight == roomcheck::Mode::off ? gpu::DiffuseTechnique::off
                                    : fx.diffuseLight == roomcheck::Mode::probes ? gpu::DiffuseTechnique::probes
                                                                                 : gpu::DiffuseTechnique::surface;
                if (active != expected && !(fx.diffuseLight == roomcheck::Mode::enhanced &&
                                            active == gpu::DiffuseTechnique::rayTraced))
                    throw std::runtime_error("Unexpected diffuse technique in " + pair.name);
            }
        }
        if (pair.name.starts_with("diffuse-mode-"))
            std::cout << pair.name << ' ' << roomcheck::active(*pipeline) << '\n';
        return false;
    }
};
} // namespace optioncheck
