#include "weather-sky.hpp"

#include <iostream>

using namespace raysynapse::render;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok)
        std::cerr << "weather sky: " << what << '\n', ++failures;
}
bool says(const std::vector<std::string>& notes, const char* words) {
    return std::ranges::any_of(notes, [&](const auto& s) { return s.contains(words); });
}
} // namespace

int main() {
    const OpenSky own{.tier = SkyTier::high};
    check(weatherSky(own, {}) == own, "Calm, dry weather changes the sky");
    const Weather rain{.temperature = 12, .humidity = .9f, .precipitation = 10, .wind = {6, 0}};
    const auto closed = weatherSky(own, rain);
    validateOpenSky(closed);
    check(closed.clouds.cover == 1 && closed.clouds.heaps == 0 && closed.clouds.thickness > 2500, "Heavy rain needs a closed, thick layer");
    validateOpenSky(weatherSky(own, {.precipitation = 300})); // The most that a state allows.
    check(closed.clouds.rain == 10 && closed.clouds.snow == 0, "The layer does not carry the rain");
    check(closed.clouds.wind == weather::windAloft(rain), "The clouds have another wind");
    check(weather::inspect(rain, closed).empty(), "The sky of a rain contradicts it");
    check(says(weather::inspect(rain, own), "hard shadows") && says(weather::inspect(rain, own), "cloud cover of 0"), "Rain under a clear sky");
    check(says(weather::inspect(rain, glm::vec3(4), glm::vec3(.3f)), "Lighting::radiance"), "Rain under a sun set by hand");
    check(weather::inspect(rain, glm::vec3(.05f), glm::vec3(.6f)).empty(), "Rain under a dull light set by hand");
    // Values set by the host are kept.
    auto mine = own;
    mine.clouds.cover = .3f, mine.clouds.wind = {1, 1}, mine.air.ground = glm::vec3(.4f), mine.air.hazeSlope = 1, mine.driftX = 5;
    const auto kept = weatherSky(mine, rain, {.snowWater = 50});
    mine.clouds.rain = 10; // The only change: the clouds of the host carry the rain.
    check(kept == mine, "It overwrites what the game states");
    // A shower with direct sun is valid and gives no finding. Rain without a cloud does.
    auto shower = own;
    shower.clouds.cover = .4f;
    const Weather brief{.temperature = 15, .humidity = .8f, .precipitation = 5};
    check(says(weather::inspect(brief, shower), "hard shadows"), "Rain that falls from no cloud");
    check(weatherSky(shower, brief).clouds.cover == .4f && weather::inspect(brief, weatherSky(shower, brief)).empty(), "A shower from a broken sky");
    check(weatherSky(shower, {.temperature = -4, .precipitation = 1}).clouds.snow == 1, "Snow from a broken sky");
    // The function is idempotent.
    check(weatherSky(closed, rain) == closed, "A second pass changes the sky again");
    // Snow cover makes the ground white, in proportion to its amount.
    const Weather snow{.temperature = -4, .humidity = .9f, .precipitation = 1};
    const auto white = weatherSky(own, snow, {.snowWater = 20}), some = weatherSky(own, snow, {.snowWater = 1});
    check(white.clouds.snow == 1 && white.air.ground.y > .75f && some.air.ground.y > .2f && some.air.ground.y < .5f, "Snow on the land");
    check(weather::snowExposure({}) == 0 && weather::snowExposure({.snowWater = 30}) > 1.2f, "Snow opens the exposure up");
    // Humid air is whiter than dry air.
    const float dry = weatherSky(own, {.humidity = .6f}).air.hazeSlope, damp = weatherSky(own, {.humidity = .85f}).air.hazeSlope, full = weatherSky(own, {.humidity = 1}).air.hazeSlope;
    check(dry == SkyAir{}.hazeSlope && damp < dry && full < damp && full >= .5f, "The haze of damp air");
    // Lightning adds a storm: at the position with rain, at a distance without.
    const auto far1 = weatherSky(own, {.flashRate = 4}, {}, {1000, 0}).clouds.storms[0];
    check(far1.radius > 0 && far1.flashes == 4 && std::hypot(far1.x - 1000, far1.z) > far1.radius, "Lightning far away");
    auto thunder = rain;
    thunder.flashRate = 60;
    const auto over = weatherSky(own, thunder).clouds.storms[0];
    check(over.flashes == 60 && std::hypot(over.x, over.z) < over.radius && over.x < 0, "The storm comes with the wind and stands over its rain");
    validateOpenSky(weatherSky(own, thunder));
    // The extremes of every field are in range.
    for (const float t : {-60.f, 0.f, 60.f})
        for (const float h : {0.f, 1.f})
            for (const float p : {.01f, 300.f})
                validateOpenSky(weatherSky(own, {.temperature = t, .humidity = h, .precipitation = p, .wind = {100, 0}, .flashRate = mostFlashes}, {.snowWater = 1e6f}));
    std::cout << (failures ? "weather sky: failed\n" : "weather sky: ok\n");
    return failures != 0;
}
