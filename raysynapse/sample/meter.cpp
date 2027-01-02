// Offscreen instrument for the optional photometric profile. No game resources.
#include "light-sweep.hpp"
#include <raysynapse/assets/pack.hpp>
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/materials/environment.hpp>
#include <raysynapse/materials/library.hpp>
#ifdef RAYSYNAPSE_CHECK_SNAPSHOT
#include <raysynapse/materials/io.hpp>
#endif
#include <raysynapse/render/atmosphere.hpp>
#include <chrono>
#include <fstream>
#ifdef RAYSYNAPSE_CHECK_FINISHES
#include "finish-trial.hpp"
#endif
#include <iostream>
#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

namespace {
namespace fs = std::filesystem;
using namespace raysynapse;
using namespace raysynapse::sample::sweep;

// Use odd dimensions for the analytical suite so the central sample lies on the optical axis.
render::Scene receiver() {
    render::Scene scene;
    scene.nodes.push_back({"Receiver"});
    scene.materials.push_back({.name = "Diffuse"});
    for (glm::vec2 p : {glm::vec2(-4, -4), glm::vec2(4, -4), glm::vec2(4, 4), glm::vec2(-4, 4)})
        scene.vertices.push_back({{p, 0}, {0, 0, 1}, p, {1, 0, 0, 1}, glm::vec4(1)});
    scene.indices = {0, 1, 2, 0, 2, 3};
    scene.draws.push_back({0, 0, 0, 6, {-4, -4, 0}, {4, 4, 0}});
    return scene;
}

// The same plane with constant, increasing and decreasing vertex opacity.
// The two ramps meet the 0.5 cutoff at x=0, between the MSAA sites.
render::Scene aperture() {
    auto scene = receiver();
    for (unsigned side : {1u, 2u}) {
        scene.nodes.push_back({side == 1 ? "Right" : "Left"});
        for (unsigned i = 0; i < 4; ++i) {
            auto v = scene.vertices[i];
            v.color.a = (v.position.x > 0) == (side == 1) ? 1.f : 0.f;
            scene.vertices.push_back(v);
        }
        for (unsigned i = 0; i < 6; ++i)
            scene.indices.push_back(4 * side + scene.indices[i]);
        scene.draws.push_back({side, 0, 6 * side, 6, {-4, -4, 0}, {4, 4, 0}});
    }
    return scene;
}

// Analytical aperture and blocker on a measured planar receiver. Keep this
// diagnostic confined to the instrument, separate from host scene content.
render::Scene occluder() {
    auto scene = receiver();
    scene.nodes.push_back({"Blocker"});
    scene.materials.push_back({.name = "Blocker", .base = {.08f, .18f, .34f, 1}, .doubleSided = true});
    for (glm::vec2 p :
         {glm::vec2(-.32f, -.41f), glm::vec2(.32f, -.41f), glm::vec2(.32f, .41f), glm::vec2(-.32f, .41f)})
        scene.vertices.push_back({{p, 0}, {0, 0, 1}, p, {1, 0, 0, 1}, glm::vec4(1)});
    scene.indices.insert(scene.indices.end(), {4, 5, 6, 4, 6, 7});
    scene.draws.push_back({1, 1, 6, 6, {-.32f, -.41f, 0}, {.32f, .41f, 0}});
    return scene;
}

materials::Environment readAtlas(const fs::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input || input.tellg() < 16 || input.tellg() > 32 * 1024 * 1024)
        throw std::runtime_error("Invalid environment file");
    std::vector<std::byte> bytes(static_cast<size_t>(input.tellg()));
    if (!input.seekg(0).read(reinterpret_cast<char*>(bytes.data()), bytes.size()))
        throw std::runtime_error("Truncated environment file");
    return materials::decodeEnvironment(bytes);
}

render::atmosphere::Atlas readSky(const fs::path& path) {
    render::atmosphere::Atlas data{512, 256, {}};
    data.rgba16f.resize(4 * data.width * data.height);
    const auto size = data.rgba16f.size() * sizeof(uint16_t);
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input || input.tellg() != std::streamoff(size) ||
        !input.seekg(0).read(reinterpret_cast<char*>(data.rgba16f.data()), size))
        throw std::invalid_argument("Invalid sky atlas");
    render::atmosphere::validate(data);
    return data;
}

// Material bindings are immutable on the device. Exercise a fresh host's
// original, split and restored states before creating its first pipeline.
void prepareSnapshot(materials::Policy& policy, const fs::path& path) {
    if (path == "-")
        return;
#ifdef RAYSYNAPSE_CHECK_SNAPSHOT
    const auto& scene = policy.scene();
    if (path == "author") {
        const auto target = std::ranges::find_if(scene.draws, [&](auto& draw) {
            const auto& m = scene.materials.at(draw.material);
            return m.normal >= 0 && m.orm >= 0;
        });
        if (target == scene.draws.end() || target == scene.draws.begin())
            throw std::invalid_argument("Need a secondary mapped draw");
        const auto i = size_t(target - scene.draws.begin());
        const auto s = policy.read(target->material);
        policy.instantiate(0, "Calibrated",
                           {.roughness = .173f,
                            .coat = .8f,
                            .anisotropy = .61f,
                            .rotation = .4f,
                            .doubleSided = true,
                            .normal = s.normal,
                            .orm = s.orm});
        policy.instantiate(i, "Matte", {.normal = ""});
        policy.instantiate(i, "Satin", {.roughness = .38f, .anisotropy = .5f, .rotation = .8f});
        return;
    }
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input || input.tellg() <= 0 || input.tellg() > std::streamoff(materials::MAX_BYTES))
        throw std::invalid_argument("Invalid material snapshot length");
    std::string text(size_t(input.tellg()), '\0');
    if (!input.seekg(0).read(text.data(), text.size()))
        throw std::invalid_argument("Truncated material snapshot");
    std::vector<std::string> ids;
    for (const auto& draw : scene.draws)
        ids.push_back(scene.nodes.at(draw.node).name);
    materials::restoreSnapshot(policy, text, {"finish", "turntable"}, ids);
#else
    (void)policy;
    throw std::invalid_argument("Material restart probes require RAYSYNAPSE_MATERIAL_JSON");
#endif
}

struct Step {
    unsigned shot, tick, channel, count, pattern, method;
};

class Meter {
    unsigned width, height;
    render::Scene scene;
    materials::Policy materials;
    std::vector<raysynapse::materials::Surface> original;
    bool physical;
    bool standard;
    bool filter;
    bool joint;
    bool blocker;
    bool maskRamp;
    unsigned pages;
    unsigned depth;
    bool atmospheric;
    bool changed = false;
#ifdef RAYSYNAPSE_CHECK_FINISHES
    std::unique_ptr<raysynapse::sample::FinishTrial> authoring;
#endif

  public:
    std::unique_ptr<gpu::Pipeline> pipe;

    Meter(const fs::path& dir, unsigned w, unsigned h, const fs::path& pack, const fs::path& atlas, bool dxr,
          bool legacy, bool timing, unsigned samples, unsigned filtering, unsigned pageCount,
          unsigned depthMode, const fs::path& sky, const fs::path& snapshot)
        : width(w), height(h),
          scene(pack == "-"          ? receiver()
                : pack == "aperture" ? aperture()
                : pack == "blocker"  ? occluder()
                                     : assets::loadScene(pack, {.validateSurface = true})),
          materials(scene), physical(!legacy), standard(pack == "-"), filter((filtering & 1u) != 0),
          joint((filtering & 8u) != 0), blocker(pack == "blocker"), maskRamp(pack == "aperture"),
          pages(pageCount), depth(depthMode), atmospheric(sky != "-") {
        if (filtering > 31)
            throw std::invalid_argument("Invalid filtering flags");
        if (depth > 2)
            throw std::invalid_argument("Invalid depth control");
        if (!width || !height || width > 8192 || height > 8192)
            throw std::invalid_argument("Invalid meter dimensions");
        prepareSnapshot(materials, snapshot);
        materials.checkBindings();
        original = raysynapse::materials::resolveSlots(materials, raysynapse::materials::capture(materials));
        raysynapse::materials::Environment env;
        gpu::Quality quality{.shadowResolution = 512,
                             .tracing = dxr ? gpu::Tracing::required : gpu::Tracing::raster,
                             .sceneSamples = samples,
                             .photometric = physical,
                             .reversedDepth = depth == 1,
                             .shadowPages = pageCount,
                             .sampleCutouts = (filtering & 2u) != 0,
                             .jointFiltering = (filtering & 4u) != 0};
        quality.differentialMotion = (filtering & 16u) != 0;
        render::atmosphere::Atlas air;
        if (atmospheric) {
            air = readSky(sky);
            quality.atmosphere = &air;
        }
        if (atlas != "-") {
            env = readAtlas(atlas);
            quality.environment = &env;
        }
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
        quality.benchmark = timing;
#endif
        pipe = std::make_unique<gpu::Pipeline>(scene, gpu::Config{width, height, dir / "shaders"}, quality);
    }

    void draw(Step step) {
        const auto [shot, tick, channel, count, pattern, method] = step;
        if ((maskRamp && shot < 76) || shot > 88 || tick >= 360 || channel > 2 || method > 3 || pattern > 2 ||
            count > render::lights::MAX_LIGHTS)
            throw std::invalid_argument("Unknown frame parameters");
        render::ViewInput view{camera(tick, float(width) / height), width, height, tick / 60.f};
        gpu::Lighting light{.clear = {.012f, .013f, .019f, 1},
                            .ambient = glm::vec3(0),
                            .direction = {0, 0, 1},
                            .radiance = glm::vec3(0)};
        gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
        effects.channel = channel;
        effects.filterNormals = filter;
        effects.jointFiltering = joint;
        std::vector<Light> sources;
        if (changed) {
            materials.apply(original, false);
            changed = false;
        }
        auto finish = original.front();
        render::shadows::Options pool;
        if (blocker) {
            auto& panel = scene.nodes.at(1);
            panel.world = glm::mat4(1);
            panel.world[3] = {(shot == 31 || shot == 35) ? 2.45f
                              : shot == 32               ? 1.4f * wave(tick)
                                                         : .42f,
                              0, .6f, 1};
            panel.visible = shot != 33;
            scene.nodes[0].visible = true;
            scene.nodes[0].world = glm::mat4(1);
        }
        if (shot == 87 || shot == 88) {
            // Orthographic control. The 45-degree shadow of a 64 cm panel at
            // z=.6 lands on the floor at x=-.6, past the tight caster volume.
            if (!blocker || count > 2)
                throw std::invalid_argument("Use the blocker and select shadow, clear or empty");
            view.camera = camera(0, float(width) / height);
            auto& panel = scene.nodes.at(1);
            panel.visible = count != 2;
            panel.world[3] = {pattern == 2 ? .18f * wave(tick) : 0.f, 0, .6f, 1};
            const bool bounce = shot == 88;
            effects.center = {0, 0, .6f};
            effects.extent = bounce || pattern == 1 ? 2.f : .55f;
            effects.preciseShadowDepth = (method & 1u) != 0;
            effects.extendSunReceivers = (method & 2u) != 0;
            effects.shadows = !bounce && count == 0;
            effects.penumbra = 0;
            light.direction = {1, 0, 1};
            light.radiance = glm::vec3(bounce ? 0.f : 4.f);
            if (bounce) {
                // Tilt the emitting side towards the floor. A lost sign on
                // the normal or a bad depth reconstruction changes the footprint.
                panel.world[0] = {-.6f, 0, -.8f, 0};
                panel.world[2] = {.8f, 0, -.6f, 0};
                light.direction = {1, 0, .25f};
                auto emitter = original.at(1);
                emitter.emissive = {6, 3, 1};
                materials.apply(1, emitter, false);
                changed = true;
                effects.indirect = count == 0 ? 1.f : 0.f;
                effects.samples = 64;
                effects.bounceRadius = 1.5f;
            }
        } else if (shot == 85 || shot == 86) {
            // An off-camera edge halfway from the receiver to the lamp separates
            // the four covered sites. Both the mask and the caster can change.
            // The last two edges lie exactly on a texel boundary of the
            // 248-texel interior at Z = 4 m. Test bilinear filtering separately.
            const float edge = 36.f * 8.f * std::tan(.0005f) / 248.f;
            const std::array edges{-.0008f, -.0004f, -.0001f, .0001f, .0004f, .0008f, -edge, edge};
            if (!blocker || tick >= edges.size() || pattern > 1 || (count != 0 && count != 32) ||
                (!pages && !pipe->tracing()))
                throw std::invalid_argument("Expected the shadow aperture with pages or ray queries");
            view.camera = camera(0, float(width) / height);
            const float shift = float(count);
            view.camera.eye.x += shift;
            scene.nodes[0].world[3].x = shift;
            scene.nodes[1].visible = channel != 0;
            scene.nodes[1].world[3] = {shift + .32f + edges[tick], 0, 4, 1};
            auto panel = original.at(1);
            panel.alpha = finish.alpha = raysynapse::materials::Alpha::mask;
            panel.cutoff = finish.cutoff = .5f;
            panel.base.a = channel == 2 ? .25f : .75f;
            materials.apply(1, panel, false);
            changed = true;
            light.clear = {0, 0, 0, 1};
            effects.measurement = gpu::Measurement::exposed;
            effects.shadows = true;
            effects.penumbra = 0;
            effects.traceLocalShadows = pipe->tracing();
            sources.push_back({.position = {shift, 0, 8},
                               .range = pattern ? 10.f : 0.f,
                               .intensity = glm::vec3(6400),
                               .outer = .0005f});
            pool.lights = {0};
            pool.divisions = pages >= 5 ? 2 : 1;
            pool.cache = shot == 85;
        } else if (shot == 73 || shot == 75) {
            if (!blocker)
                throw std::invalid_argument("Use the blocker pack for spot controls");
            scene.nodes[1].visible = false;
            view.camera = camera(0, float(width) / height);
            // Shot 75 translates the entire shot 73 setup. The light is
            // white, so the green channel can also select negative X.
            const float shift = shot == 75 ? (channel == 1 ? -float(count) : float(count)) : 0.f;
            scene.nodes[0].world[3].x = shift;
            view.camera.eye.x += shift;
            effects.measurement = gpu::Measurement::illuminance;
            const float outer = pattern == 0 ? .0005f : pattern == 1 ? .002f : .025f;
            const float angle = outer * (tick / 10.f);
            sources.push_back({.position = {shift, 0, 8},
                               .intensity = glm::vec3(6400),
                               .direction = {std::sin(angle), 0, -std::cos(angle)},
                               .outer = outer,
                               .inner = pattern == 0 ? 0.f : outer * .4f});
        } else if (shot >= 76 && shot <= 84) {
            if ((!blocker && !maskRamp) || tick % 60 > 32 || tick >= 120)
                throw std::invalid_argument("Invalid sample-frequency spot control");
            // 76-78 encode lux. Repeat as 79-81 through the normal display path.
            const unsigned sheet = (shot - 76) % 3;
            const unsigned active = maskRamp ? sheet : 0;
            for (unsigned i = 0; i < scene.nodes.size(); ++i)
                scene.nodes[i].visible = i == active;
            view.camera = camera(0, float(width) / height);
            const float shift = float(count);
            view.camera.eye.x += shift;
            const float tilt = (channel == 0 ? 0.f : channel == 1 ? 1.f : -1.f) * glm::radians(30.f);
            const float c = std::cos(tilt), s = std::sin(tilt);
            // Put the shared edge through the eye axis. The other edges
            // remain outside the cone for all three analytical apertures.
            const float side = maskRamp || sheet == 0 ? 0.f : sheet == 1 ? 4.f : -4.f;
            auto& receiverWorld = scene.nodes[active].world;
            receiverWorld[0] = {c, 0, -s, 0};
            receiverWorld[2] = {s, 0, c, 0};
            receiverWorld[3] = {shift + side * c, 0, -side * s, 1};
            finish.alpha = raysynapse::materials::Alpha::mask;
            finish.cutoff = .5f;
            changed = true;
            if (shot >= 82) {
                // A short-range lamp reaches one sample on the near side
                // of a cluster boundary. Test another word and a point
                // source that still needs the pixel-centre depth.
                if (channel == 0 || tick > 2 || count != 0)
                    throw std::invalid_argument("Invalid range probe");
                effects.measurement = gpu::Measurement::illuminance;
                if (pattern)
                    sources.resize(32, Light{.position = {0, 0, -10}, .range = .005f});
                const float sign = channel == 1 ? -1.f : 1.f;
                sources.push_back({.position = {sign * .001154797f, sign * .000384932f, .025f},
                                   .range = tick == 0   ? .0246f
                                            : tick == 1 ? .024f
                                                        : .026f,
                                   .intensity = glm::vec3(1),
                                   .outer = .025f});
                if (pattern == 2)
                    sources.push_back({.position = {0, 0, 1}, .intensity = glm::vec3(1)});
            } else {
                if (shot < 79)
                    effects.measurement = gpu::Measurement::illuminance;
                else
                    light.exposure = .0625f;
                const float outer = pattern == 0 ? .0005f : pattern == 1 ? .002f : .025f;
                const float angle = outer * ((float(tick % 60) - 16.f) / 8.f);
                const glm::vec2 axis = tick < 60 ? glm::vec2(1, 0) : glm::vec2(.6f, .8f);
                sources.push_back({.position = {shift, 0, 8},
                                   .intensity = glm::vec3(6400),
                                   .direction = {axis * std::sin(angle), -std::cos(angle)},
                                   .outer = outer,
                                   .inner = pattern == 0 ? 0.f : outer * .4f});
            }
        } else if (shot == 71 || shot == 72) {
            effects.measurement = gpu::Measurement::exposed;
            if (shot == 71)
                light.ambient = glm::vec3(1);
            else
                light.radiance = glm::vec3(1);
        } else if (shot >= 62 && shot <= 70) {
            if (!atmospheric || tick >= 240 || !count || count > 128 || (shot < 69 && !standard))
                throw std::invalid_argument("Sky sweeps need an atmosphere, valid sample count and receiver");
            const auto pose = std::min(tick, 239 - tick);
            const float elevation = glm::radians(-2.f + 17.f * pose / 119.f);
            const auto direction = [](float angle, float azimuth = 0.f) {
                return glm::vec3{std::cos(angle) * std::cos(azimuth), std::sin(angle),
                                 std::cos(angle) * std::sin(azimuth)};
            };
            effects.atmosphereSteps = count;
            effects.seaLevel = -(pattern == 0 ? 0.f : pattern == 1 ? 2000.f : 1.65f);
            light.direction = direction(elevation);
            light.radiance = glm::vec3(1);
            view.camera = {{0, 0, 3}, {0, 0, -1}, glm::radians(65.f), float(width) / height, .01f, 5000.f};
            if (standard)
                scene.nodes[0].visible = shot == 67;
            if (shot < 67) {
                effects.measurement = gpu::Measurement::exposed;
                if (shot == 62) {
                    view.camera.forward = {0, 1, 0};
                    view.camera.up = {0, 0, -1};
                } else if (shot == 63)
                    view.camera.forward = direction(0, glm::radians(10.f));
                else if (shot == 64)
                    view.camera.forward = direction(elevation + glm::radians(7.f));
                else if (shot == 65)
                    view.camera.forward = {-1, 0, 0};
                else
                    view.camera.forward = direction(glm::radians(-30.f), 1.f);
            } else if (shot == 67) {
                light.direction = {0, std::sin(elevation), std::cos(elevation)};
                light.radiance = glm::vec3(1.f / std::cos(elevation));
                effects.measurement = gpu::Measurement::illuminance;
            } else {
                light.radiance = glm::vec3(120000);
                light.exposure = 1.f / 10000;
                view.camera.forward = direction(glm::radians(8.f), .31f);
                if (shot >= 69) {
                    view.camera.forward = glm::normalize(glm::vec3{0, -.15f, -1.f});
                    light.direction = {std::cos(elevation) * .8f, std::sin(elevation),
                                       std::cos(elevation) * .6f};
                    effects.shadows = true;
                    effects.environmentScale = 1.e4f;
                    pool.directional = true;
                    view.sampling = shot == 70 ? render::Sampling::temporal : render::Sampling::single;
                    effects.continuousLighting = true;
                    view.cut = pose == 0;
                }
            }
        } else if (shot < 12) {
            effects.measurement = gpu::Measurement::illuminance;
            Light point{.position = {0, 0, 1}, .intensity = glm::vec3(100)};
            switch (shot) {
            case 0:
            case 1:
            case 2:
                point.position.z = float(1u << shot);
                break;
            case 3:
                point.position = {.8660254038f, 0, .5f};
                break;
            case 4:
                light.radiance = {150000, 90000, 30000};
                break;
            case 5:
                point.intensity = {100, 25, 4};
                break;
            case 6:
                point.outer = .8f;
                point.inner = .4f;
                break;
            case 7:
                point.outer = .8f;
                point.inner = .4f;
                point.direction = {std::sin(.6f), 0, -std::cos(.6f)};
                break;
            case 8:
                point.range = 1;
                break;
            case 9:
                point.range = 2;
                break;
            case 10:
                point.radius = 2;
                break;
            case 11:
                light.pointIntensity = {1, 2, 3};
                light.radiance = {7, 11, 13};
                break;
            }
            if (shot != 4)
                sources.push_back(point);
        } else if (shot <= 15) {
            if (!standard)
                throw std::invalid_argument("Use the plain meter for exposure");
            // Two valid 50k terms exceed FP16 range only after addition.
            finish.emissive = glm::vec3(50000);
            light.ambient = glm::vec3(50000);
            raysynapse::render::photometry::Camera settings{
                .aperture = 16, .seconds = 1. / 256, .compensation = 12. - double(shot)};
            light.exposure = settings.exposure();
            if (shot < 15)
                effects.measurement = gpu::Measurement::exposed;
            else
                light.exposure = .00001f;
            changed = true;
        } else if (shot <= 20) {
            sources = generate(count, Pattern(pattern), tick);
            if (shot == 16)
                effects.measurement = gpu::Measurement::illuminance;
            if (shot == 17)
                effects.measurement = gpu::Measurement::exposed;
            if (shot == 19 || shot == 20) {
                light.direction = {wave(tick), .45f, .85f};
                light.radiance = {4, 3.6f, 3};
                effects.shadows = true;
                effects.traceLocalShadows = pipe->tracing();
                if (shot == 20) {
                    view.sampling = render::Sampling::temporal;
                    effects.continuousLighting = true;
                }
            }
        } else if (shot == 21 || shot == 22) {
            if (!standard)
                throw std::invalid_argument("Use the plain meter for furnace tests");
            finish.metallic = shot == 21 ? 1.f : 0.f;
            finish.roughness = std::max(.072f, (tick % 101) / 100.f);
            view.camera = camera(0, float(width) / height);
            effects.measurement = gpu::Measurement::exposed;
            changed = true;
        } else if ((shot >= 38 && shot <= 42) || shot == 74) {
            if (!blocker)
                throw std::invalid_argument("Use the blocker for alpha diagnostics");
            auto panel = original.at(1);
            panel.alpha = raysynapse::materials::Alpha::blend;
            panel.base.a = .25f;
            scene.nodes[1].world[3] = {0, 0, .6f, 1};
            if (shot == 74) {
                // Both layers occupy the same tile. Range excludes the front
                // group from the rear receiver. The rear group is behind the panel.
                effects.measurement = gpu::Measurement::illuminance;
                view.camera = camera(0, float(width) / height);
                for (unsigned i = 0; i < count; ++i) {
                    const bool front = pattern == 0 || (pattern == 2 && i % 2 == 0);
                    sources.push_back({.position = {0, 0, front ? .85f : .25f},
                                       .range = .5f,
                                       .intensity = glm::vec3(4.f / count)});
                }
            } else if (shot == 42) {
                sources = generate(count, Pattern(pattern), tick);
                effects.measurement = gpu::Measurement::exposed;
            } else {
                // Both the clear and opaque paths must composite in linear light.
                const bool dim = shot < 40;
                scene.nodes[0].visible = (shot & 1) != 0;
                light.exposure = dim ? 16.f : 1.f / 65536.f;
                const float source = dim ? .03125f : 32768.f;
                light.clear = {.125f, .25f, .5f, 1};
                finish.emissive = glm::vec3(.5f * source);
                panel.emissive = glm::vec3(source);
                effects.measurement = gpu::Measurement::exposed;
            }
            materials.apply(1, panel, false);
            changed = true;
        } else if (shot >= 50) {
#ifdef RAYSYNAPSE_CHECK_FINISHES
            if (shot == 50)
                authoring = std::make_unique<raysynapse::sample::FinishTrial>(materials);
            if (!authoring)
                throw std::invalid_argument("Start the authoring control at frame 50");
            authoring->advance(shot);
            light.direction = {wave(tick), .25f, .95f};
            light.radiance = {3, 2.8f, 2.6f};
            light.ambient = {.09f, .1f, .12f};
#else
            throw std::invalid_argument("Enable RAYSYNAPSE_BUILD_EDITOR for the material lifecycle test");
#endif
        } else if (shot >= 46) {
            // Fixed receiver, rotating illuminants. The caller supplies any scene pack.
            const float u = wave(tick), v = wave(tick + 90);
            const float daylight = .5f + .5f * v;
            light.direction = {u, .25f + daylight, v};
            light.radiance = glm::mix(glm::vec3(.08f, .1f, .14f), glm::vec3(9.f, 8.f, 7.f), daylight);
            light.ambient = {.04f, .05f, .06f};
            light.exposure = .5f;
            effects.extent = 2;
            effects.penumbra = shot == 46 ? 0.f : 3.5f;
            effects.shadows = shot != 48;
            effects.traceLocalShadows = pipe->tracing();
            effects.environmentScale = .2f;
            pool.directional = true;
            pool.divisions = 1u << pattern;
            pool.cache = method >= 2;
            pool.allPages = method == 0;
            if (count) {
                const glm::vec3 lamp{-1.2f * v, .8f, 1.65f + .35f * u};
                sources.push_back({lamp, 6, {6, 9, 16}, .04f, -lamp, .95f, .25f});
                pool.lights.push_back(0);
            }
            if (shot == 49) {
                view.sampling = render::Sampling::temporal;
                effects.continuousLighting = true;
            }
        } else if (shot >= 43) {
            sources = generate(count, Pattern(pattern), tick);
            light.exposure = shot == 44 ? .03125f : .125f;
            light.direction = {wave(tick), .25f, .95f};
            light.radiance = {3, 2.8f, 2.6f};
            effects.continuousLighting = true;
            view.sampling = render::Sampling::temporal;
            view.cut = shot == 45;
        } else if (shot >= 26) {
            effects.shadows = shot != 34;
            effects.extent = 3;
            effects.penumbra = shot >= 35 ? 12.f : 0.f;
            effects.traceLocalShadows = pipe->tracing();
            light.direction = {(shot == 31 || shot == 35) ? 3.2f : 1.35f, .25f, 1};
            if (shot != 27 && shot != 28 && shot != 29) {
                light.radiance = {3, 3, 3};
                pool.directional = true;
            }
            if (shot == 27 || shot == 30 || shot == 32 || shot == 34 || shot == 37) {
                light.pointIntensity = {9, 6, 4};
                light.pointPosition = {1.1f, 1, 1.4f};
                pool.point = true;
            }
            if (shot == 28 || shot == 29 || shot == 30 || shot == 32 || shot == 34 || shot == 37) {
                const bool spot = shot == 29 || shot == 30;
                sources.push_back({{1.35f, -.55f, 1.4f},
                                   0,
                                   {3, 6, 12},
                                   .01f,
                                   {-1.35f, .55f, -1.4f},
                                   spot ? .9f : 0.f,
                                   spot ? .32f : 0.f});
                pool.lights.push_back(0);
            }
            pool.cache = method >= 2;
            pool.allPages = method == 0;
            pool.divisions = 1u << pattern;
        } else {
            light.direction = {wave(tick), .25f, .95f};
            light.radiance = {3, 2.8f, 2.6f};
            light.ambient = {.09f, .1f, .12f};
            if (shot == 24) {
                finish.coat = .85f;
                finish.roughness = .22f;
                finish.anisotropy = .65f;
                finish.rotation = std::numbers::pi_v<float> / 2;
                changed = true;
            }
            if (shot == 25)
                view.camera.eye *= 1.f + tick / 45.f;
        }
        if (changed)
            materials.apply(0, finish, false);
        if (physical)
            pipe->setLights(sources, {.method = render::lights::Method(std::min(2u, method)),
                                      .maxPerTile = method == 3 ? 4u : render::lights::MAX_LIGHTS});
        else if (!sources.empty() || effects.measurement != gpu::Measurement::none)
            throw std::invalid_argument("Incompatible legacy frame");
        if (pages)
            pipe->setShadowPages(pool);
        if (depth == 2)
            view.camera.nearClip = .1f;
        pipe->draw(view, light, effects, materials);
    }
};
} // namespace

#ifdef __EMSCRIPTEN__
namespace {
std::unique_ptr<Meter> instrument;
}
extern "C" EMSCRIPTEN_KEEPALIVE int prepareMeter(unsigned width, unsigned height, int pack, int atlas,
                                                 int legacy, unsigned samples, int filter, unsigned pages,
                                                 unsigned depth, int sky, int snapshot) try {
    instrument = std::make_unique<Meter>("/", width, height,
                                         pack == 3   ? "aperture"
                                         : pack == 2 ? "blocker"
                                         : pack      ? "/object.pack"
                                                     : "-",
                                         atlas ? "/studio.ibl" : "-", false, legacy, false, samples, filter,
                                         pages, depth, sky ? "/studio.sky" : "-",
                                         snapshot == 2 ? "author"
                                         : snapshot    ? "/finish.json"
                                                       : "-");
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE int drawMeter(unsigned shot, unsigned tick, unsigned channel, unsigned count,
                                              unsigned pattern, unsigned method) try {
    if (!instrument)
        return 0;
    instrument->draw({shot, tick, channel, count, pattern, method});
    return 1;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 0;
}
extern "C" EMSCRIPTEN_KEEPALIVE unsigned meterPages(unsigned index) {
    const auto stats = instrument->pipe->shadowStats();
    return std::array{stats.hits, stats.updates, stats.draws, stats.fallbacks, stats.evictions}.at(index);
}
extern "C" EMSCRIPTEN_KEEPALIVE unsigned meterOverflow() {
    return instrument ? instrument->pipe->lightStats().overflow : 0;
}
#else
int main(int argc, char** argv) try {
    const bool captureLast = argc == 15 && std::string_view(argv[14]) == "--capture-last";
    if (argc < 12 || argc > (captureLast ? 15 : 14))
        throw std::invalid_argument(
#ifdef RAYSYNAPSE_VULKAN
            "meter OUT vulkan-raster|vulkan-ray|vulkan-legacy capture|timing W H PACK|blocker|aperture|- IBL|- SAMPLES "
#else
            "meter OUT raster|dxr|legacy capture|timing W H PACK|blocker|aperture|- IBL|- SAMPLES "
#endif
            "FILTER PAGES DEPTH [SKY|- [FINISH|author|- [--capture-last]]]");
    const fs::path out(argv[1]);
    const std::string_view api(argv[2]), mode(argv[3]);
    const bool timing = mode == "timing";
    if (captureLast && !timing)
        throw std::invalid_argument("Final-frame verification requires timing mode");
#ifdef RAYSYNAPSE_VULKAN
    const bool rays = api == "vulkan-ray", legacy = api == "vulkan-legacy";
    if (!rays && !legacy && api != "vulkan-raster")
        throw std::invalid_argument("Use vulkan-raster, vulkan-ray or vulkan-legacy with the Vulkan meter");
#else
    const bool rays = api == "dxr", legacy = api == "legacy";
    if (!rays && !legacy && api != "raster")
        throw std::invalid_argument("Use raster, dxr or legacy with the D3D12 meter");
#endif
    if (!timing && mode != "capture")
        throw std::invalid_argument("Unknown meter mode");
    using Clock = std::chrono::steady_clock;
    using Ms = std::chrono::duration<double, std::milli>;
    std::vector<Step> frames;
    Step step;
    while ((std::cin >> std::ws) && !std::cin.eof()) {
        if (!(std::cin >> step.shot >> step.tick >> step.channel >> step.count >> step.pattern >>
              step.method) ||
            frames.size() >= 4096)
            throw std::invalid_argument("Expected six integers per frame");
        frames.push_back(step);
    }
    if (frames.empty() || !fs::create_directories(out))
        throw std::invalid_argument("Need frames and a fresh output directory");
    const auto start = Clock::now();
    Meter lab(fs::absolute(argv[0]).parent_path(), std::stoul(argv[4]), std::stoul(argv[5]), argv[6], argv[7],
              rays, legacy, timing, std::stoul(argv[8]), std::stoul(argv[9]),
              std::stoul(argv[10]), std::stoul(argv[11]), argc >= 13 ? argv[12] : "-",
              argc >= 14 ? argv[13] : "-");
    const auto init = Ms(Clock::now() - start).count();
    if (lab.pipe->tracing() != rays)
        throw std::runtime_error("Meter did not activate the requested tracing mode");
#ifdef RAYSYNAPSE_VULKAN
    std::cout << "Backend Vulkan\nTechnique " << api << '\n';
#endif
    std::cout << "Adapter " << lab.pipe->adapter() << "\nTracing " << lab.pipe->tracing() << "\nSetup "
              << init << '\n';
    std::ofstream csv(out / "frames.csv");
    csv << "frame,overflow,bytes,cpuMs,wallMs,lightMs,sceneMs,resolveMs,gpuMs,videoBytes,hits,updates,draws,"
           "fallbacks,evictions\n";
    for (size_t i = 0; i < frames.size(); ++i) {
        const auto begin = Clock::now();
        lab.draw(frames[i]);
        const auto submitted = Clock::now();
        if (timing)
            lab.pipe->benchmarkWait();
        else
            lab.pipe->capture(out / (std::to_string(i) + ".png"));
        const auto end = Clock::now();
        const auto s = timing ? lab.pipe->benchmarkSample() : gpu::BenchmarkSample{};
        const auto stats = lab.pipe->lightStats();
        const auto pages = lab.pipe->shadowStats();
        csv << i << ',' << stats.overflow << ',' << stats.bytes << ',' << Ms(submitted - begin).count() << ','
            << Ms(end - begin).count() << ',' << s.lightMs << ',' << s.sceneMs << ',' << s.resolveMs << ','
            << s.gpuMs << ',' << s.videoBytes << ',' << pages.hits << ',' << pages.updates << ','
            << pages.draws << ',' << pages.fallbacks << ',' << pages.evictions << '\n';
    }
    // The disabled and enabled preflight runs are discarded in full. Read
    // only after the same submission, wait and query path used for timing.
    if (captureLast)
        lab.pipe->capture(out / "last.png");
    if (!csv.flush())
        throw std::runtime_error("Failed to write measurement results");
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
#endif
