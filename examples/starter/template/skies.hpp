#pragma once
// Fifteen skies with their weather, ready to use and yours to change. Turn the open sky on first (docs/open-sky.md in
// the RaySynapse repository), and Quality::weather for what falls near the camera (docs/rain-and-snow.md). Each frame:
//   const auto now = skies::blend(skies::fairWeather(), skies::downpour(), t); // t from 0 to 1 over some minutes
//   skies::show(now, fx, engine::render::SkyTier::medium, seconds);
// Lengths are metres, rain is millimetres an hour, wind is metres a second toward world X and Z.
#include <engine/render/sky-blend.hpp>
#include <engine/render/weather-sky.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace skies {
namespace render = engine::render;

struct State {
    render::OpenSky sky;
    render::Weather weather;
    render::GroundWater ground; // Of ground that has had this weather for a while.
    // For automatic exposure (docs/exposure.md), in photographic stops: +1 is twice as bright. `stops` is its compensation
    // and keeps snow white, which a meter takes for grey. `darkest` is its minimum, in EV100: the meter goes no farther,
    // so a night stays dark. They fit the finish of this starter. Add what your own scene needs.
    float stops = 0, darkest = -6;
};

// Degrees above the horizon, and around from -Z toward +X.
inline glm::vec3 toward(float height, float around) {
    const float up = glm::radians(height), turn = glm::radians(around);
    return {std::cos(up) * std::sin(turn), std::sin(up), -std::cos(up) * std::cos(turn)};
}
// Adds the clouds that rain and snow need. Blend only what has been through here.
inline State finished(State s) {
    s.sky = render::weatherSky(s.sky, s.weather, s.ground);
    return s;
}

// Open worlds, flying, sport: the view goes as far as it can.
inline State clearDay() {
    State s;
    s.sky.sun = toward(48, 115);
    s.stops = 1.7f;
    return finished(s);
}
// The day to start with. For exploring, towns and farms.
inline State fairWeather() {
    State s;
    s.sky.sun = toward(42, 110);
    s.sky.clouds.cover = .32f, s.sky.clouds.thickness = 700;
    s.sky.highClouds.cirrus = .15f;
    s.weather = {.temperature = 21, .wind = {4, 1}};
    s.stops = 1.8f;
    return finished(s);
}
// Summer heat and adventure. Big clouds say that something is coming.
inline State towers() {
    State s;
    s.sky.sun = toward(33, 105);
    s.sky.clouds.cover = .35f, s.sky.clouds.thickness = 5000, s.sky.clouds.size = .8f, s.sky.clouds.groups = .85f;
    s.weather = {.temperature = 26, .humidity = .65f, .visibility = 50000, .wind = {4, 2}};
    s.stops = 1.8f;
    return finished(s);
}
// The way home, the end of a chapter.
inline State brokenEvening() {
    State s;
    s.sky.sun = toward(5, 25);
    s.sky.clouds.cover = .5f, s.sky.clouds.heaps = .6f, s.sky.clouds.thickness = 800, s.sky.clouds.height = 1700;
    s.sky.highClouds.ripples = .3f, s.sky.highClouds.cirrus = .3f;
    s.weather = {.temperature = 16, .humidity = .6f, .visibility = 60000, .wind = {5, 2}};
    s.stops = 1.3f;
    return finished(s);
}
// Soft light without hard shadows. For cities, stealth and calm scenes.
inline State overcast() {
    State s;
    s.sky.sun = toward(35, 60);
    s.sky.clouds.cover = 1, s.sky.clouds.heaps = 0, s.sky.clouds.height = 1000, s.sky.clouds.thickness = 600;
    s.weather = {.temperature = 12, .humidity = .75f, .visibility = 25000, .wind = {4, 1}};
    s.stops = 1.9f;
    return finished(s);
}
// Things turn for the better. Look away from the sun for the rainbow.
inline State sunShower() {
    State s;
    s.sky.sun = toward(15, 180);
    s.sky.clouds.cover = .4f, s.sky.clouds.thickness = 2500, s.sky.clouds.size = 1;
    s.sky.clouds.rain = 15; // Below the widest clouds. What falls around the camera is in `weather`.
    s.weather = {.temperature = 15, .humidity = .7f, .visibility = 80000, .precipitation = .6f, .wind = {5, 2}};
    s.ground = {.wetness = .7f, .puddles = .3f};
    s.stops = 1.7f;
    return finished(s);
}
// Chases, escapes, bad news. It hides what is far.
inline State downpour() {
    State s;
    s.sky.sun = toward(35, 60);
    s.sky.clouds.ragged = .6f;
    s.weather = {.temperature = 14, .humidity = .9f, .visibility = 30000, .precipitation = 15, .wind = {7, 2}, .gustiness = .3f};
    s.ground = {.wetness = 1, .puddles = 1};
    s.stops = 1.5f;
    return finished(s);
}
// A threat on its way, for sailing or before a great fight. The storm stands 19 km from the middle of the world toward -Z
// and the wind brings it. Move storms[0] to where your player looks, and blend to a downpour when it arrives.
inline State thunderstorm() {
    State s;
    s.sky.sun = toward(10, 120);
    s.sky.clouds.cover = .3f, s.sky.clouds.thickness = 1500;
    s.sky.clouds.storms[0] = {.x = -2000, .z = -19000, .radius = 6000, .rain = 60, .flashes = 8};
    s.weather = {.temperature = 19, .humidity = .7f, .visibility = 60000, .wind = {1, 9}, .gustiness = .35f};
    s.stops = 1.4f;
    return finished(s);
}
// Quiet winter: villages, holidays, tracks in fresh snow.
inline State snowfall() {
    State s;
    s.sky.sun = toward(18, 60);
    s.weather = {.temperature = -3, .humidity = .9f, .visibility = 8000, .precipitation = 1.2f, .wind = {1.5f, .5f}, .gustiness = .15f};
    s.ground = {.snowWater = 12};
    s.stops = 1.6f + render::weather::snowExposure(s.ground);
    return finished(s);
}
// Survival. Nobody sees farther than a few hundred metres.
inline State blizzard() {
    State s;
    s.sky.sun = toward(15, 60);
    s.weather = {.temperature = -9, .humidity = .88f, .visibility = 2500, .precipitation = 2.5f, .wind = {16, 4}, .gustiness = .35f};
    s.ground = {.snowWater = 40};
    s.stops = 1.6f + render::weather::snowExposure(s.ground);
    return finished(s);
}
// Secrets and beginnings: hunting, fishing, old ruins. `ground` is the world Y of the meadow or the water that the mist
// lies on.
inline State mistAtDawn(float ground = 0) {
    State s;
    s.sky.sun = toward(3, 40);
    s.sky.highClouds.cirrus = .25f;
    s.weather = {.temperature = 6, .humidity = .97f, .visibility = 6000, .fog = .015f, .fogTop = ground + 3, .fogFalloff = 2, .wind = {.6f, .2f}, .gustiness = .1f};
    s.ground = {.wetness = .3f}; // Dew.
    s.stops = 1.1f;
    return finished(s);
}
// Deserts, races, a world after its end. The sun is a pale disc and hills are flat shapes. Five times the dust hides them.
inline State dust() {
    State s;
    s.sky.sun = toward(20, 12);
    s.weather = {.temperature = 34, .humidity = .12f, .visibility = 60000, .dust = .00018f, .wind = {13, 4}, .gustiness = .35f};
    s.ground = {.dustCover = .6f};
    s.stops = 1.5f;
    return finished(s);
}
// Eyes lose colours in the dark and what is left looks blue. This goes farther than nature, as films do.
inline render::SkyLook blueNight() {
    return {.nightColor = {.4f, 1, 1.45f}, .nightVision = .8f, .nightLight = 3, .galaxy = 3};
}
// Camp fires, stars, a quiet talk. Lamps and windows stand out.
inline State deepBlueNight() {
    State s;
    s.sky.sun = toward(-40, 60), s.sky.moon = toward(-30, 240); // No moon. The milky way stands in the south.
    s.sky.starTurn = 4.9f, s.sky.stars = 6;
    s.sky.look = blueNight();
    s.sky.air.visibility = 150000;
    s.weather.temperature = 8;
    s.darkest = -9.1f;
    return finished(s);
}
// Stealth and ghosts, with enough light to play by.
inline State moonlitClouds() {
    State s;
    s.sky.sun = toward(-40, 160), s.sky.moon = toward(35, 340); // Opposite each other: a full moon.
    s.sky.stars = 6;
    s.sky.clouds.cover = .4f, s.sky.clouds.thickness = 700;
    s.sky.look = blueNight();
    s.weather = {.temperature = 10, .wind = {5, 2}};
    s.darkest = -5.8f;
    return finished(s);
}
// A title screen, a farewell, the last picture.
inline State highCloudsAtSunset() {
    State s;
    s.sky.sun = toward(-1.5f, 15);
    s.sky.highClouds.ripples = .6f, s.sky.highClouds.ripplesHeight = 8000, s.sky.highClouds.ripplesDensity = 4, s.sky.highClouds.cirrus = .5f;
    s.weather = {.temperature = 15, .visibility = 80000, .wind = {3, 1}};
    s.stops = .1f;
    return finished(s);
}

// For a menu, or to try them one after the other.
struct Named {
    const char* name;
    State (*make)();
};
inline constexpr std::array<Named, 15> all{{{"clear day", clearDay}, {"fair weather", fairWeather}, {"towers", towers}, {"broken evening", brokenEvening},
    {"overcast", overcast}, {"sun shower", sunShower}, {"downpour", downpour}, {"thunderstorm", thunderstorm}, {"snowfall", snowfall}, {"blizzard", blizzard},
    {"mist at dawn", [] { return mistAtDawn(); }}, {"dust", dust}, {"deep blue night", deepBlueNight}, {"moonlit clouds", moonlitClouds},
    {"high clouds at sunset", highCloudsAtSunset}}};

// From any of them to any other. Clouds close before it rains and open after the rain has stopped. For a change that the
// player lives through, let the ground follow by itself: ground = render::weather::settle(ground, now.weather, step).
inline State blend(const State& a, const State& b, float t) {
    const auto part = [t](float from, float to) {
        const float x = std::clamp((t - from) / (to - from), 0.f, 1.f);
        return x * x * (3 - 2 * x);
    };
    const float before = a.weather.precipitation, after = b.weather.precipitation;
    const float early = before == after ? part(0, 1) : part(0, .6f), late = before == after ? early : part(.4f, 1);
    const float sky = after > before ? early : late, weather = after > before ? late : early;
    State s;
    s.sky = render::blend(a.sky, b.sky, sky);
    s.weather = render::weather::blend(a.weather, b.weather, weather);
    s.ground = {std::lerp(a.ground.wetness, b.ground.wetness, weather), std::lerp(a.ground.puddles, b.ground.puddles, weather),
                std::lerp(a.ground.snowWater, b.ground.snowWater, weather), std::lerp(a.ground.dustCover, b.ground.dustCover, weather)};
    s.stops = std::lerp(a.stops, b.stops, sky), s.darkest = std::lerp(a.darkest, b.darkest, sky);
    return s;
}

// A real night is a million times darker than a day: too dark for the meter, and any lamp of your game would outshine it.
// This makes it 3000 times brighter, more and more while the sun goes from 4 to 14 degrees below the horizon.
inline void liftNight(render::OpenSky& sky) {
    const float below = -glm::degrees(std::asin(glm::normalize(sky.sun).y)), x = std::clamp((below - 4) / 10, 0.f, 1.f);
    const float times = std::exp2(11.5f * x * x * (3 - 2 * x));
    sky.moonlight *= times, sky.stars *= times, sky.look.nightLight *= times;
}

// Gives a state to the effects of a frame. `seconds` is the time of your game: clouds change with it, and stand still
// when it does. Move them with sky.driftX and driftZ, or leave both at 0 and Quality::weather does it.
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
