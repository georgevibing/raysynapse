#pragma once
// Small variations of the same world isolate the air from surfaces and camera finishing.
#include <raysynapse/materials/sky.hpp>
#include <raysynapse/render/atmosphere.hpp>
#include <raysynapse/render/primitives.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <cmath>
#include <numbers>

namespace upscaling_air {
inline void fogGrid(raysynapse::gpu::Quality& q) {
    q.fogTile = 16;
    q.fogSlices = 32;
}

// Keep the robot in view while the far background crosses the picture.
inline void turnSkyAt(EffectFrame& f, float turn) {
    const glm::vec3 focus(0, 1.4f, 0);
    f.view.camera.eye = focus + glm::vec3(std::sin(turn) * 4, .45f, std::cos(turn) * 4);
    f.view.camera.forward = glm::normalize(focus - f.view.camera.eye);
    f.view.camera.fovY = 1.05f;
}
inline void turnSky(EffectFrame& f) {
    turnSkyAt(f, .25f + float(f.frame - 1) * .025f);
}

struct SkyPicture {
    raysynapse::materials::Environment light;
    raysynapse::materials::SkyPicture picture;

    SkyPicture() {
        constexpr unsigned width = 128, height = 64;
        std::vector<glm::vec3> pixels(width * height);
        for (unsigned y = 0; y < height; ++y) {
            const float up = std::cos((float(y) + .5f) * std::numbers::pi_v<float> / float(height));
            for (unsigned x = 0; x < width; ++x) {
                const float longitude = (float(x) + .5f) * 2 * std::numbers::pi_v<float> / float(width);
                const float bands = .5f + .5f * std::sin(longitude * 8);
                const auto sky = glm::mix(glm::vec3(.65f, .75f, .9f), glm::vec3(.10f, .22f, .48f), std::max(up, 0.f));
                pixels[y * width + x] = glm::mix(glm::vec3(.20f, .20f, .19f), sky * (.55f + .45f * bands),
                                               glm::smoothstep(-.08f, .06f, up));
            }
        }
        light = raysynapse::materials::bakeEnvironment(width, height, pixels, 32, 64);
        picture = raysynapse::materials::makeSkyPicture(width, height, pixels);
    }
};

inline void picture(raysynapse::gpu::Quality& q) {
    static const SkyPicture sky;
    q.environment = &sky.light;
    q.sky = &sky.picture;
}

inline void openSkyQuality(raysynapse::gpu::Quality& q) { q.openSky = true; }
inline void openSky(EffectFrame& f) {
    turnSky(f);
    auto& sky = f.effects.openSky;
    sky.tier = raysynapse::render::SkyTier::low;
    sky.sunlight = 4;
    sky.sun = glm::normalize(glm::vec3(.4f, .65f, .35f));
    sky.time = 20 + double(f.frame) / 60;
    sky.driftX = sky.time * 12;
    sky.driftZ = sky.time * 3;
    f.effects.continuousLighting = true;
}

inline void clouds(EffectFrame& f, bool high, float turnStep = 0, double speed = 1) {
    openSky(f);
    const unsigned step = f.frame ? f.frame - 1 : 0;
    const double elapsed = double(step) / 60;
    turnSkyAt(f, .25f + float(step) * turnStep);
    auto& sky = f.effects.openSky;
    // Every speed starts from the same cloud shape and position. Warmup holds
    // frame 1, then the measured sequence advances without moving time back.
    sky.time = 20 + elapsed * speed;
    sky.driftX = 240 + elapsed * 12 * speed;
    sky.driftZ = 60 + elapsed * 3 * speed;
    if (high) {
        sky.highClouds.cirrus = .7f;
    } else {
        sky.clouds.cover = .45f;
        sky.clouds.height = 600;
        sky.clouds.thickness = 500;
        sky.clouds.wind = glm::vec2(12, 3) * float(speed);
    }
}

inline std::array<raysynapse::stage::Object, 2> roof;
inline glm::mat4 roofPlace(unsigned side, float shift) {
    return glm::translate(glm::mat4(1), glm::vec3((side ? 2.25f : -2.25f) + shift, 3.2f, 0));
}
inline void makeShafts(host::World& world) {
    raysynapse::render::MeshBuilder mesh;
    const auto material = mesh.material({.name = "Roof", .base = {.20f, .21f, .22f, 1}, .roughness = .9f});
    mesh.mesh(mesh.geometry(raysynapse::render::box(4, .2f, 8)), material);
    const auto model = world.stage.load(mesh.finish(), "shaft-roof");
    for (unsigned i = 0; i < roof.size(); ++i)
        roof[i] = world.stage.spawn(model, roofPlace(i, 0));
}
inline void shafts(EffectFrame& f) {
    f.light.direction = glm::normalize(glm::vec3(.15f, 1, .1f));
    f.light.radiance = glm::vec3(7);
    f.light.ambient = glm::vec3(.025f);
    f.effects.environmentScale = .06f;
    f.effects.fog.extinction = .08f;
    f.effects.fog.anisotropy = .6f;
    f.effects.fog.ambientScale = .1f;
    f.effects.fog.distance = 30;
    const float shift = .45f * std::sin(float(f.frame - 1) * .06f);
    for (unsigned i = 0; i < roof.size(); ++i)
        if (!f.world.stage.move(roof[i], roofPlace(i, shift)))
            throw std::runtime_error("The light-shaft roof is no longer in the scene");
}

inline void weatherQuality(raysynapse::gpu::Quality& q) { q.weather = q.outputPass = true; }
inline void precipitation(EffectFrame& f, bool snow) {
    auto& weather = f.effects.weather;
    weather.temperature = snow ? -5.f : 12.f;
    weather.humidity = .9f;
    weather.precipitation = snow ? 3.f : 12.f;
    weather.snowFraction = snow ? 1.f : 0.f;
    weather.wind = snow ? glm::vec2(1.5f, .4f) : glm::vec2(4, 1);
    weather.seconds = 20 + double(f.frame) / 60;
    weather.drift = glm::dvec2(weather.wind) * weather.seconds;
    weather.carried = true;
    f.effects.weatherLook.veil = snow ? 1.f : 2.f;
    f.effects.weatherLook.shutter = .025f;
    f.effects.continuousLighting = true;
}

inline void atmosphere(raysynapse::gpu::Quality& q) {
    // Bake once when this scene is selected, never inside a frame.
    static const auto air = raysynapse::render::atmosphere::bake();
    q.atmosphere = &air;
}
} // namespace upscaling_air

inline std::vector<EffectScene> airEffects() {
    using namespace upscaling_air;
    return {
        {.name = "homogeneous-fog", .frame = [](EffectFrame& f) {
            f.light.fogDensity = .06f;
            f.light.fogColor = {.3f, .38f, .46f};
        }},
        {.name = "height-fog", .quality = fogGrid, .frame = [](EffectFrame& f) {
            f.effects.fog.layerExtinction = .10f;
            f.effects.fog.layerHeight = .3f;
            f.effects.fog.layerFalloff = .6f;
            f.effects.fog.distance = 40;
        }},
        {.name = "volumetric-fog", .quality = fogGrid, .frame = [](EffectFrame& f) {
            f.effects.fog.extinction = .035f;
            f.effects.fog.distance = 40;
        }},
        {.name = "light-shafts", .quality = fogGrid, .build = makeShafts, .frame = shafts},
        {.name = "sky-dome", .quality = picture, .frame = turnSky},
        {.name = "open-sky", .quality = openSkyQuality, .frame = openSky},
        {.name = "clouds", .quality = openSkyQuality, .frame = [](EffectFrame& f) {
            clouds(f, false);
        }},
        {.name = "clouds-slow-turn", .quality = openSkyQuality, .frame = [](EffectFrame& f) {
            clouds(f, false, .0025f);
        }},
        {.name = "clouds-fast-turn", .quality = openSkyQuality, .frame = [](EffectFrame& f) {
            clouds(f, false, .025f);
        }},
        {.name = "clouds-fast-drift", .quality = openSkyQuality, .frame = [](EffectFrame& f) {
            clouds(f, false, 0, 10);
        }},
        {.name = "high-clouds", .quality = openSkyQuality, .frame = [](EffectFrame& f) {
            clouds(f, true);
        }},
        {.name = "high-clouds-slow-turn", .quality = openSkyQuality, .frame = [](EffectFrame& f) {
            clouds(f, true, .0025f);
        }},
        {.name = "high-clouds-fast-turn", .quality = openSkyQuality, .frame = [](EffectFrame& f) {
            clouds(f, true, .025f);
        }},
        {.name = "high-clouds-fast-drift", .quality = openSkyQuality, .frame = [](EffectFrame& f) {
            clouds(f, true, 0, 10);
        }},
        {.name = "rain", .quality = weatherQuality, .frame = [](EffectFrame& f) { precipitation(f, false); }},
        {.name = "snow", .quality = weatherQuality, .frame = [](EffectFrame& f) { precipitation(f, true); }},
        {.name = "wet-ground", .quality = weatherQuality, .frame = [](EffectFrame& f) {
            f.effects.groundWater.wetness = .8f;
            f.effects.groundWater.puddles = .2f;
            f.effects.weather.seconds = 20 + double(f.frame) / 60;
            f.effects.continuousLighting = true;
        }},
        // FSR draws the analytic sky into the scene colour and rotational motion attachments.
        {.name = "atmosphere", .quality = atmosphere, .frame = turnSky},
    };
}
