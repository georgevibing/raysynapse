#pragma once

// Ground-level weather in physical units: the input state, the quantities derived from it, a shared wind field and the
// surface water, snow and dust that accumulate over time.
//
// Every result is a pure function of its inputs and the time in seconds, so seeking, replays, saved games and network
// sessions agree without stored state. Named presets, seasons and probabilities belong to the caller.
// raysynapse/device/shaders/weather.slang implements the same wind field and formulas. See docs/rain-and-snow.md.

#include "lightning-look.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace raysynapse::render {

// State of the air near the ground and its precipitation. The default is dry, calm and clear, and draws nothing.
struct Weather {
    float temperature = 15;  // Air temperature near the ground, degrees Celsius. Selects rain or snow. [-60, 60].
    float humidity = .5f;    // Relative humidity. Evaporation slows toward 1. [0, 1].
    // Meteorological visibility in metres (5 % contrast threshold) at SkyAir::seaLevel, excluding rain, snow, dust and
    // the fog layer. Lower values also lower the haze scale height. 0 keeps the air of the sky. Otherwise [10, 300000].
    float visibility = 0;
    float fog = 0;           // Extinction inside the fog layer, 1/m. Equals 3 / visibility in metres. [0, 1].
    float fogTop = 0;        // World Y of the top of the fog layer.
    float fogFalloff = 10;   // Falloff distance at the top of the layer, metres. Smaller is sharper. [0.1, 10000].
    float dust = 0;          // Extinction of airborne sand and dust, 1/m. [0, 1].
    glm::vec3 dustColor{.95f, .8f, .6f}; // Single-scattering albedo of the dust. [0, 1] per channel.
    float precipitation = 0; // Liquid-equivalent rate, mm/h: 2 light, 8 heavy, 50 violent. [0, 300].
    float snowFraction = -1; // 0 is rain and 1 is snow. -1 follows the temperature.
    glm::vec2 wind{0};       // Mean wind toward world X and Z, m/s, 10 m above the ground. At most 100.
    float gustiness = .17f;  // Relative amplitude of the gusts. 0 steady, .17 open land, .4 a town. [0, 0.6].
    float groundRoughness = .03f; // Roughness length, metres: .0002 water, .03 grass, 1 town or forest. [0.0001, 3].
    glm::vec2 windAloft{0};  // Wind at cloud height, m/s. 0, 0 derives it from `wind`. At most 200.
    float flashRate = 0;     // Lightning flashes per minute. [0, mostFlashes].
    double seconds = 0;      // Weather time. Motion pauses while it is constant. Within 1000000000 of zero.
    // Accumulated wind displacement in metres toward X and Z, near the ground and at cloud height. A Schedule computes
    // both exactly for any time and sets `carried`. Otherwise the Pipeline integrates the wind per frame: the result is
    // continuous and reproducible under a constant wind, but after the wind has changed, seeking does not reproduce the
    // same particle positions.
    glm::dvec2 drift{0};
    glm::dvec2 driftAloft{0};
    bool carried = false;
    bool operator==(const Weather&) const = default;
    // True when any medium or precipitation is present. Wind alone draws nothing.
    [[nodiscard]] bool any() const noexcept { return visibility > 0 || fog > 0 || dust > 0 || precipitation > 0; }
};

// Water, snow and dust on the ground. They lag behind the weather and can also be set directly.
struct GroundWater {
    float wetness = 0;   // Water on and in absorbing surfaces. 0 dry, 1 saturated. [0, 1].
    float puddles = 0;   // Fill level of hollows. [0, 1].
    float snowWater = 0; // Snow water equivalent, mm. 1 mm is about 1 cm of fresh snow. Not negative.
    float dustCover = 0; // Fraction of upward-facing surface covered by dust. [0, 1].
    bool operator==(const GroundWater&) const = default;
    [[nodiscard]] bool any() const noexcept { return wetness > 0 || puddles > 0 || snowWater > 0 || dustCover > 0; }
    [[nodiscard]] bool shines() const noexcept { return wetness > 0 || puddles > 0; }
};

// Response times of the ground. The defaults are faster than nature: wet within a minute, dry within ten. Real surfaces
// take an hour to a day to dry, about `pace` 0.1.
struct GroundRates {
    float pace = 1;       // Scales every rate except snow accumulation. 0 freezes the state. [0, 1000].
    float wetting = 60;   // Time constant of wetting under 1 mm/h of rain, s. Scales with 1 / sqrt(rate).
    float drying = 300;   // Time constant of drying at 20 degrees, 50 % humidity and 2 m/s of wind, s.
    float filling = 900;  // Time constant of puddle filling under 1 mm/h of rain, s. Scales with 1 / rate.
    float draining = 900; // Time constant of puddle draining under the conditions of `drying`, s.
    float melting = 400;  // Seconds to melt 1 mm of water equivalent per degree above zero.
    bool operator==(const GroundRates&) const = default;
};

// Cloud summary used by weather::derive and weather::inspect.
struct WeatherClouds {
    float cover = 0;        // Share of the sky, [0, 1].
    float base = 1500;      // Metres above the ground.
    float thickness = 1200; // Metres.
    bool operator==(const WeatherClouds&) const = default;
};

// Quantities derived from a Weather. All extinctions are in 1/m and add up.
struct WeatherNumbers {
    float snowFraction = 0;
    float dewPoint = 0; // Degrees Celsius.
    glm::vec2 windAloft{0};
    float haze = 0;                   // Background haze, from `visibility`. 0 when the sky defines it.
    float fog = 0, dust = 0;          // Inside the fog layer, and of the dust.
    float rain = 0, snow = 0;         // Apparent extinction for a camera. See weather::rainLoss.
    float visibility = 0;             // Combined visibility at the ground, metres.
    float fallSpeed = 0;              // Fall speed of the particles that carry most of the water, m/s.
    WeatherClouds clouds{0, 1500, 0}; // Clouds consistent with this weather. `cover` is 0 when none are needed.
};

namespace weather {

inline constexpr double clearLoss = 1.8e-5; // Extinction of clear air, 1/m.
inline constexpr double windTile = 2400;    // Period of the gust pattern, metres.

namespace detail {
inline void check(bool ok, const char* message) {
    if (!ok)
        throw std::invalid_argument(message);
}
// False for NaN.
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
          "Weather::visibility must be 0, which keeps the air of the sky, or in [10, 300000] metres");
    check(between(w.fog, 0, 1), "Weather::fog must be in [0, 1] per metre");
    check(between(w.fogTop, -1e6, 1e6), "Weather::fogTop must be finite metres within 1000000");
    check(between(w.fogFalloff, .1f, 10000), "Weather::fogFalloff must be in [0.1, 10000] metres");
    check(between(w.dust, 0, 1), "Weather::dust must be in [0, 1] per metre");
    check(between(w.dustColor.x, 0, 1) && between(w.dustColor.y, 0, 1) && between(w.dustColor.z, 0, 1),
          "Weather::dustColor must be in [0, 1] in each channel");
    check(between(w.precipitation, 0, 300), "Weather::precipitation must be in [0, 300] millimetres an hour");
    check(w.snowFraction == -1 || between(w.snowFraction, 0, 1),
          "Weather::snowFraction must be in [0, 1], or -1 to follow the temperature");
    check(between(glm::length(w.wind), 0, 100), "Weather::wind must be at most 100 metres a second");
    check(between(w.gustiness, 0, .6f), "Weather::gustiness must be in [0, 0.6]");
    check(between(w.groundRoughness, .0001f, 3), "Weather::groundRoughness must be in [0.0001, 3] metres");
    check(between(glm::length(w.windAloft), 0, 200), "Weather::windAloft must be at most 200 metres a second");
    check(between(w.flashRate, 0, mostFlashes), "Weather::flashRate must be in [0, 60] a minute, one a second");
    check(between(w.seconds, -1e9, 1e9), "Weather::seconds must be within 1000000000 of zero");
    check(std::isfinite(w.drift.x + w.drift.y), "Weather::drift must be finite metres");
    check(std::isfinite(w.driftAloft.x + w.driftAloft.y), "Weather::driftAloft must be finite metres");
}
inline void validate(const GroundWater& g) {
    using namespace detail;
    check(between(g.wetness, 0, 1), "GroundWater::wetness must be in [0, 1]");
    check(between(g.puddles, 0, 1), "GroundWater::puddles must be in [0, 1]");
    check(between(g.snowWater, 0, std::numeric_limits<float>::max()), "GroundWater::snowWater must be finite millimetres and not negative");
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
// Precipitation

// Slope of the drop size distribution after Marshall and Palmer 1948: N(D) = 8000 exp(-slope D) drops per m^3 and mm of
// diameter D.
[[nodiscard]] inline double rainSlope(double rate) noexcept {
    return 4.1 * std::pow(std::max(rate, 1e-6), -.21);
}
// Number of drops per cubic metre with a diameter above `above` metres.
[[nodiscard]] inline double rainDrops(double rate, double above = 0) noexcept {
    const double slope = rainSlope(rate);
    return rate > 0 ? 8000 / slope * std::exp(-slope * above * 1000) : 0;
}
// Terminal velocity of a drop, m/s, from its diameter in metres. After Atlas, Srivastava and Sekhon 1973.
[[nodiscard]] inline double dropSpeed(double diameter) noexcept {
    return std::max(.3, 9.65 - 10.3 * std::exp(-600 * diameter));
}
// Apparent extinction of rain, 1/m, for a rate in mm/h. Forward scattering below about 0.1 degrees is not resolved by a
// camera, which halves the measured extinction of 0.365 R^0.63 per kilometre.
[[nodiscard]] inline double rainLoss(double rate) noexcept {
    return rate > 0 ? 1.825e-4 * std::pow(rate, .63) : 0;
}
// The same for snow, for a liquid-equivalent rate in mm/h. About ten times that of rain.
[[nodiscard]] inline double snowLoss(double rate) noexcept {
    return rate > 0 ? 1.9e-3 * std::pow(rate, .78) : 0;
}

struct Flake {
    float diameter = 0; // Metres.
    float fall = 0;     // Terminal velocity in still air, m/s.
};
// Representative snowflake for a temperature in degrees Celsius, interpolated from a table: aggregates near 0, small
// mixed crystals around -7, dendrites around -15 and fine crystals below.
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
// Derived quantities

// Dew point in degrees Celsius, by the Magnus formula.
[[nodiscard]] inline double dewPoint(double temperature, double humidity) noexcept {
    const double g = std::log(std::max(humidity, .01)) + 17.67 * temperature / (243.5 + temperature);
    return 243.5 * g / (17.67 - g);
}
[[nodiscard]] inline double snowShare(const Weather& w) noexcept {
    return w.snowFraction >= 0 ? w.snowFraction : 1 - detail::ease(0, 2, w.temperature);
}
// Ratio of the wind at a height above the ground to the wind at 10 m. Logarithmic profile, constant above 300 m.
[[nodiscard]] inline double windProfile(double height, double roughness) noexcept {
    return std::log1p(std::clamp(height, 0., 300.) / roughness) / std::log1p(10 / roughness);
}
// Wind at cloud height. Surface friction slows and turns the wind near the ground, so the wind aloft is faster and
// veers clockwise seen from above.
[[nodiscard]] inline glm::vec2 windAloft(const Weather& w) noexcept {
    if (w.windAloft != glm::vec2(0))
        return w.windAloft;
    const double scale = windProfile(300, w.groundRoughness);
    const double turn = glm::radians(10 + 20 * detail::ease(-9, 0, std::log(double(w.groundRoughness))));
    const double c = scale * std::cos(turn), s = scale * std::sin(turn);
    return glm::vec2(c * w.wind.x - s * w.wind.y, s * w.wind.x + c * w.wind.y);
}

// Validates the weather and computes every derived quantity that renderer components share.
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
    // Median volume diameter: 3.67 / slope.
    n.fallSpeed = float(detail::mixed(dropSpeed(3.67e-3 / rainSlope(std::max(rain, .1))), flake(w.temperature).fall, share));
    // Cloud base at the lifting condensation level, about 125 m per degree of dew point depression. The thickness of
    // the overcast reproduces daylight under rain at noon: about 13000 lux at 0.5 mm/h, 3700 at 10 and 1300 at 40.
    n.clouds.base = float(std::clamp(125 * (double(w.temperature) - n.dewPoint), 60., 4000.));
    if (w.precipitation > 0) {
        n.clouds.cover = float(detail::mixed(.9, 1, detail::ease(0, .3, w.precipitation)));
        n.clouds.thickness = float(std::min(15000., 1000 + 255 * std::pow(double(w.precipitation), .83)));
    }
    return n;
}

// Describes physically inconsistent settings as text for a tool or a log. Empty when the weather, and the clouds if
// given, are consistent. The findings are advisory and never prevent drawing.
[[nodiscard]] inline std::vector<std::string> inspect(const Weather& w, const WeatherClouds* clouds = nullptr) {
    const auto n = derive(w);
    std::vector<std::string> notes;
    const auto number = [](double v) { // At most three decimals, without trailing zeros.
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
            " m thick are too thin for ", number(w.precipitation), " mm/h. Make them about ", number(std::round(n.clouds.thickness)), " m thick");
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
        " m/s disperses a shallow layer of fog. Raise Weather::fogFalloff or lower Weather::wind");
    say(w.fog > .003f && w.humidity < .85f, "Fog needs air close to saturation. Raise Weather::humidity from ",
        number(w.humidity), " to 0.9 or more");
    say(w.dust > .001f && w.precipitation > 1, "Rain washes dust out of the air. Lower Weather::dust or Weather::precipitation");
    say(w.dust > .003f && speed < 5, "A wind of ", number(speed), " m/s does not lift that much dust. Raise Weather::wind to 8 or more");
    say(w.precipitation > 0 && w.humidity < .4f, "Raindrops evaporate before they reach the ground at a humidity of ", number(w.humidity),
        ". Raise Weather::humidity");
    return notes;
}

// ---------------------------------------------------------------------------
// Wind

// Remainder of a displacement in [0, tile), computed in double precision, for a pattern with a period of `tile` metres.
[[nodiscard]] inline glm::dvec2 wrapped(glm::dvec2 metres, double tile = windTile) noexcept {
    const auto one = [tile](double v) {
        const double r = std::fmod(v, tile);
        return r < 0 ? r + tile : r;
    };
    return {one(metres.x), one(metres.y)};
}

namespace detail {
// Integer hash, identical on CPU and GPU. windMix in weather.slang.
[[nodiscard]] constexpr std::uint32_t scramble(std::uint32_t a) noexcept {
    a ^= a >> 16;
    a *= 0x7feb352du;
    a ^= a >> 15;
    a *= 0x846ca68bu;
    return a ^ (a >> 16);
}
// Two channels of smooth noise in [-1, 1] with a period of `cells`. windNoise in weather.slang.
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

// Relative wind fluctuation at a place, along and across the mean, for a gustiness of 1. The pattern is advected by the
// wind: `carried` is Weather::drift wrapped at windTile. windGust in weather.slang. The seeds give a mean of zero over
// one tile.
[[nodiscard]] inline glm::vec2 gust(glm::vec2 place, glm::vec2 carried) noexcept {
    const glm::vec2 p = place - carried;
    const glm::vec2 n = 1.8f * detail::windNoise(p / 200.f, 12, 269u) + 1.25f * detail::windNoise(p / 60.f, 40, 93u) +
                        .85f * detail::windNoise(p / 20.f, 120, 3u);
    return {n.x + .15f * (n.x * n.x - 1), .6f * n.y}; // Skewed: longer lulls than gusts.
}

// Wind velocity at a world position, m/s. `above` is the height over the ground in metres. windAt in weather.slang.
[[nodiscard]] inline glm::vec3 windAt(const Weather& w, glm::vec2 place, float above = 10) {
    const float speed = glm::length(w.wind);
    if (!(speed > 0))
        return glm::vec3(0);
    const glm::vec2 along = w.wind / speed, g = w.gustiness * gust(place, glm::vec2(wrapped(w.drift)));
    const glm::vec2 u = float(windProfile(above, w.groundRoughness)) * speed *
                        (along * std::max(.1f, 1 + g.x) + glm::vec2(-along.y, along.x) * g.y);
    return {u.x, 0, u.y};
}

// Displacement while the wind changes from `from` to `to` over `length` seconds, integrated up to the fraction u. The
// wind follows u * u * (3 - 2 * u), which has a closed-form integral.
[[nodiscard]] constexpr glm::dvec2 carriedBetween(glm::dvec2 from, glm::dvec2 to, double length, double u) noexcept {
    return length * (from * u + (to - from) * (u * u * u - .5 * u * u * u * u));
}

// ---------------------------------------------------------------------------
// Transitions

// Interpolates two weathers. Mixes extinction instead of visibility, the wind as a vector, and the square root of the
// precipitation rate for a perceptually even change. Time and drift are those of `a`.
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
    // A medium that is absent on one side takes its shape from the other.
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

// Ground state after `seconds` of constant weather. Closed form, so one long step equals many short ones.
[[nodiscard]] inline GroundWater settle(GroundWater g, const Weather& w, double seconds, const GroundRates& rates = {}) {
    validate(g);
    validate(w);
    validate(rates);
    detail::check(seconds >= 0 && std::isfinite(seconds), "weather::settle needs a finite time of zero or more seconds");
    if (seconds == 0 || rates.pace == 0)
        return g;
    // The rates below are per second of scaled time. `pace` must not scale snowfall, so divide it out.
    const double time = seconds * rates.pace, share = snowShare(w), rain = w.precipitation * (1 - share);
    const double fall = w.precipitation * share / 3600 / rates.pace;
    const double melt = std::max(0.f, w.temperature) / rates.melting * (1 + .25 * rain);
    // Relative evaporation rate. 1 at 20 degrees, 50 % humidity and 2 m/s.
    const double thirst = 2 * (1 - w.humidity) * std::exp(.05 * (w.temperature - 20)) * (.6 + .2 * glm::length(w.wind));
    const auto pass = [&](double span, double water, bool covered) { // `water`: meltwater, mm/s.
        const auto toward = [span](double value, double gain, double lose) { // Solves dv/dt = gain (1 - v) - lose v.
            const double rate = gain + lose, end = rate > 0 ? gain / rate : 0;
            return float(std::clamp(rate > 0 ? end + (value - end) * std::exp(-rate * span) : value, 0., 1.));
        };
        const double dry = covered ? 0 : thirst; // Snow cover prevents evaporation.
        g.wetness = toward(g.wetness, std::sqrt(rain) / rates.wetting + 4 * std::min(water, .02), dry / rates.drying);
        g.puddles = toward(g.puddles, rain / rates.filling + water / 6, dry / rates.draining);
        g.dustCover = toward(g.dustCover, .2 * w.dust, std::sqrt(w.precipitation) / rates.wetting);
    };
    if (fall >= melt && (fall > 0 || g.snowWater > 0)) {
        pass(time, melt, true);
        g.snowWater = float(std::min<double>(std::numeric_limits<float>::max(), g.snowWater + (fall - melt) * time));
        return g;
    }
    const double lasts = g.snowWater > 0 ? g.snowWater / (melt - fall) : 0;
    if (lasts > 0)
        pass(std::min(lasts, time), melt, true);
    g.snowWater = float(std::max(0., g.snowWater - (melt - fall) * time));
    if (time > lasts)
        pass(time - lasts, fall, false); // Without cover, snowfall melts immediately.
    return g;
}

// ---------------------------------------------------------------------------
// Weather over time and space

struct ScheduleKey {
    double seconds = 0;
    Weather weather{}; // Its `seconds` and `drift` are ignored.
};

// Keyframed weather with random access in time.
struct Schedule {
    std::vector<ScheduleKey> keys; // In ascending order. Constant before the first and after the last.

    void validate() const {
        detail::check(!keys.empty(), "weather::Schedule::keys needs at least one key");
        for (std::size_t i = 0; i < keys.size(); ++i) {
            detail::check(detail::between(keys[i].seconds, -1e9, 1e9), "weather::ScheduleKey::seconds must be within 1000000000 of zero");
            detail::check(i == 0 || keys[i].seconds > keys[i - 1].seconds, "weather::Schedule::keys must have rising seconds");
            weather::validate(keys[i].weather);
        }
    }
    // Weather at a time, including the exact wind displacement since the first key.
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
            w.windAloft = glm::mix(windAloft(from.weather), windAloft(to.weather), t); // Consistent with `aloft`.
        } else {
            low += glm::dvec2(w.wind) * since;
            aloft += glm::dvec2(windAloft(w)) * since;
        }
        w.seconds = seconds, w.drift = low, w.driftAloft = aloft, w.carried = true;
        return w;
    }
    // Ground state at a time, given the state `start` at the first key. Between two different keys it integrates in
    // fixed steps of about five seconds, at most 64.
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

// A weather front: a moving line with one weather ahead of it and another behind.
struct Front {
    glm::vec2 origin{0};       // World X and Z of a point on the line at time zero.
    glm::vec2 direction{1, 0}; // Direction of travel. Any nonzero length.
    float speed = 12;          // m/s. [0, 200].
    float width = 2000;        // Width of the transition, metres. [1, 100000].
    bool operator==(const Front&) const = default;

    // Fraction of the weather behind the line: 0 ahead of it, 1 behind it.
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
} // namespace raysynapse::render
