#pragma once

// The weather near the ground as numbers with units: what a game states, what follows from it, one wind for
// everything that moves, and what the ground remembers.
//
// Every result is a pure function of its inputs and the time in seconds. Seeking backwards, a replay, a saved game
// and a network game agree without any saved state. Presets with names, seasons and probabilities belong to the
// game. engine/device/shaders/weather.slang has the same wind and the same laws for the graphics card. See
// docs/rain-and-snow.md.

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace engine::render {

// The air near the ground and what falls through it. The default is dry, still and clear, and draws nothing.
struct Weather {
    float temperature = 15;  // Degrees Celsius near the ground. Decides rain or snow. [-60, 60].
    float humidity = .5f;    // Relative. The ground dries slowly near 1. [0, 1].
    // Metres at which a black object keeps 5 % contrast, without rain, snow, dust or the layer of fog, at the level of
    // SkyAir::seaLevel. The thicker the air, the lower it lies. 0 leaves the air as the sky has it. Else [10, 300000].
    float visibility = 0;
    float fog = 0;           // Extinction per metre inside a layer of fog: 3 / the metres you can see in it. [0, 1].
    float fogTop = 0;        // World Y of the top of that layer.
    float fogFalloff = 10;   // Metres over which its top thins out. Small is a sharp top. [0.1, 10000].
    float dust = 0;          // Extinction per metre of sand and dust in the air. [0, 1].
    glm::vec3 dustColor{.95f, .8f, .6f}; // Share of light that dust scatters and does not swallow. [0, 1] each.
    float precipitation = 0; // Rain, or the water in snow, in millimetres an hour: 2 light, 8 heavy, 50 violent. [0, 150].
    float snowFraction = -1; // 0 is rain and 1 is snow. -1 follows the temperature.
    glm::vec2 wind{0};       // Metres a second toward world X and Z, 10 m above the ground. At most 100.
    float gustiness = .17f;  // How far the wind swings around that mean. 0 steady, .17 open land, .4 a town. [0, 0.6].
    float groundRoughness = .03f; // Metres. Slows the wind near the ground: .0002 water, .03 grass, 1 town or wood. [0.0001, 3].
    glm::vec2 windAloft{0};  // Metres a second at the height of the clouds. 0, 0 follows `wind`. At most 200.
    float flashRate = 0;     // Flashes of lightning a minute. [0, 60].
    double seconds = 0;      // Time of the weather. It stands still when this does. Within 1000000000 of zero.
    // How far the wind has carried the air since the start, in metres toward X and Z, near the ground and at the
    // clouds. A schedule fills both in, exact for any time, and sets `carried`. Without it the Pipeline adds up the wind
    // from frame to frame. That never jumps, and a steady wind shows the same drops at the same time. After a wind that has
    // changed, a replay that seeks sees other drops.
    glm::dvec2 drift{0};
    glm::dvec2 driftAloft{0};
    bool carried = false;
    bool operator==(const Weather&) const = default;
    // Whether anything of it is in the air. Wind alone draws nothing.
    [[nodiscard]] bool any() const noexcept { return visibility > 0 || fog > 0 || dust > 0 || precipitation > 0; }
};

// What the ground remembers. It lags behind the weather, and a game may want wet ground without rain.
struct GroundWater {
    float wetness = 0;   // Water in and on whatever takes it up. 0 dry, 1 soaked. [0, 1].
    float puddles = 0;   // How far hollows have filled. [0, 1].
    float snowWater = 0; // Water in the snow that lies, in millimetres. One makes about a centimetre of fresh snow. [0, 1000].
    float dustCover = 0; // Share of upward faces that dust has covered. [0, 1].
    bool operator==(const GroundWater&) const = default;
    [[nodiscard]] bool any() const noexcept { return wetness > 0 || puddles > 0 || snowWater > 0 || dustCover > 0; }
    [[nodiscard]] bool shines() const noexcept { return wetness > 0 || puddles > 0; }
};

// How quickly the ground answers. The defaults suit a game, where a street is wet in a minute and dry again in ten.
// Real ground takes an hour or a day to dry: set `pace` to 0.1.
struct GroundRates {
    float pace = 1;       // Scales all but the amount of snow that falls. 0 keeps the ground as it is. [0, 1000].
    float wetting = 60;   // Seconds in which rain of 1 mm/h soaks the ground to 63 %. Rain of 9 mm/h takes a third.
    float drying = 300;   // Seconds to lose 63 % at 20 degrees, in half humid air and a wind of 2 m/s.
    float filling = 900;  // Seconds in which rain of 1 mm/h fills puddles to 63 %. Rain of 9 mm/h takes a ninth.
    float draining = 900; // Seconds for puddles to lose 63 % under the conditions of `drying`.
    float melting = 400;  // Seconds in which one degree above zero melts a millimetre of water.
    bool operator==(const GroundRates&) const = default;
};

// The clouds as far as the weather needs to know them. See weather::derive and weather::inspect.
struct WeatherClouds {
    float cover = 0;        // Share of the sky, [0, 1].
    float base = 1500;      // Metres above the ground.
    float thickness = 1200; // Metres.
    bool operator==(const WeatherClouds&) const = default;
};

// What follows from a Weather. All extinctions are per metre and add up.
struct WeatherNumbers {
    float snowFraction = 0;
    float dewPoint = 0; // Degrees Celsius.
    glm::vec2 windAloft{0};
    float haze = 0;                   // Of the air itself, from `visibility`. 0 when the sky decides.
    float fog = 0, dust = 0;          // Inside the layer of fog, and of dust.
    float rain = 0, snow = 0;         // As a camera sees them. See weather::rainLoss.
    float visibility = 0;             // Metres through all of it at the ground.
    float fallSpeed = 0;              // Metres a second of what carries most of the water.
    WeatherClouds clouds{0, 1500, 0}; // Clouds that would bring this weather. `cover` 0 when it needs none.
};

namespace weather {

inline constexpr double clearLoss = 1.8e-5; // Extinction per metre of a clear day.
inline constexpr double windTile = 2400;    // Metres after which the gusts repeat.

namespace detail {
inline void check(bool ok, const char* message) {
    if (!ok)
        throw std::invalid_argument(message);
}
// NaN compares false and is refused.
[[nodiscard]] constexpr bool between(double v, double lo, double hi) noexcept {
    return v >= lo && v <= hi;
}
[[nodiscard]] inline double ease(double e0, double e1, double x) noexcept {
    const double t = std::clamp((x - e0) / (e1 - e0), 0., 1.);
    return t * t * (3 - 2 * t);
}
[[nodiscard]] constexpr double mixed(double a, double b, double t) noexcept {
    return a + (b - a) * t;
}
} // namespace detail

inline void validate(const Weather& w) {
    using namespace detail;
    check(between(w.temperature, -60, 60), "Weather::temperature must be in [-60, 60] degrees Celsius");
    check(between(w.humidity, 0, 1), "Weather::humidity must be in [0, 1]");
    check(w.visibility == 0 || between(w.visibility, 10, 300000),
          "Weather::visibility must be 0, which leaves the air as the sky has it, or in [10, 300000] metres");
    check(between(w.fog, 0, 1), "Weather::fog must be in [0, 1] per metre");
    check(between(w.fogTop, -1e6, 1e6), "Weather::fogTop must be finite metres within 1000000");
    check(between(w.fogFalloff, .1f, 10000), "Weather::fogFalloff must be in [0.1, 10000] metres");
    check(between(w.dust, 0, 1), "Weather::dust must be in [0, 1] per metre");
    check(between(w.dustColor.x, 0, 1) && between(w.dustColor.y, 0, 1) && between(w.dustColor.z, 0, 1),
          "Weather::dustColor must be in [0, 1] in each channel");
    check(between(w.precipitation, 0, 150), "Weather::precipitation must be in [0, 150] millimetres an hour");
    check(w.snowFraction == -1 || between(w.snowFraction, 0, 1),
          "Weather::snowFraction must be in [0, 1], or -1 to follow the temperature");
    check(between(glm::length(w.wind), 0, 100), "Weather::wind must be at most 100 metres a second");
    check(between(w.gustiness, 0, .6f), "Weather::gustiness must be in [0, 0.6]");
    check(between(w.groundRoughness, .0001f, 3), "Weather::groundRoughness must be in [0.0001, 3] metres");
    check(between(glm::length(w.windAloft), 0, 200), "Weather::windAloft must be at most 200 metres a second");
    check(between(w.flashRate, 0, 60), "Weather::flashRate must be in [0, 60] a minute");
    check(between(w.seconds, -1e9, 1e9), "Weather::seconds must be within 1000000000 of zero");
    check(std::isfinite(w.drift.x + w.drift.y), "Weather::drift must be finite metres");
    check(std::isfinite(w.driftAloft.x + w.driftAloft.y), "Weather::driftAloft must be finite metres");
}
inline void validate(const GroundWater& g) {
    using namespace detail;
    check(between(g.wetness, 0, 1), "GroundWater::wetness must be in [0, 1]");
    check(between(g.puddles, 0, 1), "GroundWater::puddles must be in [0, 1]");
    check(between(g.snowWater, 0, 1000), "GroundWater::snowWater must be in [0, 1000] millimetres");
    check(between(g.dustCover, 0, 1), "GroundWater::dustCover must be in [0, 1]");
}
inline void validate(const GroundRates& r) {
    using namespace detail;
    check(between(r.pace, 0, 1000), "GroundRates::pace must be in [0, 1000]");
    check(between(r.wetting, .001f, 1e9), "GroundRates::wetting must be in [0.001, 1000000000] seconds");
    check(between(r.drying, .001f, 1e9), "GroundRates::drying must be in [0.001, 1000000000] seconds");
    check(between(r.filling, .001f, 1e9), "GroundRates::filling must be in [0.001, 1000000000] seconds");
    check(between(r.draining, .001f, 1e9), "GroundRates::draining must be in [0.001, 1000000000] seconds");
    check(between(r.melting, .001f, 1e9), "GroundRates::melting must be in [0.001, 1000000000] seconds");
}

// ---------------------------------------------------------------------------
// What falls

// Marshall and Palmer 1948: a cubic metre holds 8000 exp(-slope D) drops for each millimetre of diameter D.
[[nodiscard]] inline double rainSlope(double rate) noexcept {
    return 4.1 * std::pow(std::max(rate, 1e-6), -.21);
}
// Drops in a cubic metre that are wider than `above` metres.
[[nodiscard]] inline double rainDrops(double rate, double above = 0) noexcept {
    const double slope = rainSlope(rate);
    return rate > 0 ? 8000 / slope * std::exp(-slope * above * 1000) : 0;
}
// Metres a second at which a drop falls, from its diameter in metres. After Atlas, Srivastava and Sekhon 1973.
[[nodiscard]] inline double dropSpeed(double diameter) noexcept {
    return std::max(.3, 9.65 - 10.3 * std::exp(-600 * diameter));
}
// Extinction per metre of rain in mm/h as a camera sees it. Light that a drop bends by less than a tenth of a degree
// looks as if it had missed the drop, which halves what instruments give, 0.365 R^0.63 per kilometre.
[[nodiscard]] inline double rainLoss(double rate) noexcept {
    return rate > 0 ? 1.825e-4 * std::pow(rate, .63) : 0;
}
// The same for snow. Its flakes hide ten times as much as drops of the same water.
[[nodiscard]] inline double snowLoss(double rate) noexcept {
    return rate > 0 ? 1.9e-3 * std::pow(rate, .78) : 0;
}

struct Flake {
    float diameter = 0; // Metres.
    float fall = 0;     // Metres a second in still air.
};
// The flake that stands for the snow of a temperature: wet clumps near zero, small mixed ones in light frost, stars
// around -15 degrees and powder in hard frost.
[[nodiscard]] inline Flake flake(double temperature) noexcept {
    struct Row {
        double at, size, fall;
    };
    constexpr std::array rows{Row{-40, .0007, .45}, Row{-25, .001, .5}, Row{-16, .003, .55}, Row{-12, .0028, .6},
                              Row{-7, .002, .7},    Row{-3, .0035, .9}, Row{-1, .007, 1.1},  Row{1, .012, 1.6}};
    const double t = std::clamp(temperature, rows.front().at, rows.back().at);
    std::size_t i = 1;
    while (i + 1 < rows.size() && t > rows[i].at)
        ++i;
    const double u = (t - rows[i - 1].at) / (rows[i].at - rows[i - 1].at);
    return {float(detail::mixed(rows[i - 1].size, rows[i].size, u)), float(detail::mixed(rows[i - 1].fall, rows[i].fall, u))};
}

// ---------------------------------------------------------------------------
// What follows from the numbers

// Degrees Celsius at which the water in the air condenses. Magnus formula.
[[nodiscard]] inline double dewPoint(double temperature, double humidity) noexcept {
    const double g = std::log(std::max(humidity, .01)) + 17.67 * temperature / (243.5 + temperature);
    return 243.5 * g / (17.67 - g);
}
[[nodiscard]] inline double snowShare(const Weather& w) noexcept {
    return w.snowFraction >= 0 ? w.snowFraction : 1 - detail::ease(0, 2, w.temperature);
}
// The wind at a height above the ground as a share of the wind at 10 m. Logarithmic, and constant above 300 m.
[[nodiscard]] inline double windProfile(double height, double roughness) noexcept {
    return std::log1p(std::clamp(height, 0., 300.) / roughness) / std::log1p(10 / roughness);
}
// The wind at the height of the clouds. Rough ground slows the air near it and turns it, so what is above moves faster
// and, seen from above, further clockwise.
[[nodiscard]] inline glm::vec2 windAloft(const Weather& w) noexcept {
    if (w.windAloft != glm::vec2(0))
        return w.windAloft;
    const double scale = windProfile(300, w.groundRoughness);
    const double turn = glm::radians(10 + 20 * detail::ease(-9, 0, std::log(double(w.groundRoughness))));
    const double c = scale * std::cos(turn), s = scale * std::sin(turn);
    return glm::vec2(c * w.wind.x - s * w.wind.y, s * w.wind.x + c * w.wind.y);
}

// Fills in what the game left to follow, and works out what every part of the renderer has to agree on.
[[nodiscard]] inline WeatherNumbers derive(const Weather& w) {
    validate(w);
    WeatherNumbers n;
    const double share = snowShare(w), rain = w.precipitation * (1 - share), snow = w.precipitation * share;
    n.snowFraction = float(share);
    n.dewPoint = float(dewPoint(w.temperature, w.humidity));
    n.windAloft = windAloft(w);
    n.haze = w.visibility > 0 ? 3 / w.visibility : 0;
    n.fog = w.fog;
    n.dust = w.dust;
    n.rain = float(rainLoss(rain));
    n.snow = float(snowLoss(snow));
    n.visibility = float(3 / ((n.haze > 0 ? double(n.haze) : clearLoss) + n.fog + n.dust + n.rain + n.snow));
    // Half of the water falls in drops wider than the median one.
    n.fallSpeed = float(detail::mixed(dropSpeed(3.67e-3 / rainSlope(std::max(rain, .1))), flake(w.temperature).fall, share));
    // Rain needs cloud, and much rain a tall one. The base is where rising air reaches its dew point. A closed layer of this
    // thickness leaves the light of real rain at noon: about 13000 lux at half a millimetre an hour, 4000 at ten and 1000 at
    // fifty.
    n.clouds.base = float(std::clamp(125 * (double(w.temperature) - n.dewPoint), 60., 4000.));
    if (w.precipitation > 0) {
        n.clouds.cover = float(detail::mixed(.9, 1, detail::ease(0, .3, w.precipitation)));
        n.clouds.thickness = float(500 + 189 * std::pow(double(w.precipitation), .723));
    }
    return n;
}

// Contradictions in plain words, for a tool or a log. Empty when the weather agrees with itself and, if they are given,
// with the clouds. None of them is an error: a game may want a shower from a blue sky.
[[nodiscard]] inline std::vector<std::string> inspect(const Weather& w, const WeatherClouds* clouds = nullptr) {
    const auto n = derive(w);
    std::vector<std::string> notes;
    const auto number = [](double v) { // Three digits after the point at most, and no zeros at the end.
        auto s = std::to_string(std::round(v * 1000) / 1000);
        s.erase(s.find_last_not_of('0') + 1);
        if (s.back() == '.')
            s.pop_back();
        return s;
    };
    const auto say = [&](bool wrong, const auto&... words) {
        if (wrong)
            notes.push_back((std::string() + ... + words));
    };
    if (clouds) {
        const bool open = w.precipitation > 0 && clouds->cover < .5f;
        say(open, "It rains or snows ", number(w.precipitation), " mm/h from a sky with a cloud cover of ", number(clouds->cover),
            ". Raise the cover to ", number(n.clouds.cover), " or more");
        say(!open && w.precipitation > 8 && clouds->thickness < .4f * n.clouds.thickness, "Clouds ", number(std::round(clouds->thickness)),
            " m thick do not carry ", number(w.precipitation), " mm/h. Make them about ", number(std::round(n.clouds.thickness)), " m thick");
        say(w.fog > 0 && w.fogTop > clouds->base, "The fog reaches ", number(w.fogTop), " m and the clouds begin at ", number(clouds->base),
            " m. Lower Weather::fogTop or lift the clouds");
        say(w.flashRate > 0 && clouds->cover < .5f, "Lightning needs a thick cloud, and the cloud cover is ", number(clouds->cover));
    }
    const double speed = glm::length(w.wind);
    say(w.snowFraction > .5f && w.temperature > 3, "Snow does not reach the ground at ", number(w.temperature),
        " degrees. Lower Weather::temperature to 2 or set Weather::snowFraction to -1");
    say(w.precipitation > 0 && w.snowFraction >= 0 && w.snowFraction < .5f && w.temperature < -5, "Rain at ", number(w.temperature),
        " degrees would freeze. Set Weather::snowFraction to -1 to follow the temperature");
    say(w.fog > .003f && w.fogFalloff < 20 && speed > 6, "A wind of ", number(speed),
        " m/s stirs a layer of fog up. Raise Weather::fogFalloff or calm the wind");
    say(w.fog > .003f && w.humidity < .85f, "Fog forms in air that is almost full of water. Raise Weather::humidity from ",
        number(w.humidity), " to 0.9 or more");
    say(w.dust > .001f && w.precipitation > 1, "Rain washes dust out of the air. Lower Weather::dust or Weather::precipitation");
    say(w.dust > .003f && speed < 5, "A wind of ", number(speed), " m/s does not lift that much dust. Raise Weather::wind to 8 or more");
    say(w.precipitation > 0 && w.humidity < .4f, "Drops dry up on their way down at a humidity of ", number(w.humidity),
        ". Raise Weather::humidity");
    return notes;
}

// ---------------------------------------------------------------------------
// Wind

// What is left of a distance after whole tiles, in [0, tile), with the precision of a double. For a pattern that
// repeats after `tile` metres.
[[nodiscard]] inline glm::dvec2 wrapped(glm::dvec2 metres, double tile = windTile) noexcept {
    const auto one = [tile](double v) {
        const double r = std::fmod(v, tile);
        return r < 0 ? r + tile : r;
    };
    return {one(metres.x), one(metres.y)};
}

namespace detail {
// Integer hash, the same on every graphics card. windMix in weather.slang.
[[nodiscard]] constexpr std::uint32_t scramble(std::uint32_t a) noexcept {
    a ^= a >> 16;
    a *= 0x7feb352du;
    a ^= a >> 15;
    a *= 0x846ca68bu;
    return a ^ (a >> 16);
}
// Two smooth noises in [-1, 1] that repeat after `cells` steps. windNoise in weather.slang.
[[nodiscard]] inline glm::vec2 windNoise(glm::vec2 p, int cells, std::uint32_t seed) noexcept {
    const glm::vec2 cell = glm::floor(p), f = p - cell, s = f * f * f * (f * (f * 6.f - 15.f) + 10.f);
    const auto turn = [cells](int v) { return std::uint32_t((v % cells + cells) % cells); };
    const auto corner = [&](int x, int y) {
        const auto h = scramble(turn(int(cell.x) + x) * 0x9e3779b9u + turn(int(cell.y) + y) * 0x85ebca6bu + seed);
        return glm::vec2(float(h & 65535u), float(h >> 16)) * (2.f / 65535.f) - 1.f;
    };
    return glm::mix(glm::mix(corner(0, 0), corner(1, 0), s.x), glm::mix(corner(0, 1), corner(1, 1), s.x), s.y);
}
} // namespace detail

// How far the wind swings at a place, along itself and across, for a gustiness of 1. The pattern travels with the air.
// `carried` is Weather::drift, wrapped at windTile. windGust in weather.slang.
// The seeds are those with which the mean over a tile is zero.
[[nodiscard]] inline glm::vec2 gust(glm::vec2 place, glm::vec2 carried) noexcept {
    const glm::vec2 p = place - carried;
    const glm::vec2 n = 1.8f * detail::windNoise(p / 200.f, 12, 269u) + 1.25f * detail::windNoise(p / 60.f, 40, 93u) +
                        .85f * detail::windNoise(p / 20.f, 120, 3u);
    return {n.x + .15f * (n.x * n.x - 1), .6f * n.y}; // Long lulls and short gusts.
}

// The wind at a world place in metres a second, for plants, cloth, boats, smoke and sound. `above` is the height over
// the ground in metres. windAt in weather.slang.
[[nodiscard]] inline glm::vec3 windAt(const Weather& w, glm::vec2 place, float above = 10) {
    const float speed = glm::length(w.wind);
    if (!(speed > 0))
        return glm::vec3(0);
    const glm::vec2 along = w.wind / speed, g = w.gustiness * gust(place, glm::vec2(wrapped(w.drift)));
    const glm::vec2 u = float(windProfile(above, w.groundRoughness)) * speed *
                        (along * std::max(.1f, 1 + g.x) + glm::vec2(-along.y, along.x) * g.y);
    return {u.x, 0, u.y};
}

// How far the air goes while its wind changes from `from` to `to` over `length` seconds, up to the share u of them. The
// wind follows u * u * (3 - 2 * u), whose integral is exact.
[[nodiscard]] constexpr glm::dvec2 carriedBetween(glm::dvec2 from, glm::dvec2 to, double length, double u) noexcept {
    return length * (from * u + (to - from) * (u * u * u - .5 * u * u * u * u));
}

// ---------------------------------------------------------------------------
// Change

// From one weather to another. Mixes what is physical: extinction and not visibility, the wind as a vector, and the root
// of the rain, which looks even. Time and drift are those of `a`.
[[nodiscard]] inline Weather blend(const Weather& a, const Weather& b, float t) {
    detail::check(t >= 0 && t <= 1, "weather::blend needs a share in [0, 1]");
    validate(a);
    validate(b);
    if (t == 0)
        return a;
    Weather w = b;
    w.seconds = a.seconds, w.drift = a.drift, w.driftAloft = a.driftAloft, w.carried = a.carried;
    if (t == 1)
        return w;
    const auto mix = [t](double x, double y) { return float(detail::mixed(x, y, t)); };
    w.temperature = mix(a.temperature, b.temperature);
    w.humidity = mix(a.humidity, b.humidity);
    const auto loss = [](float visibility) { return visibility > 0 ? 3. / visibility : clearLoss; };
    if (a.visibility > 0 || b.visibility > 0)
        w.visibility = std::clamp(float(3 / detail::mixed(loss(a.visibility), loss(b.visibility), t)), 10.f, 300000.f);
    // What is not there on one side takes its shape from the other, so that a layer thickens where it will lie.
    const auto part = [t](double x, double y) { return x * (1 - t) + y * t > 0 ? float(y * t / (x * (1 - t) + y * t)) : t; };
    const float fog = part(a.fog, b.fog), dust = part(a.dust, b.dust);
    w.fog = mix(a.fog, b.fog);
    w.fogTop = glm::mix(a.fogTop, b.fogTop, fog);
    w.fogFalloff = glm::mix(a.fogFalloff, b.fogFalloff, fog);
    w.dust = mix(a.dust, b.dust);
    w.dustColor = glm::clamp(glm::mix(a.dustColor, b.dustColor, dust), 0.f, 1.f);
    const double root = detail::mixed(std::sqrt(a.precipitation), std::sqrt(b.precipitation), t);
    w.precipitation = float(root * root);
    if (a.snowFraction != -1 || b.snowFraction != -1)
        w.snowFraction = std::clamp(mix(snowShare(a), snowShare(b)), 0.f, 1.f);
    w.wind = glm::mix(a.wind, b.wind, t);
    w.gustiness = mix(a.gustiness, b.gustiness);
    w.groundRoughness = mix(a.groundRoughness, b.groundRoughness);
    if (a.windAloft != glm::vec2(0) || b.windAloft != glm::vec2(0))
        w.windAloft = glm::mix(windAloft(a), windAloft(b), t);
    w.flashRate = mix(a.flashRate, b.flashRate);
    return w;
}

// The ground after `seconds` of a constant weather. Exact, so one long step equals many short ones.
[[nodiscard]] inline GroundWater settle(GroundWater g, const Weather& w, double seconds, const GroundRates& rates = {}) {
    validate(g);
    validate(w);
    validate(rates);
    detail::check(seconds >= 0 && std::isfinite(seconds), "weather::settle needs a finite time of zero or more seconds");
    if (seconds == 0 || rates.pace == 0)
        return g;
    // Everything below is per second of the scaled time, in which snow falls as much slower.
    const double time = seconds * rates.pace, share = snowShare(w), rain = w.precipitation * (1 - share);
    const double fall = w.precipitation * share / 3600 / rates.pace;
    const double melt = std::max(0.f, w.temperature) / rates.melting * (1 + .25 * rain);
    // Dry, warm and moving air takes water up. 1 at 20 degrees, half humid air and 2 m/s.
    const double thirst = 2 * (1 - w.humidity) * std::exp(.05 * (w.temperature - 20)) * (.6 + .2 * glm::length(w.wind));
    const auto pass = [&](double span, double water, bool covered) { // `water` comes from snow, in millimetres a second.
        const auto toward = [span](double value, double gain, double lose) { // Solves dv/dt = gain (1 - v) - lose v.
            const double rate = gain + lose, end = rate > 0 ? gain / rate : 0;
            return float(std::clamp(rate > 0 ? end + (value - end) * std::exp(-rate * span) : value, 0., 1.));
        };
        const double dry = covered ? 0 : thirst; // Snow keeps the ground below it from drying.
        g.wetness = toward(g.wetness, std::sqrt(rain) / rates.wetting + 4 * std::min(water, .02), dry / rates.drying);
        g.puddles = toward(g.puddles, rain / rates.filling + water / 6, dry / rates.draining);
        g.dustCover = toward(g.dustCover, .2 * w.dust, std::sqrt(w.precipitation) / rates.wetting);
    };
    if (fall >= melt && (fall > 0 || g.snowWater > 0)) {
        pass(time, melt, true);
        g.snowWater = float(std::min(1000., g.snowWater + (fall - melt) * time));
        return g;
    }
    const double lasts = g.snowWater > 0 ? g.snowWater / (melt - fall) : 0;
    if (lasts > 0)
        pass(std::min(lasts, time), melt, true);
    g.snowWater = float(std::max(0., g.snowWater - (melt - fall) * time));
    if (time > lasts)
        pass(time - lasts, fall, false); // What falls now melts at once.
    return g;
}

// ---------------------------------------------------------------------------
// Over time and place

struct ScheduleKey {
    double seconds = 0;
    Weather weather{}; // Its own seconds and drift are not read.
};

// Weather that changes from key to key. Any time can be asked for directly, in any order.
struct Schedule {
    std::vector<ScheduleKey> keys; // With rising seconds. The first holds before it and the last after it.

    void validate() const {
        detail::check(!keys.empty(), "weather::Schedule::keys needs at least one key");
        for (std::size_t i = 0; i < keys.size(); ++i) {
            detail::check(detail::between(keys[i].seconds, -1e9, 1e9), "weather::ScheduleKey::seconds must be within 1000000000 of zero");
            detail::check(i == 0 || keys[i].seconds > keys[i - 1].seconds, "weather::Schedule::keys must have rising seconds");
            weather::validate(keys[i].weather);
        }
    }
    // The weather at a time, with the exact way that the wind has carried the air since the first key.
    [[nodiscard]] Weather at(double seconds) const {
        validate();
        detail::check(detail::between(seconds, -1e9, 1e9), "weather::Schedule::at needs seconds within 1000000000 of zero");
        glm::dvec2 low(0), aloft(0);
        const auto carry = [&](const Weather& from, const Weather& to, double length, double u) {
            low += carriedBetween(from.wind, to.wind, length, u);
            aloft += carriedBetween(windAloft(from), windAloft(to), length, u);
        };
        std::size_t i = 0;
        for (; i + 1 < keys.size() && seconds >= keys[i + 1].seconds; ++i)
            carry(keys[i].weather, keys[i + 1].weather, keys[i + 1].seconds - keys[i].seconds, 1);
        const auto& from = keys[i];
        const double since = seconds - from.seconds;
        Weather w = from.weather;
        if (since > 0 && i + 1 < keys.size()) {
            const auto& to = keys[i + 1];
            const double length = to.seconds - from.seconds, u = since / length;
            const float t = float(u * u * (3 - 2 * u));
            carry(from.weather, to.weather, length, u);
            w = blend(from.weather, to.weather, t);
            w.windAloft = glm::mix(windAloft(from.weather), windAloft(to.weather), t); // As it was added up.
        } else {
            low += glm::dvec2(w.wind) * since;
            aloft += glm::dvec2(windAloft(w)) * since;
        }
        w.seconds = seconds, w.drift = low, w.driftAloft = aloft, w.carried = true;
        return w;
    }
    // What the ground remembers at a time, when it was `start` at the first key. Between two keys that differ it
    // works in steps of about five seconds, 64 at most, that always lie at the same times.
    [[nodiscard]] GroundWater ground(double seconds, GroundWater start = {}, const GroundRates& rates = {}) const {
        validate();
        detail::check(detail::between(seconds, -1e9, 1e9), "weather::Schedule::ground needs seconds within 1000000000 of zero");
        for (std::size_t i = 0; i < keys.size() && keys[i].seconds < seconds; ++i) {
            const double begin = keys[i].seconds;
            if (i + 1 == keys.size())
                return settle(start, keys[i].weather, seconds - begin, rates);
            const double length = keys[i + 1].seconds - begin;
            const bool still = keys[i].weather == keys[i + 1].weather;
            const int steps = still ? 1 : int(std::clamp(std::ceil(length / 5), 1., 64.));
            for (int k = 0; k < steps; ++k) {
                const double from = begin + length * k / steps, u = (k + .5) / steps;
                if (from >= seconds)
                    return start;
                start = settle(start, still ? keys[i].weather : blend(keys[i].weather, keys[i + 1].weather, float(u * u * (3 - 2 * u))),
                               std::min(begin + length * (k + 1) / steps, seconds) - from, rates);
            }
        }
        return start;
    }
};

// Weather that arrives: a line across the land that moves, with one weather ahead of it and another behind.
struct Front {
    glm::vec2 origin{0};       // World X and Z of a point on the line at second zero.
    glm::vec2 direction{1, 0}; // The way it moves, of any length.
    float speed = 12;          // Metres a second. [0, 200].
    float width = 2000;        // Metres over which one weather becomes the other. [1, 100000].
    bool operator==(const Front&) const = default;

    // 0 ahead of the line and 1 behind it.
    [[nodiscard]] float share(glm::vec2 place, double seconds) const {
        const double length = glm::length(glm::dvec2(direction));
        detail::check(length > 1e-6 && std::isfinite(length), "weather::Front::direction must be finite and not zero");
        detail::check(detail::between(speed, 0, 200), "weather::Front::speed must be in [0, 200] metres a second");
        detail::check(detail::between(width, 1, 100000), "weather::Front::width must be in [1, 100000] metres");
        const double along = glm::dot(glm::dvec2(place) - glm::dvec2(origin), glm::dvec2(direction) / length) - double(speed) * seconds;
        detail::check(std::isfinite(along), "weather::Front::share needs a finite place and time");
        return float(1 - detail::ease(-.5 * width, .5 * width, along));
    }
    [[nodiscard]] Weather at(glm::vec2 place, double seconds, const Weather& ahead, const Weather& behind) const {
        return blend(ahead, behind, share(place, seconds));
    }
};
} // namespace weather
} // namespace engine::render
