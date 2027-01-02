#pragma once
// Seventeen sky and weather presets. They need the open sky (docs/open-sky.md in the RaySynapse repository) and, for
// precipitation near the camera, Quality::weather (docs/rain-and-snow.md). Each frame:
//   const auto now = skies::blend(skies::fairWeather(), skies::downpour(), t); // t from 0 to 1 over 20 s or more
//   skies::show(now, fx, raysynapse::render::SkyTier::medium, seconds);
// Lengths are in metres, precipitation in mm/h and wind in m/s toward world X and Z.
#include <raysynapse/render/sky-blend.hpp>
#include <raysynapse/render/weather-sky.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace skies {
namespace render = raysynapse::render;

struct State {
    render::OpenSky sky;
    render::Weather weather;
    render::GroundWater ground; // The ground after this weather has lasted for a while.
    // Automatic exposure (docs/exposure.md) in photographic stops: +1 doubles the brightness. `stops` is the
    // compensation, which keeps snow white instead of middle grey. `darkest` is the lower limit of the meter in EV100,
    // which keeps nights dark. Both are tuned for the tone mapping of the starter.
    float stops = 0, darkest = -6;
};

// Unit vector from the elevation above the horizon and the azimuth from -Z toward +X, both in degrees.
inline glm::vec3 toward(float height, float around) {
    const float up = glm::radians(height), turn = glm::radians(around);
    return {std::cos(up) * std::sin(turn), std::sin(up), -std::cos(up) * std::cos(turn)};
}
// Adds the clouds that rain and snow need. blend() expects states that this function returned.
inline State finished(State s) {
    s.sky = render::weatherSky(s.sky, s.weather, s.ground);
    return s;
}

// Cloudless day with a clear view into the distance.
inline State clearDay() {
    State s;
    s.sky.sun = toward(48, 115);
    s.stops = 1.7f;
    return finished(s);
}
// Day with scattered low clouds. The default choice.
inline State fairWeather() {
    State s;
    s.sky.sun = toward(42, 110);
    s.sky.clouds.cover = .32f, s.sky.clouds.thickness = 700;
    s.sky.highClouds.cirrus = .15f;
    s.weather = {.temperature = 21, .wind = {4, 1}};
    s.stops = 1.8f;
    return finished(s);
}
// Towering cumulus clouds in warm weather.
inline State towers() {
    State s;
    s.sky.sun = toward(33, 105);
    s.sky.clouds.cover = .35f, s.sky.clouds.thickness = 5000, s.sky.clouds.size = .8f, s.sky.clouds.groups = .85f;
    s.weather = {.temperature = 26, .humidity = .65f, .visibility = 50000, .wind = {4, 2}};
    s.stops = 1.8f;
    return finished(s);
}
// Low sun under broken clouds.
inline State brokenEvening() {
    State s;
    s.sky.sun = toward(5, 25);
    s.sky.clouds.cover = .5f, s.sky.clouds.heaps = .6f, s.sky.clouds.thickness = 800, s.sky.clouds.height = 1700;
    s.sky.highClouds.ripples = .3f, s.sky.highClouds.cirrus = .3f;
    s.weather = {.temperature = 16, .humidity = .6f, .visibility = 60000, .wind = {5, 2}};
    s.stops = 1.3f;
    return finished(s);
}
// Closed cloud layer: diffuse light without hard shadows.
inline State overcast() {
    State s;
    s.sky.sun = toward(35, 60);
    s.sky.clouds.cover = 1, s.sky.clouds.heaps = 0, s.sky.clouds.height = 1000, s.sky.clouds.thickness = 600;
    s.weather = {.temperature = 12, .humidity = .75f, .visibility = 25000, .wind = {4, 1}};
    s.stops = 1.9f;
    return finished(s);
}
// Light rain with a low sun. A rainbow appears opposite the sun.
inline State sunShower() {
    State s;
    s.sky.sun = toward(15, 180);
    s.sky.clouds.cover = .4f, s.sky.clouds.thickness = 2500, s.sky.clouds.size = 1;
    s.sky.clouds.rain = 15; // Rain below the widest clouds. Precipitation around the camera is in `weather`.
    s.weather = {.temperature = 15, .humidity = .7f, .visibility = 80000, .precipitation = .6f, .wind = {5, 2}};
    s.ground = {.wetness = .7f, .puddles = .3f};
    s.stops = 1.7f;
    return finished(s);
}
// Heavy rain that hides distant objects.
inline State downpour() {
    State s;
    s.sky.sun = toward(35, 60);
    s.sky.clouds.height = 400, s.sky.clouds.heaps = .2f, s.sky.clouds.ragged = 1, s.sky.clouds.thickness = 6000;
    s.sky.look.cloudContrast = .08f; // Brightness variation within a closed layer.
    s.weather = {.temperature = 14, .humidity = .9f, .visibility = 60000, .precipitation = 15, .wind = {7, 2}, .gustiness = .3f};
    s.ground = {.wetness = 1, .puddles = 1};
    s.stops = .9f;
    return finished(s);
}
// Distant thunderstorm, 26 km from the world origin toward -Z, with its anvil across the view. storms[0] holds its
// position. To let it arrive, turn the wind toward the player and blend to downpour().
inline State thunderstorm() {
    State s;
    s.sky.sun = toward(10, 120);
    s.sky.clouds.cover = .12f, s.sky.clouds.thickness = 900, s.sky.clouds.size = .3f; // Little cover, to show the storm.
    s.sky.clouds.storms[0] = {.x = -7500, .z = -25000, .radius = 6000, .age = .6f, .anvil = 50000, .rain = 60, .flashes = 8};
    s.weather = {.temperature = 19, .humidity = .7f, .visibility = 60000, .wind = {9, -3}, .gustiness = .35f};
    s.stops = 1.4f;
    return finished(s);
}
// thunderstorm() just after sunset: the tower and the anvil are sunlit, the land is in shade.
inline State stormAtDusk() {
    State s;
    s.sky.sun = toward(-.5f, 230);
    s.sky.clouds.cover = .12f, s.sky.clouds.thickness = 900, s.sky.clouds.size = .3f;
    s.sky.clouds.storms[0] = {.x = -7500, .z = -25000, .radius = 6000, .age = .6f, .anvil = 50000, .rain = 60, .flashes = 8};
    s.weather = {.temperature = 19, .humidity = .7f, .visibility = 80000, .wind = {9, -3}, .gustiness = .35f};
    s.stops = 1;
    return finished(s);
}
// Light snowfall on snow-covered ground.
inline State snowfall() {
    State s;
    s.sky.sun = toward(18, 60);
    s.sky.clouds.height = 350, s.sky.clouds.heaps = .2f, s.sky.clouds.ragged = 1, s.sky.clouds.thickness = 4000;
    s.sky.look.cloudContrast = .05f;
    s.weather = {.temperature = -3, .humidity = .9f, .visibility = 60000, .precipitation = .8f, .wind = {1.5f, .5f}, .gustiness = .15f};
    s.ground = {.snowWater = 12};
    s.stops = 1.2f + render::weather::snowExposure(s.ground);
    return finished(s);
}
// Snowstorm with a visibility of a few hundred metres.
inline State blizzard() {
    State s;
    s.sky.sun = toward(15, 60);
    s.weather = {.temperature = -9, .humidity = .88f, .visibility = 2500, .precipitation = 2.5f, .wind = {16, 4}, .gustiness = .35f};
    s.ground = {.snowWater = 40};
    s.stops = 1.6f + render::weather::snowExposure(s.ground);
    return finished(s);
}
// Shallow fog at sunrise. `ground` is the world Y of the meadow or the water below the fog.
inline State mistAtDawn(float ground = 0) {
    State s;
    s.sky.sun = toward(3, 40);
    s.sky.highClouds.cirrus = .25f;
    s.sky.air.hazeSize = 4; // Large droplets scatter mostly forward and glow around the sun.
    s.weather = {.temperature = 6, .humidity = .97f, .visibility = 6000, .fog = .015f, .fogTop = ground + 3, .fogFalloff = 2, .wind = {.6f, .2f}, .gustiness = .1f};
    s.ground = {.wetness = .3f}; // Dew.
    s.stops = 1.1f;
    return finished(s);
}
// Dust storm: a pale sun disc and hills without shading. Five times the dust hides the hills.
inline State dust() {
    State s;
    s.sky.sun = toward(20, 12);
    s.weather = {.temperature = 34, .humidity = .12f, .visibility = 60000, .dust = .00018f, .wind = {13, 4}, .gustiness = .35f};
    s.ground = {.dustCover = .6f};
    s.stops = 1.5f;
    return finished(s);
}
// Blue shift of night vision (Purkinje effect), exaggerated as in films.
inline render::SkyLook blueNight() {
    return {.nightColor = {.4f, 1, 1.45f}, .nightVision = .8f, .nightLight = 3, .galaxy = 3};
}
// Moonless night with a strong blue grade, in which lamps and windows stand out.
inline State deepBlueNight() {
    State s;
    s.sky.sun = toward(-40, 60), s.sky.moon = toward(-30, 240); // Both below the horizon.
    s.sky.starTurn = 4.9f, s.sky.stars = 6; // The Milky Way is in the south.
    s.sky.look = blueNight();
    s.sky.air.visibility = 150000;
    s.weather.temperature = 8;
    s.darkest = -9.1f;
    return finished(s);
}
// Moonless night with a bright Milky Way, as in a long-exposure photograph.
inline State brightGalaxy() {
    State s;
    s.sky.sun = toward(-40, 60), s.sky.moon = toward(-30, 240);
    s.sky.starTurn = 4.9f, s.sky.stars = 10;
    s.sky.look = {.nightLight = .6f, .galaxy = 3.6f, .starGlow = 2, .starColor = 1.4f, .galaxyContrast = 1.2f};
    s.sky.air.visibility = 200000;
    s.weather.temperature = 5;
    s.darkest = -9.1f;
    return finished(s);
}
// Full moon with scattered clouds, bright enough for play.
inline State moonlitClouds() {
    State s;
    s.sky.sun = toward(-40, 160), s.sky.moon = toward(35, 340); // Opposite directions give a full moon.
    s.sky.stars = 6;
    s.sky.clouds.cover = .4f, s.sky.clouds.thickness = 700;
    s.sky.look = blueNight();
    s.weather = {.temperature = 10, .wind = {5, 2}};
    s.darkest = -5.8f;
    return finished(s);
}
// High clouds lit from below, just after sunset.
inline State highCloudsAtSunset() {
    State s;
    s.sky.sun = toward(-1.5f, 15);
    s.sky.highClouds.ripples = .6f, s.sky.highClouds.ripplesHeight = 8000, s.sky.highClouds.ripplesDensity = 4, s.sky.highClouds.cirrus = .5f;
    s.weather = {.temperature = 15, .visibility = 80000, .wind = {3, 1}};
    s.stops = .1f;
    return finished(s);
}

// Every preset by name, for a menu.
struct Named {
    const char* name;
    State (*make)();
};
inline constexpr std::array<Named, 17> all{{{"clear day", clearDay}, {"fair weather", fairWeather}, {"towers", towers}, {"broken evening", brokenEvening},
    {"overcast", overcast}, {"sun shower", sunShower}, {"downpour", downpour}, {"thunderstorm", thunderstorm}, {"snowfall", snowfall}, {"blizzard", blizzard},
    {"mist at dawn", [] { return mistAtDawn(); }}, {"dust", dust}, {"deep blue night", deepBlueNight}, {"moonlit clouds", moonlitClouds},
    {"high clouds at sunset", highCloudsAtSunset}, {"bright galaxy", brightGalaxy}, {"storm at dusk", stormAtDusk}}};

// Smoothstep: zero slope at 0 and 1.
inline float smooth(float x) {
    x = std::clamp(x, 0.f, 1.f);
    return x * x * (3 - 2 * x);
}
// Elevation of the sun above the horizon in degrees.
inline float height(const render::OpenSky& sky) { return glm::degrees(std::asin(glm::normalize(sky.sun).y)); }
// Progress from night to day: 0 with the sun 8 degrees or more below the horizon, 1 with the sun above it.
inline float dawn(const render::OpenSky& sky) { return smooth(1 + height(sky) / 8); }

// Interpolates two states. Rain starts after the middle of the change and stops before its clouds are gone. For a
// change during play take at least 20 seconds and let the ground settle by itself: ground =
// render::weather::settle(ground, now.weather, step).
inline State blend(const State& a, const State& b, float t) {
    const auto part = [t](float from, float to) { return std::clamp((t - from) / (to - from), 0.f, 1.f); };
    const float more = b.weather.precipitation - a.weather.precipitation;
    // render::blend() already changes the clouds evenly, so this share stays linear.
    const float sky = more > 0 ? part(0, .85f) : more < 0 ? part(.15f, 1) : part(0, 1);
    const float step = more > 0 ? part(.55f, 1) : more < 0 ? part(0, .45f) : part(0, 1), weather = step * step * (3 - 2 * step);
    State s;
    s.sky = render::blend(a.sky, b.sky, sky);
    // Across sunrise or sunset the moon keeps its direction, and so its phase, while the sun is down. It moves by day,
    // when its light is negligible.
    if (const float ha = height(a.sky), hb = height(b.sky); (ha > 0) != (hb > 0))
        s.sky.moon = render::blend(a.sky, b.sky, hb > 0 ? smooth(height(s.sky) / hb) : 1 - smooth(height(s.sky) / ha)).moon;
    s.weather = render::weather::blend(a.weather, b.weather, weather);
    s.ground = {std::lerp(a.ground.wetness, b.ground.wetness, weather), std::lerp(a.ground.puddles, b.ground.puddles, weather),
                std::lerp(a.ground.snowWater, b.ground.snowWater, weather), std::lerp(a.ground.dustCover, b.ground.dustCover, weather)};
    // The night exposure limit follows the height of the sun, not time. Otherwise the end of a night would be black.
    const float from = dawn(a.sky), way = dawn(b.sky) - from, light = std::abs(way) > .01f ? std::clamp((dawn(s.sky) - from) / way, 0.f, 1.f) : sky;
    s.stops = std::lerp(a.stops, b.stops, sky), s.darkest = std::lerp(a.darkest, b.darkest, light);
    return s;
}

// A real night is about a million times darker than a day: too dark for the meter, and any lamp of a scene outshines it.
// This raises the light of the night by up to 2^11.5 (about 3000), growing while the sun goes from 3 to 8 degrees below
// the horizon, where dusk has a similar brightness. The renderer fades `nightLight` in between 6 and 13 degrees; `late`
// compensates for that.
inline void liftNight(render::OpenSky& sky) {
    const float up = glm::normalize(sky.sun).y, lift = smooth((-height(sky) - 3) / 5), times = std::exp2(11.5f * lift);
    const float late = std::lerp(1.f, 1 / std::max(.1f, smooth((-up - .1f) / .13f)), lift);
    sky.moonlight *= times, sky.stars *= times, sky.look.nightLight *= times * late;
}

// Writes a state to the effects of a frame. `seconds` is the game time that animates the clouds. sky.driftX and
// driftZ move them; with both at 0, Quality::weather derives the drift from the wind.
template <class Effects>
void show(const State& s, Effects& fx, render::SkyTier tier, double seconds) {
    fx.openSky = s.sky;
    fx.openSky.tier = tier, fx.openSky.time = seconds;
    liftNight(fx.openSky);
    fx.weather = s.weather;
    fx.weather.seconds = seconds;
    fx.groundWater = s.ground;
    fx.exposure.compensation = s.stops, fx.exposure.minimum = s.darkest;
}
} // namespace skies
