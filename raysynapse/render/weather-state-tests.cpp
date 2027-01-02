#include "weather-state.hpp"
#include "weather.hpp" // The particles live in the same namespace.

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace raysynapse::render;
namespace weather = raysynapse::render::weather;

void check(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}
void close(double a, double b, double tolerance, const std::string& message) {
    check(std::abs(a - b) <= tolerance, message + ": " + std::to_string(a) + " is not " + std::to_string(b));
}
template <typename F> void refuse(F attempt, const std::string& name) {
    try {
        attempt();
    } catch (const std::invalid_argument& e) {
        check(std::string(e.what()).contains(name), "The refusal does not name " + name + ": " + e.what());
        return;
    }
    throw std::runtime_error("Not refused: " + name);
}
bool says(const std::vector<std::string>& notes, const char* words) {
    return std::ranges::any_of(notes, [&](const auto& n) { return n.contains(words); });
}

void ranges() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    weather::validate(Weather{});
    check(!Weather{}.any() && !GroundWater{}.any(), "The default weather draws something");
    weather::validate(Weather{.precipitation = 300, .flashRate = mostFlashes}); // The same limits as SkyClouds::rain and Storm::flashRate.
    weather::validate(GroundWater{.snowWater = 1e6f});
    const auto with = [](auto set) {
        return [set] {
            Weather w;
            set(w);
            (void)weather::derive(w);
        };
    };
    for (const float bad : {-61.f, 61.f, nan})
        refuse(with([=](Weather& w) { w.temperature = bad; }), "Weather::temperature");
    refuse(with([](Weather& w) { w.humidity = 1.1f; }), "Weather::humidity");
    refuse(with([](Weather& w) { w.visibility = 5; }), "Weather::visibility");
    refuse(with([=](Weather& w) { w.visibility = nan; }), "Weather::visibility");
    refuse(with([](Weather& w) { w.fog = -1; }), "Weather::fog ");
    refuse(with([=](Weather& w) { w.fogTop = nan; }), "Weather::fogTop");
    refuse(with([](Weather& w) { w.fogFalloff = 0; }), "Weather::fogFalloff");
    refuse(with([](Weather& w) { w.dust = 2; }), "Weather::dust ");
    refuse(with([](Weather& w) { w.dustColor.y = 1.5f; }), "Weather::dustColor");
    refuse(with([](Weather& w) { w.precipitation = 301; }), "Weather::precipitation");
    refuse(with([](Weather& w) { w.snowFraction = -.5f; }), "Weather::snowFraction");
    refuse(with([](Weather& w) { w.wind = {80, 80}; }), "Weather::wind ");
    refuse(with([=](Weather& w) { w.wind.x = nan; }), "Weather::wind ");
    refuse(with([](Weather& w) { w.gustiness = .7f; }), "Weather::gustiness");
    refuse(with([](Weather& w) { w.groundRoughness = 0; }), "Weather::groundRoughness");
    refuse(with([](Weather& w) { w.windAloft = {0, 201}; }), "Weather::windAloft");
    refuse(with([](Weather& w) { w.flashRate = 61; }), "Weather::flashRate");
    refuse(with([](Weather& w) { w.seconds = 2e9; }), "Weather::seconds");
    refuse(with([=](Weather& w) { w.drift.x = nan; }), "Weather::drift ");
    refuse(with([=](Weather& w) { w.driftAloft.y = nan; }), "Weather::driftAloft");
    refuse([] { weather::validate(GroundWater{.wetness = 2}); }, "GroundWater::wetness");
    refuse([] { weather::validate(GroundWater{.puddles = -1}); }, "GroundWater::puddles");
    refuse([] { weather::validate(GroundWater{.snowWater = -1}); }, "GroundWater::snowWater");
    refuse([] { weather::validate(GroundWater{.snowWater = std::numeric_limits<float>::infinity()}); }, "GroundWater::snowWater");
    refuse([=] { weather::validate(GroundWater{.dustCover = nan}); }, "GroundWater::dustCover");
    refuse([] { weather::validate(GroundRates{.drying = 0}); }, "GroundRates::drying");
}

void numbers() {
    // Published values: a drop of 0.5 mm falls at about 2 m/s and one of 5 mm at 9.
    close(weather::dropSpeed(.0005), 2, .1, "Speed of a small drop");
    close(weather::dropSpeed(.005), 9.1, .2, "Speed of a large drop");
    // The spectrum integrated here again: extinction with an efficiency of one is what a camera sees.
    for (const double rate : {1., 2.5, 10., 50.}) {
        double loss = 0, water = 0;
        for (double d = .1; d < 8; d += .005) {
            const double n = 8000 * std::exp(-weather::rainSlope(rate) * d) * .005;
            loss += n * 3.14159265 / 4 * d * d * 1e-6;
            water += n * 3.14159265 / 6 * d * d * d * weather::dropSpeed(d * 1e-3) * 3600e-6;
        }
        close(weather::rainLoss(rate) / loss, 1, .08, "Extinction of rain at " + std::to_string(rate));
        close(water / rate, 1.1, .15, "Water of rain at " + std::to_string(rate));
    }
    close(weather::rainDrops(10, .001), 253, 5, "Drops above 1 mm");
    // Snow of 1 mm/h hides about eight to ten times as much as rain.
    check(weather::snowLoss(1) / weather::rainLoss(1) > 8, "Snow hides more than rain");
    check(weather::flake(0).diameter > .006f && weather::flake(-30).diameter < .0012f && weather::flake(-15).fall < .7f, "Flakes by temperature");
    close(weather::dewPoint(20, .5), 9.3, .2, "Dew point");

    const auto dry = weather::derive({});
    check(dry.rain == 0 && dry.snow == 0 && dry.fog == 0 && dry.haze == 0 && dry.clouds.cover == 0, "Nothing follows from nothing");
    close(weather::derive({.temperature = 25, .humidity = .4f}).clouds.base, 1800, 60, "Cloud base");
    close(weather::derive({.temperature = 10, .humidity = .95f}).clouds.base, 95, 15, "Low cloud base");
    const auto rain = weather::derive({.visibility = 10000, .precipitation = 10});
    check(rain.snowFraction == 0 && rain.clouds.cover >= .7f && rain.fallSpeed > 5 && rain.fallSpeed < 7, "Rain at 15 degrees");
    // Extinctions add up.
    close(3 / rain.visibility, 3 / 10000. + weather::rainLoss(10), 1e-6, "Extinctions add up");
    const auto snow = weather::derive({.temperature = -5, .precipitation = 2});
    check(snow.snowFraction == 1 && snow.rain == 0 && snow.snow > 0 && snow.fallSpeed < 1, "Snow at -5 degrees");
    const auto mixed = weather::derive({.temperature = 1, .precipitation = 4});
    check(mixed.snowFraction > .3f && mixed.snowFraction < .7f && mixed.rain > 0 && mixed.snow > 0, "Both at 1 degree");

    // The wind at cloud height is faster and rotated clockwise seen from above, from north toward east.
    const Weather wind{.wind = {0, -5}};
    const auto above = weather::windAloft(wind);
    check(glm::length(above) > 1.4f * 5 && glm::length(above) < 2.2f * 5 && above.x > 0 && above.y < 0, "Wind aloft");
    check(weather::windAloft({.wind = {3, 0}, .windAloft = {0, 7}}) == glm::vec2(0, 7), "A wind aloft of its own");
    close(weather::windProfile(2, .03), .72, .02, "Wind at 2 m over grass");
    close(weather::windProfile(10, 1), 1, 1e-9, "Wind at 10 m");
}

void words() {
    check(weather::inspect({}).empty(), "Clear weather contradicts itself");
    const WeatherClouds storm{.95f, 900, 8000}, few{.2f, 900, 600};
    const Weather rain{.humidity = .9f, .precipitation = 20, .wind = {6, 0}};
    check(weather::inspect(rain, &storm).empty(), "Rain from a storm contradicts itself");
    check(says(weather::inspect(rain, &few), "cloud cover of 0.2"), "Rain from a clear sky");
    const WeatherClouds thin{.9f, 900, 600};
    check(says(weather::inspect(rain, &thin), "600 m thick"), "Rain from a thin cloud");
    check(says(weather::inspect({.temperature = 12, .precipitation = 1, .snowFraction = 1}), "Weather::temperature"), "Warm snow");
    check(says(weather::inspect({.temperature = -12, .precipitation = 1, .snowFraction = 0}), "Weather::snowFraction"), "Cold rain");
    check(says(weather::inspect({.fog = .02f, .wind = {9, 0}}), "Weather::fogFalloff"), "Fog in a wind");
    check(says(weather::inspect({.dust = .01f, .precipitation = 5}), "Weather::dust"), "Dust in rain");
    check(says(weather::inspect({.flashRate = 5}, &few), "Lightning"), "Lightning from a clear sky");
}

void winds() {
    const Weather w{.wind = {6, 2}, .gustiness = .3f, .drift = {123456789.25, -987654321.5}};
    // Mean and swing over a whole tile, along the wind.
    glm::dvec2 sum(0), square(0);
    int n = 0;
    const auto carried = glm::vec2(weather::wrapped(w.drift));
    for (int z = 0; z < 160; ++z)
        for (int x = 0; x < 160; ++x, ++n) {
            const glm::dvec2 g = weather::gust({x * 15.f, z * 15.f}, carried);
            sum += g, square += g * g;
        }
    close(sum.x / n, 0, .12, "Mean of the gusts");
    close(std::sqrt(square.x / n), 1, .12, "Swing along the wind");
    check(std::sqrt(square.y / n) > .4 && std::sqrt(square.y / n) < .8, "Swing across the wind");
    // The pattern repeats, also across its seam, and is smooth.
    check(glm::length(weather::gust({10, 20}, {0, 0}) - weather::gust({2410, -2380}, {0, 0})) < 2e-3f, "The gusts repeat");
    check(glm::length(weather::gust({2399.99f, 5}, {0, 0}) - weather::gust({.01f, 5}, {0, 0})) < 5e-3f, "The gusts have a seam");
    // The pattern is advected with the wind.
    Weather later = w;
    later.drift += glm::dvec2(w.wind) * 10.;
    const auto here = weather::windAt(w, {40, -7}), there = weather::windAt(later, {100, 13});
    check(glm::length(here - there) < .02f, "The gusts do not travel with the wind");
    check(glm::length(weather::windAt({}, {1, 2})) == 0 && weather::windAt({.wind = {4, 0}, .gustiness = 0}, {9, 9}) == glm::vec3(4, 0, 0), "Still and steady air");
    check(weather::windAt(w, {40, -7}, 2).x < here.x, "Slower near the ground");
    const auto wrap = weather::wrapped({-1, 2401});
    check(wrap == glm::dvec2(2399, 1), "Wrapping");
}

void change() {
    const Weather clear{.temperature = 20, .wind = {2, 0}};
    Weather storm{.temperature = 12, .humidity = .95f, .visibility = 5000, .fog = .01f, .fogTop = 40, .precipitation = 36, .wind = {0, 12}};
    storm.seconds = 77;
    check(weather::blend(clear, storm, 0) == clear, "The begin of a change");
    auto end = weather::blend(clear, storm, 1);
    check(end.seconds == clear.seconds, "Time belongs to the first");
    end.seconds = 77;
    check(end == storm, "The end of a change");
    const auto half = weather::blend(clear, storm, .5f);
    close(half.precipitation, 9, 1e-4, "The root of the rain");
    close(3 / half.visibility, .5 * (weather::clearLoss + 3 / 5000.), 1e-6, "Extinction and not visibility");
    check(half.fogTop == 40 && half.fog == .005f, "A layer rises where it will lie");
    check(half.wind == glm::vec2(1, 6), "The wind mixes as a vector");
    refuse([&] { (void)weather::blend(clear, storm, 1.5f); }, "weather::blend");

    // Snow into rain passes through both.
    const auto thaw = weather::blend({.temperature = -4, .precipitation = 4}, {.temperature = 6, .precipitation = 4}, .5f);
    check(weather::snowShare(thaw) > 0 && weather::snowShare(thaw) < 1, "Thaw");

    const weather::Schedule day{{{0, clear}, {60, storm}, {180, clear}}};
    check(day.at(-5).wind == clear.wind && day.at(1e6).wind == clear.wind && day.at(60).precipitation == 36, "Keys hold");
    // The drift is the integral of the wind, whatever the steps.
    glm::dvec2 near(0), aloft(0);
    const double dt = .01;
    for (double t = 0; t < 200 - dt / 2; t += dt) {
        const auto now = day.at(t + dt / 2);
        near += glm::dvec2(now.wind) * dt, aloft += glm::dvec2(weather::windAloft(now)) * dt;
    }
    const auto last = day.at(200);
    check(glm::length(near - last.drift) < .01 && glm::length(aloft - last.driftAloft) < .02, "Drift is not the integral of the wind");
    check(last.carried && last.seconds == 200, "A schedule fills in time and drift");
    check(day.at(90) == day.at(90), "Any time in any order");
    refuse([] { (void)weather::Schedule{}.at(0); }, "weather::Schedule::keys");
    refuse([&] { (void)weather::Schedule{{{5, clear}, {5, storm}}}.at(0); }, "rising");

    const weather::Front front{.origin = {0, 0}, .direction = {3, 0}, .speed = 10, .width = 1000};
    check(front.share({2000, 5}, 0) == 0 && front.share({-2000, 5}, 0) == 1, "Ahead of and behind a front");
    close(front.share({500, 0}, 50), .5, 1e-6, "The middle of a front");
    check(front.at({0, 0}, 1000, clear, storm).precipitation == 36, "Behind a front it rains");
    refuse([] { (void)weather::Front{.direction = {0, 0}}.share({0, 0}, 0); }, "weather::Front::direction");
}

void ground() {
    const Weather rain{.humidity = .95f, .precipitation = 10}, sun{.temperature = 25, .humidity = .4f, .wind = {3, 0}};
    const auto minute = weather::settle({}, rain, 60);
    check(minute.wetness > .9f && minute.puddles > .3f && minute.puddles < minute.wetness, "Wet comes before puddles");
    const auto soaked = weather::settle({}, rain, 1200), later = weather::settle(soaked, sun, 600);
    check(soaked.puddles > .95f && later.wetness < .25f && later.puddles > later.wetness, "Puddles stay longest");
    // Exact: one long step equals many short ones, for rain, snow that falls and snow that goes.
    const Weather snow{.temperature = -5, .precipitation = 3}, thaw{.temperature = 6, .precipitation = 1}, sleet{.temperature = 1, .precipitation = 6};
    for (const auto& w : {rain, sun, snow, thaw, sleet}) {
        const GroundWater begin{.3f, .2f, 1.5f, .4f};
        auto steps = begin;
        for (int i = 0; i < 700; ++i)
            steps = weather::settle(steps, w, 2);
        const auto once = weather::settle(begin, w, 1400);
        close(steps.wetness, once.wetness, 2e-3, "Wetness in steps");
        close(steps.puddles, once.puddles, 2e-3, "Puddles in steps");
        close(steps.snowWater, once.snowWater, 5e-3, "Snow in steps");
        close(steps.dustCover, once.dustCover, 2e-3, "Dust in steps");
    }
    close(weather::settle({}, snow, 3600).snowWater, 3, 1e-4, "An hour of snow");
    close(weather::settle({}, snow, 3600, {.pace = 20}).snowWater, 3, 1e-4, "The pace leaves the snow that falls");
    close(weather::settle({.snowWater = 5000}, snow, 3600).snowWater, 5003, .01, "Snow on a glacier");
    const auto melted = weather::settle({.snowWater = 2}, thaw, 1200);
    check(melted.snowWater == 0 && melted.wetness > .5f && melted.puddles > .1f, "Melting snow leaves water");
    check(weather::settle({.wetness = .5f}, sun, 1e9).wetness < 1e-6f, "It dries in the end");
    const GroundWater kept{.4f, .3f, 2, .1f};
    check(weather::settle(kept, sun, 1e5, {.pace = 0}) == kept && weather::settle(kept, rain, 0) == kept, "A pace or a time of zero");
    check(weather::settle({.dustCover = .8f}, rain, 300).dustCover < .01f, "Rain washes dust away");
    refuse([&] { (void)weather::settle({}, rain, -1); }, "weather::settle");

    const weather::Schedule day{{{0, sun}, {30, rain}, {300, rain}, {330, sun}}};
    check(day.ground(0) == GroundWater{} && day.ground(29).wetness < day.ground(120).wetness, "The ground follows the schedule");
    const auto at = day.ground(500), again = day.ground(500);
    check(at == again && day.ground(2000).wetness < at.wetness, "The ground at any time");
    // Continuous across a key.
    close(day.ground(299.999).wetness, day.ground(300.001).wetness, 1e-3, "The ground jumps at a key");
}
} // namespace

int main() {
    try {
        ranges();
        numbers();
        words();
        winds();
        change();
        ground();
    } catch (const std::exception& e) {
        std::cerr << "weather state: " << e.what() << '\n';
        return 1;
    }
    std::cout << "weather state: ok\n";
}
