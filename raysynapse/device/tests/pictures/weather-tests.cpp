// SPDX-License-Identifier: MIT
// A roof shelters one half of a matte floor without casting a sun shadow.
// A fixed precipitation clock lets a cut repeat the same streaks.
#include "../../../materials/environment.hpp"
#include "../../../render/terrain-layers.hpp"
#include "../../../render/terrain.hpp"
#include "../../../render/weather-sky.hpp"
#include "test-sky.hpp"
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace {
using raysynapse::render::SkyTier;
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;

raysynapse::render::Scene shelteredFloor() {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "floor", .base = {.23f, .23f, .23f, 1}, .roughness = .78f},
                       {.name = "roof", .base = {.1f, .04f, .015f, 1}, .doubleSided = true}};
    scene.nodes[0].local = glm::mat4({6, 0, 0, 0}, {0, 0, -4, 0}, {0, 1, 0, 0}, {0, -1, -2, 1});
    scene.nodes[1].local = glm::mat4({2.5f, 0, 0, 0}, {0, 0, -3, 0}, {0, 1, 0, 0}, {-2.5f, 2, -1, 1});
    scene.updateWorld();
    return scene;
}

void check(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = shelteredFloor();
    auto& roof = scene.nodes[1].local;
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .reversedDepth = samples == 4,
                            .shadowPages = samples == 4 ? 1u : 0u,
                            .pageSize = 256,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .weather = true,
                            .outputPass = true,
                            .sunCache = false});
    if (samples == 4)
        pipeline.setSunCascades(1, 8);
    auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {.003f, .01f, .026f, 1},
                              .ambient = glm::vec3(.25f),
                              .direction = {.45f, 1, .2f},
                              .radiance = glm::vec3(2)};
    gpu::Effects effects{.extent = 8, .indirect = 0, .reflections = 0, .shadows = false};
    const auto prefix = "weather-" + std::to_string(samples) + "-";
    const auto capture = [&](const char* name) { pipeline.capture(output / (prefix + name + ".png")); };
    const auto draw = [&](const char* name) {
        scene.updateWorld();
        pipeline.draw(view, light, effects);
        const auto& state = pipeline.weatherState();
        const bool falls = effects.weather.precipitation > 0;
        const bool drops = falls && effects.weatherLook.detail > 0 && !view.camera.orthographic();
        if (state.sheltered != (drops || effects.groundWater.any()) || (state.drops > 0) != drops ||
            state.reason.empty() != (!falls || drops) || (state.sheltered && !state.bytes) ||
            (falls && (effects.weather.temperature < 0 ? state.numbers.snow <= 0 : state.numbers.rain <= 0)))
            throw std::runtime_error("Incorrect weather state for " + prefix + name + " " + state.reason);
        capture(name);
    };
    std::printf("Weather %ux on %s\n", samples, pipeline.adapter().c_str());
    draw("dry");
    effects.groundWater.wetness = 1;
    draw("wet");
    effects.weather.temperature = -5;
    effects.groundWater = {.snowWater = 20};
    draw("covered");
    // The shelter map intentionally omits moving roofs until they have
    // stopped for six successive observations, made every eighth view.
    const auto settle = [&](float x, const char* name) {
        roof[3].x = x;
        scene.updateWorld();
        using Plan = gpu::detail::ShelterPlan;
        for (unsigned i = 0; i < Plan::every * (Plan::settle + 1); ++i)
            pipeline.draw(view, light, effects);
        draw(name);
    };
    settle(2.5f, "moved");
    settle(-2.5f, "restored");
    effects.groundWater = {};
    effects.weather = {.fog = .16f, .fogTop = 8, .fogFalloff = 1};
    draw("mist");
    effects.weather = {.dust = .15f, .dustColor = {1, .4f, .08f}};
    draw("dust");

    effects.weather = {.precipitation = 18, .gustiness = 0, .seconds = 2};
    effects.weatherLook.detail = 0;
    draw("air");
    effects.weatherLook = {.brightness = 2, .detail = .5f};
    view.cut = true;
    draw("rain");
    std::printf("Rain %u drops, %llu bytes\n", pipeline.weatherState().drops,
                static_cast<unsigned long long>(pipeline.weatherState().bytes));
    view.cut = false;
    effects.weather.seconds += .0625;
    draw("tick");
    effects.weatherLook.detail = 2;
    try {
        pipeline.draw(view, light, effects);
        throw std::runtime_error("Invalid weather detail was accepted");
    } catch (const std::invalid_argument&) {
        capture("rejected");
    }
    effects.weatherLook.detail = .5f;
    effects.weather.seconds = 2;
    view.cut = true;
    draw("replay");
    effects.weather = {.temperature = -5, .precipitation = 4, .gustiness = 0, .seconds = 2};
    draw("flakes");
    view.camera.orthoHeight = 4;
    if (samples == 1) {
        draw("parallel");
    } else {
        // A reversed photometric camera cannot be orthographic. Retain the last frame.
        try {
            pipeline.draw(view, light, effects);
            throw std::runtime_error("Reversed orthographic weather was accepted");
        } catch (const std::invalid_argument& error) {
            if (std::string_view(error.what()).find("orthographic") == std::string_view::npos)
                throw;
            capture("parallel-rejected");
        }
    }
    view = gpu::test::camera(config);
    pipeline.resize(307, 209);
    view.width = 307;
    view.height = 209;
    view.camera.aspect = float(view.width) / float(view.height);
    draw("resized");
    pipeline.resize(config.width, config.height);
    view = gpu::test::camera(config);
    effects.weather = {};
    effects.weatherLook = {};
    draw("clear");
    // Water on the ground alone, without rain.
    effects.groundWater = {.wetness = 1, .puddles = .8f};
    draw("water-on");
    const auto wet = pipeline.weatherState().sheltered;
    effects.groundWater = {};
    draw("water-off");
    const auto dry = pipeline.weatherState().sheltered;
    effects.groundWater = {.wetness = 1, .puddles = .8f};
    draw("water-again");
    if (!wet || dry || !pipeline.weatherState().sheltered)
        throw std::runtime_error("The ground did not turn wet, dry and wet");
    std::printf("State water on %swater-on, off %swater-off, again %swater-again: shelter map read %d, %d, %d\n",
                prefix.c_str(), prefix.c_str(), prefix.c_str(), wet, dry, pipeline.weatherState().sheltered);
    // The moment of "rain" with the roof over the other half.
    effects.groundWater = {};
    effects.weather = {.precipitation = 18, .gustiness = 0, .seconds = 2};
    effects.weatherLook = {.brightness = 2, .detail = .5f};
    view.cut = true;
    settle(2.5f, "rain-moved");
}

// Ground of four layers that differ only in their Material::wetting, seen from above. Beside it lies a surface whose shader
// sets how it takes water and its height.
void layers(const gpu::Config& config, const fs::path& output) {
    using raysynapse::render::Wetting;
    const auto plane = [](float x) { return glm::mat4({1, 0, 0, 0}, {0, 0, -1.4f, 0}, {0, 1, 0, 0}, {x, 0, 0, 1}); };
    auto scene = gpu::test::receiverAndBlocker();
    const raysynapse::render::Material grey{.base = {.4f, .4f, .4f, 1}, .roughness = .55f};
    scene.materials = {grey, grey};
    for (int i = 0; i < 2; ++i) {
        scene.materials[i].shader = i;
        scene.nodes[i].local = plane(i ? 1.f : -1.f);
    }
    scene.updateWorld();
    // Each layer alone covers a quarter metre, and a quarter metre later the next one does.
    std::vector<float> metres(9 * 2);
    std::vector<std::uint8_t> weights(9 * 2 * 4);
    for (std::size_t i = 0; i < metres.size(); ++i)
        weights[4 * i + std::min<std::size_t>(i % 9 / 2, 3)] = 255;
    const raysynapse::render::Terrain ground(
        {.columns = 9, .rows = 2, .spacing = .25f, .origin = {-2, 0, -1}, .metres = metres, .weights = weights});
    raysynapse::render::TerrainLayers stated, unstated;
    for (const auto wetting : {Wetting::automatic, Wetting::sealed, Wetting::porous, Wetting::foliage}) {
        unstated.layers.push_back({grey});
        stated.layers.push_back({grey});
        stated.layers.back().material.wetting = wetting;
    }
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .weather = true,
                            .shaders = {gpu::terrainLayersShader, "wetting"},
                            .outputPass = true,
                            .sunCache = false});
    pipeline.setTerrainLayers(0, stated, ground);
    auto view = gpu::test::camera(config);
    view.camera.eye = {0, 3, 0};
    view.camera.forward = {0, -1, 0};
    view.camera.up = {0, 0, -1};
    view.camera.orthoHeight = 8.f / 3;
    const glm::vec3 low{0, 1, 1.2f}; // No water on level ground reflects it into the camera.
    gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(.08f), .direction = low, .radiance = glm::vec3(3)};
    gpu::Effects effects{.extent = 8, .indirect = 0, .reflections = 0, .shadows = false};
    const auto draw = [&](const char* name) {
        pipeline.draw(view, light, effects);
        if (pipeline.weatherState().sheltered != effects.groundWater.any())
            throw std::runtime_error(std::string("Incorrect weather state for weather-layers-") + name);
        pipeline.capture(output / (std::string("weather-layers-") + name + ".png"));
    };
    std::printf("Layers in the rain on %s\n", pipeline.adapter().c_str());
    draw("dry");
    effects.groundWater.wetness = 1;
    draw("wet");
    light.direction = {0, 1, 0}; // All water on level ground does, because the rays of this camera are parallel.
    draw("shine");
    light.direction = low;
    pipeline.setTerrainLayers(0, unstated, ground);
    draw("unstated");
    effects.groundWater = {};
    draw("drained");
    effects.weather.temperature = -5;
    effects.groundWater.snowWater = .9f;
    scene.materials[1].base = {.05f, .05f, .05f, 1};
    draw("low");
    scene.materials[1].parameters.x = 1;
    draw("high");
}

// Rain in the window beside a target with heavier rain or with mist. The two
// share the drops and the air, and no graphics API has to finish one before the
// other. The window must look as it does alone, whichever of them comes first.
void pair(const gpu::Config& config, const fs::path& output) {
    auto scene = shelteredFloor();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .weather = true,
                            .outputPass = true,
                            .sunCache = false});
    const gpu::RenderTarget target{config.width, config.height};
    pipeline.setTargets({&target, 1});
    auto window = gpu::test::camera(config), other = window;
    other.camera.eye = {1.5f, .4f, 2};
    const auto home = window.camera.eye.x, beyond = other.camera.eye.x;
    const gpu::Lighting light{.clear = {.003f, .01f, .026f, 1},
                              .ambient = glm::vec3(.25f),
                              .direction = {.45f, 1, .2f},
                              .radiance = glm::vec3(2)};
    gpu::Effects rain{.extent = 8, .indirect = 0, .reflections = 0, .shadows = false};
    auto mist = rain;
    mist.weather = {.fog = .16f, .fogTop = 8, .fogFalloff = 1};
    rain.weather = {.precipitation = 18, .gustiness = 0, .seconds = 2};
    rain.weatherLook = {.brightness = 2, .detail = .5f};
    auto storm = rain;
    // The air of a pipeline has one wind, and the pipeline adds it up from view to view. This one has a time and a wind of its
    // own, so it brings its own drift. Otherwise it would carry the drops of the window along.
    storm.weather = {.precipitation = 40, .wind = {4, 0}, .seconds = 7, .drift = {28, 0}, .carried = true};
    storm.groundWater = {.wetness = 1};
    auto dropless = rain;
    dropless.weatherLook.detail = 0;
    enum class Order { alone, last, first };
    const auto draw = [&](const char* name, const gpu::Effects& shown, Order order) {
        const auto check = [&](const gpu::Effects& now) {
            const auto& state = pipeline.weatherState();
            const bool falls = now.weather.precipitation > 0 && now.weatherLook.detail > 0;
            if ((state.drops > 0) != falls || state.sheltered != (falls || now.groundWater.any()))
                throw std::runtime_error(std::string("Incorrect weather state for weather-pair-") + name);
        };
        for (unsigned i = 0; i < 16; ++i) {
            // Both eyes go away and come back. So each view draws its map of
            // shelter again, one of them right after the other.
            const float away = i / 2 % 2 ? 0.f : 20.f;
            window.camera.eye.x = home + away, other.camera.eye.x = beyond + away;
            const auto& beside = i % 2 ? storm : mist;
            const auto drawTarget = [&] { pipeline.renderTo(0, other, light, beside), check(beside); };
            if (order == Order::last)
                drawTarget();
            pipeline.draw(window, light, shown), check(shown);
            if (order == Order::first)
                drawTarget();
        }
        pipeline.capture(output / (std::string("weather-pair-") + name + ".png"));
    };
    std::printf("Rain in two views on %s\n", pipeline.adapter().c_str());
    draw("alone", rain, Order::alone);
    draw("last", rain, Order::last);
    draw("first", rain, Order::first);
    draw("dropless", dropless, Order::last);
}

// Mist that takes all its light from the picture of the sky, without a grid for fog or smoke. The camera changes its samples
// in between. Each count has to look the same whether the pipeline starts with it or comes to it later.
void mistUnderPicture(const gpu::Config& config, const fs::path& output) {
    auto scene = shelteredFloor();
    const auto around = raysynapse::materials::bakeEnvironment(8, 4, std::vector<glm::vec3>(8 * 4, {.42f, .48f, .58f}), 32, 64);
    std::printf("Mist under a picture of the sky\n");
    for (const unsigned samples : {1u, 4u}) {
        const gpu::RasterProfile first{samples, 128}, other{5 - samples, 128};
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = first.shadowResolution,
                                .sceneSamples = first.sceneSamples,
                                .photometric = true,
                                .virtualGeometry = 0,
                                .occlusionCulling = false,
                                .environment = &around,
                                .weather = true,
                                .alternateRaster = other,
                                .outputPass = true,
                                .sunCache = false});
        auto view = gpu::test::camera(config);
        view.cut = true;
        const gpu::Lighting light{.clear = {.003f, .01f, .026f, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
        gpu::Effects effects{.extent = 8, .indirect = 0, .reflections = 0, .shadows = false};
        const auto draw = [&](const char* name) {
            pipeline.draw(view, light, effects);
            pipeline.capture(output / ("weather-samples-" + std::to_string(samples) + "-" + name + ".png"));
        };
        const auto change = [&](const gpu::RasterProfile& to) {
            if (!pipeline.selectRaster(to) || pipeline.rasterProfile() != to)
                throw std::runtime_error("The prepared samples are not there in mist");
        };
        draw("clear");
        effects.weather = {.fog = .16f, .fogTop = 8, .fogFalloff = 1};
        draw("mist");
        change(other);
        draw("other");
        change(first);
        draw("back");
    }
}

// Rain from a closed sky, fog and smoke in one view. All of them share the air
// and take their light from the sky. Each one then goes away alone.
void underSky(const gpu::Config& config, const fs::path& output) {
    auto scene = shelteredFloor();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .openSky = true,
                            .weather = true,
                            .outputPass = true,
                            .fogTile = 16,
                            .volumes = 1,
                            .volumeCells = 16384,
                            .sunCache = false});
    pipeline.setSunCascades(1, 8);
    auto view = gpu::test::camera(config);
    view.cut = true;
    const gpu::Lighting light{
        .clear = {0, 0, 0, 1}, .ambient = glm::vec3(.02f), .exposure = 4, .radiance = glm::vec3(0)};
    gpu::Effects effects{.extent = 8, .indirect = 0, .reflections = 0, .shadows = true};

    const gpu::VolumeSource source{.a = {.9f, -.7f, 0},
                                   .b = {1.3f, -.7f, 0},
                                   .radius = .2f,
                                   .strength = 4,
                                   .fuel = 0,
                                   .heat = .6f,
                                   .soot = 1,
                                   .breakup = 0};
    const gpu::Volume smoke{.id = 3,
                            .lower = {.6f, -.98f, -.5f},
                            .upper = {1.6f, 1, .5f},
                            .sources = std::span(&source, 1),
                            .turbulence = 0,
                            .roll = 0,
                            .smoke = {.albedo = glm::vec3(.2f), .density = 4},
                            .steady = true};
    const auto list = std::span(&smoke, 1);
    // How many frames a browser takes to find memory for the smoke is chance, and each frame moves the rays of the clouds on. So
    // that memory is there before the sky is.
    pipeline.setVolumes(list, 0);
    gpu::test::drawVolumes(pipeline, [&] { pipeline.draw(view, light, effects); });
    pipeline.setVolumes({}, 0);

    effects.openSky = {.tier = SkyTier::low, .sun = {.6f, .8f, .5f}, .stars = 0};
    pipeline.draw(view, light, effects);
    gpu::test::settleClearAir(pipeline, view, light, effects);
    effects.weather = {.precipitation = 18, .gustiness = 0, .seconds = 2};
    effects.weatherLook = {.brightness = 2, .detail = .5f};
    effects.groundWater = {.wetness = 1};
    effects.fog = {.extinction = .05f, .distance = 12};
    effects.openSky = weatherSky(effects.openSky, effects.weather, effects.groundWater);
    gpu::test::waitForClouds(pipeline, view, light, effects);
    for (unsigned i = 0; i < 12; ++i) {
        pipeline.setVolumes(list, i ? 1. / 60 : 0);
        pipeline.draw(view, light, effects);
        if (const auto state = pipeline.volumeState(); state.waiting || state.hazeWaiting)
            throw std::runtime_error("The smoke waits for memory that it has");
    }
    const auto draw = [&](const char* name, const gpu::Effects& now, std::span<const gpu::Volume> gas) {
        pipeline.setVolumes(gas, 0);
        pipeline.draw(view, light, now);
        const auto& sky = pipeline.openSkyState();
        const auto& weather = pipeline.weatherState();
        const auto volumes = pipeline.volumeState();
        std::printf("weather-sky-%s, sky %u, %u drops, %u volumes\n", name, unsigned(sky.tier),
                    weather.drops, volumes.drawn);
        const bool rains = now.weather.precipitation > 0;
        if (sky.tier != now.openSky.tier || !sky.reason.empty() || sky.cloudsComing ||
            (weather.drops > 0) != rains || weather.sheltered != rains || !weather.reason.empty() ||
            volumes.technique != gpu::VolumeTechnique::full || volumes.drawn != gas.size())
            throw std::runtime_error(std::string("Unexpected air in weather-sky-") + name);
        pipeline.capture(output / (std::string("weather-sky-") + name + ".png"));
    };
    std::printf("Open sky with fog, rain and smoke on %s\n", pipeline.adapter().c_str());
    draw("all", effects, list);
    view.cut = false;
    effects.weather.seconds += .0625;
    effects.openSky.time += .0625;
    draw("held", effects, list);
    view.cut = true;
    auto without = effects;
    without.fog = {};
    draw("fogless", without, list);
    without = effects;
    without.weather = {};
    without.weatherLook = {};
    without.groundWater = {};
    draw("dry", without, list);
    without = effects;
    without.openSky = {};
    draw("skyless", without, list);
    draw("smokeless", effects, {});
}

// A clear night with stars and the milky way. Then a storm with rain, whose
// lightning strikes 900 m ahead.
void stormyNight(const gpu::Config& config, const fs::path& output) {
    auto scene = shelteredFloor();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = 4,
                            .photometric = true,
                            .reversedDepth = true,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .openSky = true,
                            .weather = true,
                            .outputPass = true});
    auto view = gpu::test::camera(config);
    view.camera.forward = glm::normalize(glm::vec3(0, .12f, -1));
    view.camera.farClip = 10000;
    view.cut = true;
    gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(0), .radiance = glm::vec3(0)};
    gpu::Effects effects{.extent = 8, .indirect = 0, .reflections = 0, .shadows = false};
    auto& sky = effects.openSky;
    const auto draw = [&](const char* name) {
        gpu::test::waitForClouds(pipeline, view, light, effects);
        const auto& weather = pipeline.weatherState();
        std::printf("weather-night-%s, %u drops, %llu bytes of sky\n", name, weather.drops,
                    static_cast<unsigned long long>(pipeline.openSkyState().bytes));
        const bool rains = effects.weather.precipitation > 0;
        if ((weather.drops > 0) != rains || weather.sheltered != rains || !weather.reason.empty())
            throw std::runtime_error(std::string("Unexpected weather in weather-night-") + name);
        pipeline.capture(output / (std::string("weather-night-") + name + ".png"));
    };
    std::printf("Night and storm at 4 samples on %s\n", pipeline.adapter().c_str());
    sky = {.tier = SkyTier::medium, .sun = {.3f, -.8f, .4f}, .moon = {-.3f, -.6f, .5f}};
    light.exposure = std::exp2(22.f);
    draw("stars");
    sky.stars = 0;
    draw("starless");
    light.exposure = .25f;
    gpu::test::settleClearAir(pipeline, view, light, effects);

    effects.weather = {.precipitation = 12, .wind = {2, 0}, .gustiness = 0, .seconds = 2};
    effects.groundWater = {.wetness = 1, .puddles = .6f};
    sky = weatherSky(sky, effects.weather, effects.groundWater);
    auto& storm = sky.clouds.storms[0];
    storm = {.radius = 2600, .flashes = 10};
    sky.lightning = {.strength = 1000, .bolts = 1, .crawlers = 0};
    // Every place moves with its storm.
    const auto flash = raysynapse::render::flashes(raysynapse::render::skyStorm(sky, 0), 0, 600).at(4);
    storm.x = -flash.place.x;
    storm.z = -900 - flash.place.y;
    sky.time = flash.start + .06;
    draw("strike");
    sky.lightning.line = 0; // The light of the flash without its channel.
    draw("unlined");
    sky.lightning.strength = 0;
    draw("dark");
    sky.lightning = {.strength = 1000, .bolts = 1, .crawlers = 0};
    sky.time += .1;
    view.cut = false;
    draw("fading");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    for (const auto samples : {1u, 4u})
        check(config, argv[2], samples);
    layers(config, argv[2]);
    pair(config, argv[2]);
    mistUnderPicture(config, argv[2]);
    underSky(config, argv[2]);
    stormyNight(config, argv[2]);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Weather test failed. %s\n", e.what());
    return 1;
}
