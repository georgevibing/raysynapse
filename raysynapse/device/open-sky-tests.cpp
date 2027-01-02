// CPU contracts for the open sky: settings and their messages, where sun and moon stand against published
// positions, the light that crosses the air, the handover from sun to moon, and the packed constants.
#include "sky-work.hpp"
#include "../render/sky-blend.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>

namespace {
using namespace raysynapse::render;
namespace gpu = raysynapse::gpu;
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "open-sky: FAILED %s\n", what.c_str());
        ++failures;
    }
}
void near(double value, double wanted, double error, const std::string& what) {
    expect(std::abs(value - wanted) <= error, what + ": " + std::to_string(value) + ", not " + std::to_string(wanted));
}
constexpr double degrees = 180 / detail::skyPi;
double altitude(glm::vec3 d) { return std::asin(double(d.y)) * degrees; }
double compass(glm::vec3 d) { return std::fmod(std::atan2(double(d.x), double(-d.z)) * degrees + 360, 360.); } // From north over east.

void settings() {
    validateOpenSky({});
    expect(!OpenSky{}.enabled(), "the default sky is off");
    const auto rejects = [](const char* field, const std::function<void(OpenSky&)>& set) {
        OpenSky sky;
        set(sky);
        expect(!(sky == OpenSky{}), std::string("a change of ") + field + " is seen");
        try {
            validateOpenSky(sky);
        } catch (const std::invalid_argument& e) {
            expect(std::string(e.what()).starts_with(field), std::string("the message names ") + field);
            return;
        }
        expect(false, std::string("rejects ") + field);
    };
    constexpr float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    rejects("OpenSky::tier", [](auto& s) { s.tier = SkyTier(7); });
    rejects("OpenSky::sun ", [](auto& s) { s.sun = glm::vec3(0); });
    rejects("OpenSky::sun ", [=](auto& s) { s.sun.x = nan; });
    rejects("OpenSky::sunlight", [](auto& s) { s.sunlight = -1; });
    rejects("OpenSky::sunColor", [=](auto& s) { s.sunColor.y = nan; });
    rejects("OpenSky::moon ", [=](auto& s) { s.moon.z = inf; });
    rejects("OpenSky::moonlight", [=](auto& s) { s.moonlight = inf; });
    rejects("OpenSky::moonColor", [](auto& s) { s.moonColor.z = 9; });
    rejects("OpenSky::sunSize", [](auto& s) { s.sunSize = 0; });
    rejects("OpenSky::moonSize", [](auto& s) { s.moonSize = 90; });
    rejects("OpenSky::stars", [](auto& s) { s.stars = -1; });
    rejects("OpenSky::pole", [](auto& s) { s.pole = glm::vec3(0); });
    rejects("OpenSky::starTurn", [=](auto& s) { s.starTurn = inf; });
    rejects("OpenSky::time", [=](auto& s) { s.time = nan; });
    rejects("OpenSky::driftX", [](auto& s) { s.driftZ = 1e30; });
    rejects("SkyAir::density", [](auto& s) { s.air.density = -1; });
    rejects("SkyAir::color", [](auto& s) { s.air.color.z = 9; });
    rejects("SkyAir::visibility", [](auto& s) { s.air.visibility = 0; });
    rejects("SkyAir::hazeTop", [](auto& s) { s.air.hazeTop = -1; });
    rejects("SkyAir::hazeSize", [](auto& s) { s.air.hazeSize = 0; });
    rejects("SkyAir::hazeSlope", [](auto& s) { s.air.hazeSlope = 5; });
    rejects("SkyAir::highDust", [](auto& s) { s.air.highDust = -1; });
    rejects("SkyAir::hazeHeight", [](auto& s) { s.air.hazeHeight = 0; });
    rejects("SkyAir::hazeColor", [](auto& s) { s.air.hazeColor.x = 2; });
    rejects("SkyAir::ozone", [](auto& s) { s.air.ozone = -1; });
    rejects("SkyAir::ground", [](auto& s) { s.air.ground.x = 1.5f; });
    rejects("SkyAir::seaLevel", [=](auto& s) { s.air.seaLevel = inf; });
    rejects("SkyAir::planetRadius", [](auto& s) { s.air.planetRadius = 10; });
    rejects("SkyAir::thickness", [](auto& s) { s.air.thickness = 10; });
    rejects("SkyClouds::cover", [](auto& s) { s.clouds.cover = 2; });
    rejects("SkyClouds::height", [](auto& s) { s.clouds.height = 0; });
    rejects("SkyClouds::thickness", [](auto& s) { s.clouds.thickness = 0; });
    rejects("SkyClouds::density", [](auto& s) { s.clouds.density = 11; });
    rejects("SkyClouds::heaps", [](auto& s) { s.clouds.heaps = -1; });
    rejects("SkyClouds::size", [](auto& s) { s.clouds.size = 2; });
    rejects("SkyClouds::groups", [](auto& s) { s.clouds.groups = 2; });
    rejects("SkyClouds::streets", [](auto& s) { s.clouds.streets = -1; });
    rejects("SkyClouds::rolls", [](auto& s) { s.clouds.rolls = 2; });
    rejects("SkyClouds::ragged", [](auto& s) { s.clouds.ragged = 2; });
    rejects("SkyClouds::shear", [](auto& s) { s.clouds.shear = 3; });
    rejects("SkyClouds::rain", [](auto& s) { s.clouds.rain = -1; });
    rejects("SkyClouds::snow", [](auto& s) { s.clouds.snow = 2; });
    rejects("SkyClouds::wind", [=](auto& s) { s.clouds.wind.y = nan; });
    rejects("SkyClouds::ceiling", [](auto& s) { s.clouds.ceiling = 100; });
    rejects("SkyStorm::x", [=](auto& s) { s.clouds.storms[1].x = inf; });
    rejects("SkyStorm::radius", [](auto& s) { s.clouds.storms[3].radius = 1e6f; });
    rejects("SkyStorm::age", [](auto& s) { s.clouds.storms[0].age = 2; });
    rejects("SkyStorm::anvil", [](auto& s) { s.clouds.storms[0].anvil = -1; });
    rejects("SkyStorm::rain", [](auto& s) { s.clouds.storms[0].rain = 1000; });
    rejects("SkyStorm::flashes must", [](auto& s) { s.clouds.storms[0].flashes = 61; });
    rejects("SkyStorm::flashes of all storms", [](auto& s) {
        for (auto& storm : s.clouds.storms)
            storm.radius = 5000, storm.flashes = 20;
    });
}

void positions() {
    // The worked example of Reda and Andreas, Solar Position Algorithm for Solar Radiation Applications (NREL, 2008):
    // 17 October 2003, 12:30:30 at seven hours before universal time. Zenith angle 50.11162, azimuth 194.34024 degrees.
    // Its air is thinner, which moves the sun by 0.004 degrees.
    const auto nrel = placeSky({.latitude = 39.742476, .longitude = -105.1786}, {.year = 2003, .month = 10, .day = 17, .hour = 19 + 30.5 / 60});
    near(altitude(nrel.sun), 90 - 50.11162, .02, "height of the sun after NREL");
    near(compass(nrel.sun), 194.34024, .02, "compass direction of the sun after NREL");
    // Meeus, Astronomical Algorithms, example 25.a: 13 October 1992, 0 hours. Right ascension 198.38083, declination
    // -7.78507 degrees. From the place below it the sun is at the zenith.
    const auto below = [](double ascension, double declination, SkyTime time) {
        const auto at = placeSky({.latitude = 90, .longitude = 0}, time); // At the pole the spring point is all that turns.
        return placeSky({.latitude = declination, .longitude = ascension - double(at.starTurn) * degrees}, time);
    };
    expect(altitude(below(198.38083, -7.78507, {1992, 10, 13, 0}).sun) > 89.97, "the sun after Meeus 25.a");
    // Example 47.a: 12 April 1992, 0 hours. The moon at 134.688470, 13.768368 degrees.
    const auto moon = below(134.688470, 13.768368, {1992, 4, 12, 0});
    expect(altitude(moon.moon) > 89.6, "the moon after Meeus 47.a: " + std::to_string(altitude(moon.moon)));
    // Example 48.a: the lit share of its disc then is 0.6786.
    near(moon.moonLit, .6786, .005, "the lit share of the moon after Meeus 48.a");
    // Example 12.a: sidereal time of Greenwich on 10 April 1987, 0 hours: 13h 10m 46.3668s.
    near(placeSky({.latitude = 0, .longitude = 0}, {1987, 4, 10, 0}).starTurn * degrees, 15 * (13 + 10 / 60. + 46.3668 / 3600), .002,
         "sidereal time after Meeus 12.a");
    // The pole star's place, and a scene that is turned.
    const auto turned = placeSky({.latitude = 47, .longitude = 8, .north = {1, 0, 0}}, {});
    near(altitude(turned.pole), 47, 1e-3, "the pole stands as high as the latitude");
    near(turned.pole.x, std::cos(47 / degrees), 1e-5, "the pole stands in the north of the scene");
    const auto plain = placeSky({}, {});
    near(turned.sun.x, -plain.sun.z, 1e-5, "north turns the sun with it");
    near(turned.sun.z, plain.sun.x, 1e-5, "and east stays to its right");
    // An hour over the end of a day is an hour of the next one.
    const auto late = placeSky({}, {2026, 12, 31, 25}), next = placeSky({}, {2027, 1, 1, 1});
    expect(glm::length(late.sun - next.sun) < 1e-6f, "hours run over the end of the year");
    // No value jumps over a whole day, including where atmospheric refraction ends below the
    // horizon.
    glm::vec3 lastSun{}, lastMoon{};
    for (int i = 0; i <= 1440; ++i) {
        const auto b = placeSky({}, {2026, 12, 26, i / 60.});
        near(glm::length(b.sun), 1, 1e-5, "a unit direction");
        if (i)
            expect(glm::length(b.sun - lastSun) < .008f && glm::length(b.moon - lastMoon) < .008f, "a minute moves the sky by a quarter of a degree");
        lastSun = b.sun, lastMoon = b.moon;
    }
    for (const SkyTime wrong : {SkyTime{2026, 13, 1, 0}, SkyTime{2026, 1, 0, 0}, SkyTime{2026, 1, 1, NAN}})
        try {
            (void)placeSky({}, wrong);
            expect(false, "rejects a wrong date");
        } catch (const std::invalid_argument& e) {
            expect(std::string(e.what()).starts_with("SkyTime::"), "the message names SkyTime");
        }
}

void light() {
    OpenSky sky;
    sky.sun = {0, 1, 0};
    const auto noon = openSkyLight(sky, 0);
    expect(!noon.moon && noon.direction == glm::vec3(0, 1, 0), "the sun lights the day");
    // Optical depth straight up at 540 nm: molecules .1046, haze (3/80-.0116)*1.2*1.024, its share above .032*1.024,
    // dust .0048, ozone .0249. Green sees hardly anything else.
    near(noon.radiance.y / sky.sunlight, std::exp(-(12.287e-3 * 8.515 + (.0259 * 1.2 + .004 * 8) * 1.024 + .0006 * 8 + 1.661e-3 * 15)), .025,
         "light of the zenith sun");
    const auto above = openSkyLight(sky, 9000).radiance;
    expect(noon.radiance.z / above.z < noon.radiance.y / above.y && noon.radiance.y / above.y < noon.radiance.x / above.x, "the air takes blue first");
    expect(above.x > noon.radiance.x && above.z > noon.radiance.z, "there is more light above");
    // The day ends without a step, the moon fades in from darkness, and the light never comes from both.
    sky.moon = {.3f, .9f, 0};
    glm::vec3 last{0};
    bool moon = false;
    float darkest = 1e9f, latest = 0;
    for (int i = 0; i <= 4000; ++i) {
        const double a = (30 - i * .015) / degrees;
        sky.sun = {float(std::cos(a)), float(std::sin(a)), 0};
        const auto l = openSkyLight(sky, 2);
        if (i)
            expect(glm::length(l.radiance - last) < .01f * sky.sunlight, "no step in the light at " + std::to_string(a * degrees));
        if (l.moon && !moon)
            darkest = std::max(l.radiance.x, last.x);
        expect(!(moon && !l.moon), "the sun does not come back");
        moon = l.moon, last = l.radiance;
        latest = l.radiance.x;
    }
    expect(moon && darkest < 1e-3f, "the moon takes over in the dark");
    expect(latest > 0 && latest < 1e-5f * sky.sunlight, "and is as faint as on earth");
    sky.moonlight = 1000;
    near(openSkyLight(sky, 2).radiance.x / latest, 1000, 1, "moonlight raises it");
    sky.sun = {0, -1, 0}, sky.moon = {0, -1, .1f};
    expect(openSkyLight(sky, 0).radiance == glm::vec3(0), "nothing shines through the ground");
    near(detail::moonPhase(0), 1, 1e-6, "a full moon");
    near(detail::moonPhase(detail::skyPi / 2), .091, .003, "a half moon gives a tenth");
    for (const float y : {-500.f, 0.f, 15000.f, 99999.f, 5e5f})
        for (const float up : {-1.f, -.01f, 0.f, .01f, 1.f}) {
            sky.sun = {.3f, up, .2f};
            const auto l = openSkyLight(sky, y);
            expect(std::isfinite(l.radiance.x + l.radiance.y + l.radiance.z) && glm::all(glm::greaterThanEqual(l.radiance, glm::vec3(0))),
                   "a finite light at any height");
        }
}

// The air against measured and published numbers. The haze of the table has an optical depth of .1 at 550 nm.
void air() {
    using namespace detail;
    // The standard atmosphere of 1976, as shares of the density at the sea.
    for (const auto [height, share] : {std::pair{0., 1.}, {5., .601}, {10., .338}, {20., .0726}, {30., .0150}, {40., .00326}, {60., 2.53e-4}, {80., 1.51e-5}})
        near(airDensity(height) / share, 1, .055, "air at " + std::to_string(height) + " km");
    double column = 0;
    for (int i = 0; i < 10000; ++i)
        column += airDensity(.01 * i + .005) * .01;
    near(column, 8.515, .002, "the column of air");
    AirNumbers a;
    a.hazeLoss = .1 / 1.2 * hazeWaves(1.3);
    a.haze = .92 * a.hazeLoss;
    // Sunlight at the sea by the height of the sun: thousands of lux facing it and its colour, from 41 wavelengths.
    struct { double height, lux, x, y; } const table[]{{60, 102.6, .338, .347}, {30, 85.3, .349, .358}, {15, 57.3, .373, .379}, {8, 29.6, .414, .405}, {4, 9.0, .479, .426}, {2, 1.66, .545, .420}};
    for (const auto& row : table) {
        const auto light = airBeam(a, .002, std::sin(row.height / degrees), sunRadius);
        const glm::dvec3 c{glm::dot(skyMeter[0], light), glm::dot(skyMeter[1], light), glm::dot(skyMeter[2], light)};
        const glm::dvec3 xyz{glm::dot(glm::dvec3(.4124, .3576, .1805), c), glm::dot(skyLuma, c), glm::dot(glm::dvec3(.0193, .1192, .9505), c)};
        const double all = xyz.x + xyz.y + xyz.z;
        const auto at = " with the sun at " + std::to_string(int(row.height)) + " degrees";
        near(xyz.y * sunLux / 1000 / row.lux, 1, .05, "sunlight" + at);
        near(xyz.x / all, row.x, .006, "red of sunlight" + at);
        near(xyz.y / all, row.y, .006, "green of sunlight" + at);
    }
    // Sun and sky together on a white card that lies on the ground, with the sun at 45 degrees: measured in the player at
    // the three wavelengths. It is as cool as in a photograph, and neither green nor magenta.
    const auto card = skyColour({1.00931, 0.99897, 0.96296});
    near(2 * card.y / (card.x + card.z), 1, .01, "a white card at noon is neither green nor magenta");
    near(card.x / card.z, .92, .01, "a white card at noon is a little cool");
    const auto noon = skyColour(airBeam(a, .002, std::sin(45 / degrees), sunRadius));
    expect(noon.x > noon.y && noon.y > noon.z && noon.x / noon.z < 1.2, "sunlight at noon is a little warm");
    const auto white = skyColour(glm::dvec3(1));
    near(glm::dot(white, skyLuma), 1, 1e-3, "sunlight has the luminance 1");
    expect(glm::all(glm::greaterThanEqual(skyColour({1, .01, 0}), glm::dvec3(0))), "the reddest light has no negative colour");
    near(glm::length(skyColour(skyWaves({.4, .7, .9})) - glm::dvec3(.4, .7, .9)), 0, 1e-9, "colours go there and back");
    // About 3% is left at the visibility distance. The air takes .0116 of the depth of 3.
    near(hazeLoss(20) + .0116, .15, 1e-9, "haze by visibility");
    expect(hazeLoss(1e4) == 0, "no haze in the clearest air");
    for (const double size : {.05, .1, .4, 1., 2., 3., 4., 10., 50.}) {
        const auto s = hazeShape(size);
        double sum = 0, forward = 0;
        for (int i = 0; i < 200000; ++i) { // Finer straight on, where fog has its peak.
            const double t = (i + .5) / 200000, angle = skyPi * t * t * t;
            const double share = phaseHaze(std::cos(angle), s) * 2 * skyPi * std::sin(angle) * skyPi * 3 * t * t / 200000;
            sum += share, forward += share * std::cos(angle);
        }
        near(sum, 1, 2e-3, "haze keeps the light, droplets of " + std::to_string(size));
        near(forward, hazeForward(s), 2e-3, "how far it goes on, droplets of " + std::to_string(size));
    }
    // Haze over land by Mie's theory, for sizes from .001 to 40 micrometres. One size alone sends twice as much to 10
    // degrees, and the sun stands in a wide grey veil.
    for (const auto [angle, share] : {std::pair{2., 2.10}, {5., .902}, {10., .592}, {15., .478}, {20., .373}, {40., .158}, {61., .0644}, {91., .0336}})
        near(phaseHaze(std::cos(angle / degrees), hazeShape(.4)) / share, 1, .23, "haze over land at " + std::to_string(angle));
    double last = 0;
    for (double size = .05; size < 50; size *= 1.01) {
        const double forward = hazeForward(hazeShape(size));
        expect(forward > last && forward - last < (last > 0 ? .01 : 1), "larger droplets scatter more straight on, without a step");
        last = forward;
    }
    near(skyLift(0) * 60, 29, .5, "the horizon is lifted by half a degree");
    near(skyLift(10) * 60, 5.4, .2, "and ten degrees by five minutes");
    near(skyLift(-.99999) / skyLift(-1.00001), 1, 5e-3, "without a step");
    near(moonShare * sunLux, .314, 1e-9, "lux of the full moon");
    expect(airThrough(a, 400, .5) == glm::dvec3(1), "nothing dims the sun in space");
    expect(airThrough(a, 400, SkyBall{6360, 100}.horizon(400) + .004).x < .9, "but the ring of air does");
}

void packing() {
    OpenSky sky;
    const auto f = gpu::detail::skyFrame(sky);
    near(f.molecules.z, 25.967e-3, 1e-5, "molecules per kilometre");
    near(f.hazeLoss.y, .0259 * std::pow(540 / 550., -1.3), 1e-6, "haze per kilometre");
    near(f.haze.y / f.hazeLoss.y, .94, 1e-6, "what it does not swallow");
    expect(f.stars[0].w == 0 && gpu::detail::skyStarCount(f, SkyTier::high) == 0, "no stars by day");
    sky.sun = {1, -.2f, 0};
    const auto night = gpu::detail::skyFrame(sky);
    near(night.stars[0].w * detail::sunLux / sky.sunlight, .25 * 2.54e-6, 1e-12, "a quarter of the lux of a star of magnitude 0");
    expect(gpu::detail::skyStarCount(night, SkyTier::high) > gpu::detail::skyStarCount(night, SkyTier::low), "more stars for a fast card");
    for (const auto tier : {SkyTier::low, SkyTier::medium, SkyTier::high}) {
        sky.tier = tier;
        expect(gpu::detail::skyFrame(sky).optics.z == (tier == SkyTier::low ? 0 : 1), "the faintest stars above the low tier alone");
    }
    sky.tier = OpenSky{}.tier;
    near(f.haze.w, 1.2, 1e-6, "haze height in kilometres");
    near(f.ground.w, 6360, 1e-3, "radius in kilometres");
    near(f.ozone.w, 25, 1e-6, "ozone height in kilometres");
    // The rows turn a direction to the system of the stars: Sirius (101.287, -16.716 degrees) stands where the
    // almanac puts it over Zurich on 26 December 2026 at 23 hours.
    const SkyPlace zurich{.latitude = 47.37, .longitude = 8.54};
    placeSky(sky, zurich, {2026, 12, 26, 23});
    const auto g = gpu::detail::skyFrame(sky);
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j)
            near(glm::dot(glm::vec3(g.stars[i]), glm::vec3(g.stars[j])), i == j, 1e-5, "the turn of the stars is a rotation");
    const glm::dvec3 star{std::cos(-16.716 / degrees) * std::cos(101.287 / degrees), std::cos(-16.716 / degrees) * std::sin(101.287 / degrees),
                          std::sin(-16.716 / degrees)};
    const auto seen = glm::vec3(g.stars[0]) * float(star.x) + glm::vec3(g.stars[1]) * float(star.y) + glm::vec3(g.stars[2]) * float(star.z);
    const double hour = double(sky.starTurn) * degrees - 101.287, lat = 47.37 / degrees, dec = -16.716 / degrees;
    near(altitude(seen), std::asin(std::sin(lat) * std::sin(dec) + std::cos(lat) * std::cos(dec) * std::cos(hour / degrees)) * degrees, .01,
         "height of Sirius");
    near(seen.x, -std::cos(dec) * std::sin(hour / degrees), 1e-4, "Sirius moves from east to west");
    // A place centimetres above the sea keeps its height.
    const auto ball = detail::skyBall(sky.air);
    near(ball.height(.0005, 0, .01), .0005 + .01 * .01 / (2 * 6360), 1e-9, "height along a level ray");
    near(ball.toTop(0, 1), 100, 1e-9, "the end of the air");
    gpu::detail::FogBasis view{{5, 1500, 7}, {0, 0, -1}, {1, 0, 0}, {0, 1, 0}, false};
    auto v = f;
    sky.air.seaLevel = 500;
    gpu::detail::skyView(v, sky, view, nullptr, {640, 480}, {.25f, -.25f}, {0, 0}, .016f, 70000, 2);
    // The faintest stars fade in a picture that is too wide for its pixels, by the pixel in its middle.
    const auto faintest = [&](float fov, unsigned width, unsigned height, SkyTier tier) {
        const float t = std::tan(glm::radians(fov) / 2);
        gpu::detail::FogBasis eye = view;
        eye.right = {t * float(width) / float(height), 0, 0}, eye.up = {0, t, 0};
        sky.tier = tier;
        auto one = gpu::detail::skyFrame(sky);
        gpu::detail::skyView(one, sky, eye, nullptr, {width, height}, {0, 0}, {0, 0}, .016f, 1, 1);
        sky.tier = OpenSky{}.tier;
        return one.optics.z;
    };
    near(faintest(74, 1920, 1080, SkyTier::medium), 1, 1e-6, "all of them in a wide picture of full size");
    const float some = faintest(74, 1280, 720, SkyTier::medium);
    expect(some > .2f && some < .9f && faintest(100, 960, 540, SkyTier::high) == 0, "fewer in a small one and none in a tiny one");
    expect(faintest(40, 1920, 1080, SkyTier::low) == 0, "none on the low tier");
    view.orthographic = true; // Its size is one in metres, and all its pixels have the same direction.
    expect(faintest(40, 1920, 1080, SkyTier::high) == 0, "none in a parallel view, however small");
    view.orthographic = false;
    near(v.eye.w, 1, 1e-6, "height above the sea");
    expect(v.previousEye.w == 0 && glm::vec3(v.previousForward) == view.forward, "a first frame has no history");
    near(v.clock.z, 70000 % 65536, 0, "the frame number wraps");
}

// The sky light in slices: every tile once, no step in the light on surfaces, and idle when nothing changes.
void slices() {
    using gpu::detail::SkyPace, gpu::detail::skyKey, gpu::detail::skySlices, gpu::detail::skyTiles;
    OpenSky sky;
    const auto turn = [&](double height) { sky.sun = {float(std::cos(height / degrees)), float(std::sin(height / degrees)), 0}; };
    turn(40);
    SkyPace pace;
    // Track the values through the three atlases: what a surface would receive of light times
    // exposure.
    std::array<double, 3> atlas{};
    std::array<unsigned, 3> tiles{};
    unsigned work = 0;
    double seen = 0;
    const auto frame = [&](float gain, bool cut = false) {
        const auto key = skyKey(sky, 2);
        const auto s = pace.step(key, gain, cut);
        if (s.whole)
            atlas[s.next] = key.glow * gain, tiles[s.next] = 0;
        expect(s.first == tiles[s.next] || !s.count, "tiles follow each other");
        tiles[s.next] += s.count;
        work += s.count + s.whole;
        if (s.blend) {
            expect((s.olderShare == 0 || tiles[s.older] == skyTiles) && tiles[s.newer] == skyTiles, "only complete atlases show");
            seen = (atlas[s.older] * s.olderShare + atlas[s.newer] * s.newerShare) / s.scale;
        }
        return s;
    };
    const auto first = frame(2);
    expect(first.whole && first.count == skyTiles && first.newerShare == 1 && first.scale == 2, "a first frame works out all");
    work = 0;
    for (int i = 0; i < 30; ++i)
        expect(!frame(2).blend, "an unchanged sky rests");
    expect(work == 0, "and costs nothing");
    // A sun that sinks by a degree a second, seen with an exposure that follows it.
    double before = seen;
    for (int i = 0; i < 1500; ++i) {
        turn(40 - i / 60.);
        const auto s = frame(2 + .01f * float(i));
        expect(s.count <= 2 && !(s.whole && s.count), "a frame has a small share of the work");
        if (i > 0)
            expect(std::abs(seen / before - 1) < .01, "no step in the light, frame " + std::to_string(i));
        before = seen;
    }
    near(seen / skyKey(sky, 2).glow, 1, .02, "and it follows the sun");
    for (unsigned i = 0; i < 3 * skySlices; ++i)
        frame(17);
    near(seen / skyKey(sky, 2).glow, 1, 1e-4, "it ends exact");
    work = 0;
    frame(17);
    expect(work == 0, "and rests again");
    turn(-10);
    const auto jump = frame(17);
    expect(jump.whole && jump.count == skyTiles, "a jump of the sun is there at once");
    near(seen / skyKey(sky, 2).glow, 1, 1e-4, "with its light");
    turn(-10.5);
    expect(frame(17, true).count == skyTiles, "a cut to another light is there at once");
    expect(frame(17, true).count == 0, "a cut in the same light needs no work");
    // Fast days and extreme exposures stay finite.
    for (int i = 0; i < 4000; ++i) {
        turn(i * 1.7);
        const auto s = frame(std::pow(10.f, float(i % 17) - 8));
        expect(std::isfinite(s.olderShare) && std::isfinite(s.newerShare) && s.scale > 0, "finite shares");
    }
}

void tiers() {
    using enum raysynapse::render::SkyTier;
    gpu::detail::SkyTiers one;
    expect(one.choose(0, medium, false) == medium && one.choose(1, low, false) == medium && one.choose(0, medium, false) == medium, "a target has the tier of the window");
    expect(one.choose(1, off, false) == off && one.choose(0, medium, false) == medium, "or no sky");
    expect(one.choose(1, high, false) == medium && one.choose(0, high, true) == medium, "a frame that has recorded a view keeps its tier");
    expect(one.choose(1, high, false) == high && one.choose(0, high, true) == high, "and the next frame has the new one");
    gpu::detail::SkyTiers first;
    expect(first.choose(2, low, false) == low && first.choose(0, medium, true) == low, "a target may draw first");
    expect(first.choose(2, low, false) == medium && first.choose(0, medium, true) == medium, "and follows the window from the next frame on");
    unsigned views = 0;
    while (first.choose(2, low, false) != low && views < 1000)
        ++views;
    expect(views > 30 && views < 100, "a target decides once no window draws any more");
    expect(first.choose(3, high, false) == low && first.choose(2, low, false) == low && first.choose(3, high, false) == low, "and only one of them");
}

// Every backend recreates an image when its entry in the list changes. A window at medium and a small view beside it
// that requests low must change none. Without SkyTiers they do, which is the negative control.
void sharedPictures() {
    using namespace gpu::detail;
    using raysynapse::render::SkyTier;
    const auto changes = [](bool shared, bool batched, bool weather = false) {
        OpenSky from;
        from.clouds.cover = .5f, from.highClouds.cirrus = .4f;
        auto to = from, sky = from;
        to.clouds.cover = .9f;
        raysynapse::render::Perspective camera{{0, 0, 0}, {0, 0, -1}, 1.f, 16.f / 9.f, .1f, 1000.f};
        camera.eye = {0, 2, 0};
        SkyWork work;
        work.track = SkyTrack(2), work.clouds = CloudWork(2);
        SkyTiers tiers;
        std::vector<SkyItem> had;
        int count = 0;
        bool seen = true;
        for (int frame = 0; frame < (weather ? 700 : 40); ++frame)
            for (const unsigned slot : {1u, 0u}) {
                const auto asked = slot ? SkyTier::low : SkyTier::medium;
                const double time = sky.time + (slot ? 1 / 60. : 0);
                sky = raysynapse::render::blend(from, to, weather ? std::clamp((frame - 200) / 300.f, 0.f, 1.f) : 0.f);
                sky.time = time;
                sky.tier = shared ? tiers.choose(slot, asked, batched && slot == 0) : asked;
                SkyWork::Inputs in{.size = slot ? glm::uvec2(320, 180) : glm::uvec2(960, 540), .cut = work.clouds.arrives(slot)}; // As in the pipeline.
                in.ready = true;
                work.plan(slot, sky, camera, in);
                seen &= frame < 30 || work.clouds.on;
                const auto& items = work.clouds.items;
                for (std::size_t i = 0; frame >= 30 && i < items.size(); ++i)
                    count += !had[i].same(items[i]);
                had = items;
            }
        expect(seen, "both views have clouds");
        return count;
    };
    expect(changes(true, false) == 0 && changes(true, true) == 0, "ten frames with a second view of another tier make no picture again");
    expect(changes(false, false) >= 20, "which each view of its own tier would do");
    // The next clouds have 7 pictures. The mix has 9 for both views, which are given back in the end.
    const int changed = changes(true, false, true);
    expect(changed == 7 + 9 + 9, "a change of weather makes each of its pictures once: " + std::to_string(changed));
}

// Clouds that a host removes fade out over seconds. After a cut they are gone and do not return.
void clearing() {
    using namespace gpu::detail;
    for (const bool cut : {false, true}) {
        const std::string called = cut ? "behind a cut " : "in play ";
        OpenSky sky;
        sky.tier = raysynapse::render::SkyTier::medium, sky.clouds.cover = .6f;
        raysynapse::render::Perspective camera{{0, 0, 0}, {0, 0, -1}, 1.f, 16.f / 9.f, .1f, 1000.f};
        camera.eye = {0, 2, 0};
        SkyWork work;
        work.track = SkyTrack(1), work.clouds = CloudWork(1);
        int seen = 0;
        bool even = true, gone = false, back = false, light = false;
        float share = 0;
        for (int frame = 0; frame < 1200; ++frame) {
            const bool now = frame == 200;
            if (now)
                sky.clouds = {};
            sky.time = frame / 60.;
            SkyWork::Inputs in{.size = {960, 540}, .cut = (cut && now) || work.clouds.arrives(0)};
            in.ready = work.clouds.wants(sky); // As every backend requests it.
            work.plan(0, sky, camera, in);
            const auto& clouds = work.clouds;
            if (frame == 199)
                expect(clouds.on && clouds.carried().x == 1, called + "clouds stand first");
            if (frame < 200)
                continue;
            seen += clouds.on, back |= gone && clouds.on, gone |= !clouds.on;
            light |= gone && work.now.shine.whole; // Mirrors and walls would keep the clouds without it.
            even &= !clouds.on || clouds.over.spot.w - share < .006f;
            share = clouds.on ? clouds.over.spot.w : 0;
            expect(!clouds.coming, called + "a clear sky waits for no clouds");
        }
        expect(cut ? seen == 0 : seen > 240 && seen < 600, called + "clouds are seen for " + std::to_string(seen) + " more frames");
        expect(even && gone && !back, called + "they leave evenly and stay away");
        expect(light, called + "the light of the sky is worked out again without them");
        expect(std::ranges::none_of(work.clouds.items, [](const SkyItem& i) { return i.wanted(); }), called + "their memory is given back");
    }
}

void track() {
    gpu::detail::SkyTrack track(4);
    OpenSky sky;
    raysynapse::render::Perspective camera{{0, 0, 0}, {0, 0, -1}, 1.f, 16.f / 9.f, .1f, 1000.f};
    const auto step = [&](unsigned slot) { return track.step(slot, sky, camera, {640, 360}, {0, 0}, 1, false); };
    const auto one = step(0);
    expect(one.air && one.drives && one.shine.count, "a first view works out everything");
    expect(one.frame.previousEye.w == 0, "without a history");
    const auto two = step(2);
    expect(!two.air && !two.drives && !two.shine.blend, "a target reads the light of the window");
    expect(two.shine.newerShare == one.shine.newerShare && two.shine.newer == one.shine.newer && two.shine.scale == one.shine.scale, "with the shares of the window");
    sky.time = .02f;
    const auto three = step(0);
    expect(three.frame.previousEye.w == 1 && three.frame.clock.z == 1, "the window has its own history");
    near(three.frame.clock.y, .02, 1e-6, "and its own time step");
    sky.time = 86400 * 60 + 7.25; // Two months later.
    (void)step(0);
    sky.time += 1. / 60;
    const auto late = step(0);
    near(late.frame.clock.x, 7.25 + 1. / 60, 1e-5, "the clock starts again each hour");
    near(late.frame.clock.y, 1. / 60, 1e-6, "and no step is lost after months");
    sky.air.visibility = 9000;
    expect(step(2).air, "other air needs other tables");
    expect(!step(0).air, "once");
    // Repeated scattering starts afresh with a jump of the air, follows a small change and then settles.
    const auto turns = [&] { return step(0).turns; };
    gpu::detail::SkyTrack fresh(1);
    expect(fresh.step(0, sky, camera, {64, 64}, {0, 0}, 1, false).turns == 3, "the first table takes three turns");
    for (int i = 0; i < 140; ++i)
        (void)step(0);
    expect(turns() == 0, "a settled table rests");
    sky.air.visibility *= 1.02f;
    expect(turns() == 1, "weather takes a turn in each frame");
    unsigned more = 0;
    std::array<unsigned, gpu::detail::skyAgainParts> parts{};
    for (int i = 0; i < 140; ++i) {
        const auto s = step(0);
        more += s.turns;
        if (s.turns)
            parts[std::size_t(s.frame.work.y)] += unsigned(s.frame.work.z);
    }
    expect(more == 4 * parts.size() && std::ranges::all_of(parts, [](unsigned n) { return n == 4; }), "and a few after it, each part as often as the others");
    // The first light comes from an unsettled table. A static sky gets it once more from the settled one.
    gpu::detail::SkyTrack still(1);
    unsigned whole = 0, tiles = 0, latest = 0;
    for (unsigned i = 0; i < 300; ++i) {
        const auto s = still.step(0, sky, camera, {64, 64}, {0, 0}, 1, false);
        whole += s.shine.whole, tiles += s.shine.count;
        expect(i == 0 || s.shine.count <= 2, "in small parts");
        if (s.turns || s.shine.whole || s.shine.blend)
            latest = i;
    }
    expect(whole == 2 && tiles == 2 * gpu::detail::skyTiles, "the light of a still sky is made twice");
    expect(latest < 2 * gpu::detail::skyAgainParts + 3 * gpu::detail::skySlices, "and then it rests, but at " + std::to_string(latest));
    // The milky way is drawn once, at the first nightfall.
    unsigned strips = 0;
    sky.sun = {1, -.3f, 0};
    for (int i = 0; i < 80; ++i) {
        const auto s = step(0);
        expect(s.strips <= 1 && (s.strip + s.strips) * gpu::detail::skyGalaxyStrip <= s.galaxy.y, "one strip in a frame");
        strips += s.strips;
    }
    const auto rows = [](SkyTier tier) { return gpu::detail::skyGalaxySize(tier).y / gpu::detail::skyGalaxyStrip; };
    expect(strips == rows(sky.tier), "all of the milky way");
    expect(gpu::detail::SkyTrack(1).step(0, sky, camera, {64, 64}, {0, 0}, 1, false).strips == rows(sky.tier), "at once in a first frame");
    const auto before = sky.tier;
    for (const auto tier : {SkyTier::low, SkyTier::medium, SkyTier::high}) {
        const auto size = gpu::detail::skyGalaxySize(tier);
        expect(size.x % 8 == 0 && size.y % gpu::detail::skyGalaxyStrip == 0, "whole strips");
        if (size == gpu::detail::skyGalaxySize(sky.tier))
            continue;
        sky.tier = tier;
        strips = 0;
        for (int i = 0; i < 40; ++i) {
            const auto s = step(0);
            expect(s.galaxy == size, "a picture of the size for this quality");
            strips += s.strips;
        }
        expect(strips == rows(tier), "and drawn again when that changes");
    }
    sky.tier = before;
    sky.sun = {.45f, .8f, .4f};
    gpu::detail::SkyTrack alone(4);
    unsigned drove = 0;
    for (int i = 0; i < 40; ++i)
        drove += alone.step(3, sky, camera, {64, 64}, {0, 0}, 1, false).drives;
    expect(drove == 40, "without a window a target lights the scene from its first frame on");
}

// Haze, fog, smoke and probes get the light of the sky from csShine. The lobes hold it exposed as it was in the frame that made
// them, and the shares take that out again, so each view of a frame must get the same light, whatever its own exposure is.
void sharedLight() {
    using namespace gpu::detail;
    for (const bool night : {false, true}) {
        const std::string when = night ? " at night" : " by day";
        const float open = night ? 32768.f : .6f; // Exposure +15 and -0.7.
        OpenSky sky;
        sky.sun = night ? glm::vec3(.3f, -.5f, 0) : glm::vec3(.45f, .8f, .4f);
        raysynapse::render::Perspective window, target;
        window.eye = {0, 2, 0}, target.eye = {30, 60, 5};
        SkyWork work;
        work.track = SkyTrack(3), work.clouds = CloudWork(3);
        std::array<float, 3> lobes{}; // What light of one leaves in them.
        const auto light = [&](unsigned slot, float gain, bool cut = false) {
            work.plan(slot, sky, slot ? target : window, {.size = {640, 360}, .gain = gain, .cut = cut});
            const auto& now = work.light.back();
            if (work.now.shine.whole)
                lobes[work.now.shine.next] = gain;
            return (lobes[std::size_t(now.turns.y)] * now.blend.x + lobes[std::size_t(now.turns.z)] * now.blend.y) * now.blend.z;
        };
        near(light(1, open, true), 1, 1e-3, "a target before the first frame of the window has light" + when);
        near(light(0, open, true), 1, 1e-3, "and so has the window after it" + when);
        // Targets on both sides of the window, each with an exposure of its own, while the sun moves and the light is renewed.
        int renewed = 0;
        float least = 2, most = 0;
        for (int frame = 0; frame < 200; ++frame) {
            sky.sun = glm::normalize(sky.sun + glm::vec3(.0005f, 0, .001f));
            const float moving = open * (1 + .5f * std::sin(.05f * float(frame)));
            for (const auto& [slot, gain] : {std::pair(1u, 3 * open), std::pair(0u, moving), std::pair(2u, open / 8)}) {
                const float now = light(slot, gain);
                const auto& shine = work.now.shine;
                least = std::min(least, now), most = std::max(most, now);
                renewed += slot == 0 && shine.whole;
                expect(slot == 0 || !(shine.whole || shine.count || shine.blend), "a target beside a window renews nothing");
            }
        }
        expect(renewed > 5, "the window has renewed the light while the sun moved" + when);
        expect(least > .97f && most < 1.03f, "each view gets the light of the sky once" + when + ", but " + std::to_string(least) + " to " + std::to_string(most));
    }
}

// The maps of the low clouds lie around the camera in tiles. No cloud counts as made before every tile that a picture can
// read holds the air of its place, at the height of the clouds.
void cloudMaps() {
    using namespace gpu::detail;
    namespace render = raysynapse::render;
    struct Held {
        glm::dvec2 place{1e30};
        glm::vec3 rise{0};
        std::array<glm::vec4, 4> weather{};
    };
    for (const auto tier : {render::SkyTier::low, render::SkyTier::medium, render::SkyTier::high}) {
        const auto called = std::string("tier ") + std::to_string(int(tier)) + ": ";
        render::OpenSky sky;
        sky.tier = tier;
        sky.clouds.cover = 1;
        render::Perspective camera{{0, 0, 0}, {0, 0, -1}, 1.f, 16.f / 9.f, .1f, 1000.f};
        camera.eye = {0, 1.7f, -60};
        SkyWork work;
        const auto sizes = cloudSizes(tier);
        std::map<std::array<int, 4>, Held> tiles; // By item, layer and first texel.
        std::map<int, glm::uvec3> made;
        std::array<std::set<int>, 8> bodies; // The tiles of each volume of a storm that are there.
        std::array<float, 8> ages{};
        std::map<std::uint32_t, std::uint32_t> rays; // Which weather an item with the rays of a view shows.
        std::array<int, 2> lasts{};                  // Frames in both pictures.
        std::array<std::array<int, 16>, 2> shades{}; // Frames since each part of the shade of both weathers is new.
        int oldest = 0;
        // Errors: tiles read at other heights than they hold or as another weather, storms read before they were
        // complete, jumps, and rays of the other weather.
        int astray = 0, mixed = 0, early = 0, odd = 0, lost = 0;
        float share = 0, density = 0;
        std::uint32_t at = 0;
        const auto weatherOf = [](const CloudFrame& f) { return std::array{f.heaps, f.habit, f.sheet, f.weave}; };
        double beat = 1 / 60.;
        const auto step = [&](bool cut, bool ready = true) {
            sky.time += beat, sky.driftX += .2, sky.driftZ -= .1;
            SkyWork::Inputs in{.size = {640, 360}, .cut = cut || work.clouds.arrives(0)}; // As in the pipeline.
            in.ready = ready;
            work.plan(0, sky, camera, in);
            const auto& list = work.clouds.list;
            const auto fault = skyListFault(list, clouds::programs, work.clouds.items, CLOUD_GIVEN);
            expect(fault.empty(), called + "a list that runs: " + fault);
            for (const std::uint32_t item : {CLOUD_NEAR + 0u, CLOUD_NEAR + 1u, CLOUD_FAR + 0u, CLOUD_FAR + 1u, CLOUD_HIGH + 0u})
                if (auto& size = made[int(item)]; size != work.clouds.items[item].size) {
                    size = work.clouds.items[item].size;
                    std::erase_if(tiles, [&](const auto& held) { return held.first[0] == int(item); });
                }
            const auto read = [&](std::uint32_t from, auto& to) { std::memcpy(&to, list.constants.data() + from, sizeof(to)); };
            const unsigned layers = unsigned(sizes.stormLayers(1));
            for (auto& shade : shades)
                for (int& age : shade)
                    ++age;
            for (const auto& p : list.before) {
                if (p.program == CLOUD_MAKE_SHADOW) {
                    CloudLamp lamp;
                    read(p.uses[6].id, lamp);
                    auto& shade = shades[p.uses[3].id - CLOUD_NEAR];
                    const int rows = p.groups.y * 8, one = int(cloudShadowSide) / 16;
                    for (int k = 0; k < rows / one; ++k)
                        shade[std::size_t(int(lamp.part.x) / one + k)] = 0;
                }
                if (p.program == SkyPass::COPY && p.uses[1].id >= CLOUD_STORMS && p.uses[1].id <= CLOUD_STORMS_MORE) {
                    const auto was = bodies;
                    const auto old = ages;
                    for (unsigned k = 0; k < p.groups.z / layers; ++k)
                        bodies[p.origin.z / layers + k] = was[p.layer / layers + k], ages[p.origin.z / layers + k] = old[p.layer / layers + k];
                }
                if (p.program == CLOUD_MAKE_STORM) {
                    CloudFrame shape;
                    CloudTiles block;
                    read(p.uses[0].id, shape), read(p.uses[3].id, block);
                    for (int i = 0; i < block.size.y; ++i) {
                        const auto& t = block.tiles[std::size_t(i)];
                        const auto slot = std::size_t(shape.slots[int(t.w)]);
                        // Visible tiles of a storm must all have the same age.
                        if (bodies[slot].size() == std::size_t(CloudSchedule(sizes).stormTiles()) && std::abs(ages[slot] - shape.storms[std::size_t(2 * int(t.w))].w) > .05f)
                            bodies[slot].clear();
                        ages[slot] = shape.storms[std::size_t(2 * int(t.w))].w;
                        bodies[slot].insert(int(t.x) + 1000 * int(t.y) + 1000000 * int(t.z));
                    }
                }
                if (p.program != CLOUD_MAKE_NEAR && p.program != CLOUD_MAKE_FAR && p.program != CLOUD_MAKE_HIGH)
                    continue;
                CloudFrame shape;
                CloudTiles block;
                read(p.uses[0].id, shape), read(p.uses[3].id, block);
                for (int i = 0; i < block.size.y; ++i) {
                    const auto& t = block.tiles[std::size_t(i)];
                    tiles[{int(p.uses[4].id), block.size.z, int(t.x), int(t.y)}] = {glm::dvec2(t.z, t.w) + glm::dvec2(glm::ivec2(shape.unit)) * render::detail::cloudUnit,
                                                                                     {shape.nearRise.x - shape.heaps.y, shape.nearRise.y, shape.nearRise.z}, weatherOf(shape)};
                }
            }
            int seen = 0;
            for (const auto& p : list.after) {
                if (p.program == CLOUD_REBUILD) { // It continues with the rays of its own weather.
                    CloudLamp lamp;
                    read(p.uses[2].id, lamp);
                    const std::uint32_t set = (p.uses[4].id - CLOUD_VIEWS - CLOUD_PLACES) / CLOUD_NEXT;
                    lost += lamp.rebuilt.w > 0 && rays[p.uses[5].id] != set;
                    rays[p.uses[8].id] = set;
                    lasts[set] = lamp.rebuilt.w > 0 ? lasts[set] + 1 : 0;
                }
                if (p.program != CLOUD_MARCH)
                    continue;
                CloudFrame shape;
                read(p.uses[1].id, shape);
                const std::uint32_t set = p.uses[3].id - CLOUD_NEAR;
                if (seen++ == 0) {
                    const float now = work.clouds.over.spot.w;
                    if (!in.cut) // The blend is linear, and a set that follows another one is the one that was visible.
                        odd += set == at ? std::abs(now - share) > float(beat) / 3 + 1e-4f : share < 1 - float(beat) / 3 - 1e-4f;
                    share = now, density = shape.matter.x, at = set;
                }
                // All of a set that is seen is of one weather, and it is read at the heights where it was written.
                const glm::vec3 rise(shape.nearRise.x - shape.heaps.y, shape.nearRise.y, shape.nearRise.z);
                const Held* first = nullptr;
                for (const auto& [place, held] : tiles) {
                    const bool near = place[0] == int(CLOUD_NEAR + set), high = place[0] == int(CLOUD_HIGH) && place[1] == int(set);
                    if ((!near || shape.place.w <= 0) && place[0] != int(CLOUD_FAR + set) && !high)
                        continue;
                    astray += near && glm::distance(held.rise, rise) > .1001f;
                    first = first ? first : &held;
                    for (std::size_t i = 0; i < 4; ++i)
                        mixed += glm::any(glm::greaterThan(glm::abs(held.weather[i] - first->weather[i]), glm::vec4(.05f)));
                }
                astray += std::uint32_t(shape.maps.x) != set;
                for (int i = 0; i < 4; ++i)
                    early += shape.storms[std::size_t(2 * i)].z > 0 && bodies[std::size_t(shape.slots[i])].size() < std::size_t(CloudSchedule(sizes).stormTiles());
            }
            if (work.clouds.marched)
                lost += rays[work.clouds.picture[0]] != at || rays[work.clouds.picture[1]] != (seen > 1 ? 1 - at : at) || (share > 0 && (seen != 2 || lasts[1 - at] < 15));
        };
        // The share of the tiles that hold what belongs there.
        const auto right = [&] {
            const auto f = cloudFrame(sky, glm::dvec3(camera.eye), sizes, {sky.driftX, sky.driftZ});
            const glm::dvec2 eye = glm::dvec2(f.eye) + glm::dvec2(glm::ivec2(f.unit)) * render::detail::cloudUnit;
            int good = 0, all = 0;
            const auto map = [&](std::uint32_t item, int layer, double wide, int texels, int side) {
                const int n = texels / side;
                const double across = wide / n;
                for (int k = 0; k < n * n; ++k, ++all) {
                    const glm::dvec2 t = glm::floor(eye / across + .5) - double(n / 2) + glm::dvec2(k % n, k / n), slot = t - glm::floor(t / double(n)) * double(n);
                    const auto held = tiles.find({int(item), layer, int(slot.x) * side, int(slot.y) * side});
                    good += held != tiles.end() && glm::distance(held->second.place, t * across) < 1e-3 && glm::distance(held->second.weather[0], f.heaps) < .06f &&
                            (item != CLOUD_NEAR + at || held->second.rise.y == f.nearRise.y);
                }
            };
            for (int i = 0; i < sizes.boxes; ++i)
                map(CLOUD_NEAR + at, i, sizes.box * double(1 << i), sizes.columns, 32);
            map(CLOUD_FAR + at, 0, sizes.farWide, sizes.across, 64);
            map(CLOUD_FAR + at, 1, sizes.farWider, sizes.across, 64);
            map(CLOUD_HIGH, int(at), sizes.highWide, sizes.high, 64);
            return double(good) / all;
        };
        const auto wait = [&](const std::string& when) {
            int frames = 0;
            do
                step(false);
            while (work.clouds.coming && ++frames < 200);
            expect(!work.clouds.coming && right() > .95, called + when + " the tiles are there: " + std::to_string(right()) + " after " + std::to_string(frames) + " frames");
        };
        // Until the image shows the weather of the host: frames, and of those the ones during the transition.
        const auto change = [&](const std::string& when, int least = 320, int most = 400) {
            int frames = 0, over = 0;
            oldest = 0;
            do {
                step(false), ++frames, over += share > 0;
                for (const auto& shade : shades)
                    oldest = std::max(oldest, share > 0 ? *std::ranges::max_element(shade) : 0);
            } while ((over == 0 || share > 0 || right() < 1) && frames < 500);
            expect(right() == 1 && frames >= least && frames <= most && over >= 239 && over <= 274,
                   called + when + " the picture goes over: " + std::to_string(right()) + " after " + std::to_string(frames) + " frames, " + std::to_string(over) + " of them on the way");
            expect(oldest < 80, called + when + " the shade of both weathers follows the sun: " + std::to_string(oldest) + " frames behind");
        };
        const auto whole = [&](const std::string& when) {
            expect(astray == 0 && mixed == 0 && early == 0 && odd == 0 && lost == 0, called + when + " no picture shows two weathers side by side: " + std::to_string(astray) + ", " +
                                                                          std::to_string(mixed) + ", " + std::to_string(early) + ", " + std::to_string(odd) + ", " + std::to_string(lost));
            astray = mixed = early = odd = lost = 0;
        };
        const auto memory = [&] {
            std::uint64_t sum = 0;
            for (const auto& item : work.clouds.items)
                sum += item.bytes();
            return sum;
        };
        step(true, false); // The programs come later.
        for (int i = 0; i < 20; ++i)
            step(false, false);
        step(false);
        expect(work.clouds.arrives(0) && !work.clouds.on, called + "clouds of a sky that nobody has seen yet ask for a cut when their programs come");
        step(false);
        expect(!work.clouds.arrives(0) && work.clouds.marched && !work.clouds.coming && !work.clouds.grows && right() == 1 && density == 120, called + "and stand in it at once");
        for (int i = 0; i < 300; ++i)
            step(false);
        expect(right() == 1, called + "and they stay");
        const auto calm = memory();
        sky.clouds.thickness = 3200;
        change("when the clouds grow tall");
        expect(memory() > calm, called + "with a second set of maps");
        sky.clouds.rain = 4; // Scraps hang below the bases.
        change("when it begins to rain");
        whole("in new weather");
        // Continuously changing weather: one complete set after another.
        int sets = 0;
        for (int i = 0; i < 2400; ++i) {
            const float was = share, t = .5f - .5f * std::cos(float(i) / 300);
            sky.clouds.cover = 1 - .8f * t, sky.clouds.heaps = t, sky.clouds.height = 1500 + 900 * t;
            step(false);
            sets += was > 0 && share == 0;
        }
        expect(sets >= 2400 / 350, called + "endless change shows many weathers: " + std::to_string(sets));
        whole("in weather that never rests");
        // Back and forth, faster than a set is generated: the image stays between both, and then matches the host.
        for (int i = 0; i < 2400; ++i)
            sky.clouds.cover = i / 40 % 2 ? .2f : .8f, step(false);
        int settles = 0;
        while ((right() < 1 || share > 0) && settles < 900)
            step(false), ++settles;
        expect(settles <= 500, called + "weather that turned back and forth arrives after " + std::to_string(settles) + " frames");
        whole("in weather that turns back");
        // A slow change needs no second set.
        for (int i = 0; i < 400; ++i)
            step(false);
        bool second = false;
        for (int i = 0; i < 300; ++i)
            sky.clouds.cover += 1e-5f, step(false), second |= share > 0;
        expect(!second, called + "the maps follow a slow change by themselves");
        // It is released once the weather is stable.
        for (int i = 0; i < 4000; ++i)
            step(false);
        expect(memory() == calm, called + "the memory of the second set comes back: " + std::to_string(memory()) + " of " + std::to_string(calm));
        whole("at rest");
        // Storms have volumes of their own and come with the maps around them.
        const auto storms = [&] { return work.clouds.items[CLOUD_STORMS].bytes() + work.clouds.items[CLOUD_STORMS_MORE].bytes(); };
        const std::uint64_t each = sizes.bytes(1) - sizes.bytes(0);
        expect(storms() == 4, called + "no storm takes no memory");
        for (int many = 1; many <= 2; ++many) {
            sky.clouds.storms[std::size_t(many - 1)] = {.x = 19000.f * float(many) + sky.driftX, .z = -19000 + sky.driftZ, .radius = 4000, .age = .4f};
            int volumes = 0, frames = 0, over = 0;
            do {
                step(false);
                for (const auto& p : work.clouds.list.before)
                    volumes += p.program == CLOUD_MAKE_STORM ? int(p.groups.z) : 0;
                over += share > 0;
            } while (++frames < 500 && (over == 0 || share > 0));
            const int all = CloudSchedule(sizes).stormTiles();
            expect(volumes >= all && 2 * volumes < 5 * all, called + "one storm comes and the other one keeps its volume: " + std::to_string(volumes) + " tiles of " + std::to_string(all));
            expect(storms() == each * std::uint64_t(many), called + "memory of the storms: " + std::to_string(storms()));
        }
        whole("when storms come");
        // A storm with a life of seconds: each set has one age of it.
        for (int i = 0; i < 600; ++i) {
            for (auto& storm : sky.clouds.storms)
                storm.x += storm.radius > 0 ? .2 : 0, storm.z -= storm.radius > 0 ? .1 : 0;
            sky.clouds.storms[0].age = .4f + float(i) / 1200;
            step(false);
        }
        whole("in the life of a storm");
        const auto keep = [&](int frames) {
            for (int i = 0; i < frames; ++i) {
                for (auto& storm : sky.clouds.storms)
                    storm.x += storm.radius > 0 ? .2 : 0, storm.z -= storm.radius > 0 ? .1 : 0;
                step(false);
            }
        };
        keep(4200);
        expect(storms() == 2 * each, called + "and gives back what it took for that: " + std::to_string(storms()) + " of " + std::to_string(2 * each));
        whole("in a storm at rest");
        sky.clouds.storms = {};
        change("when the storms are gone");
        step(false);
        expect(storms() == 4, called + "their memory is free again");
        whole("when storms go");
        for (const double slower : {1 / 30., 1 / 20.}) {
            beat = slower, oldest = 0, sky.clouds.thickness += 400;
            for (int i = 0; i < 300; ++i) {
                step(false);
                for (const auto& shade : shades)
                    oldest = std::max(oldest, share > 0 ? *std::ranges::max_element(shade) : 0);
            }
            expect(right() == 1 && share == 0 && oldest > 16 && oldest < 80, called + "a slower game gets all of the next maps and their shade: " + std::to_string(oldest));
            whole("in a slower game");
        }
        beat = 1 / 60.;
        // A cut shows all of the new weather in its frame, also when a change is under way.
        sky.clouds.cover = .5f;
        for (int i = 0; i < 60; ++i)
            step(false);
        sky.clouds.height = 900, sky.clouds.storms[1] = {.x = 9000, .z = -20000, .radius = 4000};
        camera.eye.x += 20000;
        step(true);
        expect(!work.clouds.coming && right() == 1 && share == 0 && density == 120, called + "at once behind a cut to a place 20 km away: " + std::to_string(right()));
        whole("behind a cut");
        sky.clouds.storms = {};
        change("after a cut");
        camera.eye.z -= 20000;
        wait("after 20 km without a cut");
        sky.clouds.storms[3] = {.x = 9000, .z = -20000, .radius = 4000};
        for (int i = 0; i < 25; ++i)
            step(false);
        // Clouds that leave the sky fade out over time as well.
        sky.clouds = {};
        int frames = 0;
        do
            step(false), ++frames;
        while (work.clouds.marched && frames < 900);
        expect(frames > 290 && frames < 780, called + "clouds that go leave slowly: " + std::to_string(frames) + " frames");
        whole("at the end");
        // Skies from blend(), as a host uses it.
        auto fair = sky, storm = sky, pour = sky;
        fair.clouds = {}, fair.clouds.cover = .4f;
        storm.clouds = fair.clouds, storm.clouds.cover = .6f, storm.clouds.thickness = 3000;
        storm.clouds.storms[0] = {.x = -2000, .z = -19000, .radius = 4000, .age = .5f};
        pour.clouds = fair.clouds, pour.clouds.cover = 1, pour.clouds.heaps = .1f, pour.clouds.rain = 10, pour.clouds.height = 900;
        const auto go = [&](render::OpenSky a, const render::OpenSky& b, float t) {
            a.time = sky.time, a.driftX = sky.driftX, a.driftZ = sky.driftZ;
            sky = render::blend(a, b, t);
            step(false);
        };
        const auto arrives = [&](const std::string& when, int most) {
            int after = 0;
            while ((right() < .95 || share > 0) && after < 900) // The maps far away follow the wind more slowly.
                step(false), ++after;
            expect(after <= most, called + when + " the picture is there after " + std::to_string(after) + " frames");
            for (int i = 0; i < 400; ++i)
                step(false);
            expect(right() > .95 && share == 0, called + when + " and stays there: " + std::to_string(right()) + ", " + std::to_string(share));
            whole(when);
        };
        const auto begin = [&] { sky.clouds = fair.clouds, sky.change = {}, step(true), step(false); };
        constexpr int all = 300; // Frames of a change.
        begin();
        for (int i = 1; i <= all; ++i)
            go(fair, storm, float(i) / all);
        arrives("fair to storm", 100);
        begin();
        for (int i = 1; i <= all / 2; ++i)
            go(fair, storm, float(i) / all);
        for (int i = 0; i < 600; ++i)
            go(fair, storm, .5f);
        near(share, .5, .15, called + "a change that stops half way has the picture stop near it");
        for (int i = all / 2; i <= all; ++i)
            go(fair, storm, float(i) / all);
        arrives("a change that stopped and went on", 100);
        begin();
        for (int i = 1; i <= all / 2; ++i)
            go(fair, storm, float(i) / all);
        for (int i = 0; i < 2100; ++i)
            go(fair, storm, .5f);
        expect(right() == 1 && share == 0, called + "one that stops for good gets maps of its own");
        for (int i = all / 2; i <= all; ++i)
            go(fair, storm, float(i) / all);
        arrives("and one that goes on after that", 240);
        begin();
        for (int i = 1; i <= all * 6 / 10; ++i)
            go(fair, storm, float(i) / all);
        for (int i = all * 6 / 10; i >= 0; --i)
            go(fair, storm, float(i) / all);
        arrives("a change that turned round", 40);
        begin();
        for (int i = 1; i <= all * 6 / 10; ++i)
            go(fair, storm, float(i) / all);
        const auto turned = sky;
        for (int i = 1; i <= all; ++i)
            go(turned, fair, float(i) / all);
        arrives("a new blend back", 40);
        begin();
        for (int i = 1; i <= all / 2; ++i)
            go(fair, storm, float(i) / all);
        const auto half = sky;
        for (int i = 1; i <= all; ++i)
            go(half, pour, float(i) / all);
        arrives("a new goal half way", 320);
        begin();
        for (int i = 1; i <= all; ++i)
            if (i <= all / 5 || i > all * 4 / 5)
                go(fair, storm, float(i) / all);
        arrives("a change that jumps", 280);
        // A state saved during a transition shows that moment when it is loaded, and then
        // continues.
        const auto saved = render::blend(fair, storm, .5f);
        work.clouds = CloudWork(), tiles.clear(), made.clear(), bodies = {}, ages = {};
        sky = saved;
        step(true);
        expect(right() == 1 && share == 0 && density == 120, called + "a game that was saved on the way stands there at once");
        for (int i = all / 2; i <= all; ++i)
            go(fair, storm, float(i) / all);
        arrives("and then goes on", 250);
        // Different clouds one frame before the cut.
        sky.clouds.height += 300;
        step(false);
        tiles.clear();
        step(true);
        expect(!work.clouds.coming && right() == 1, called + "a cut a frame after other clouds makes every tile: " + std::to_string(right()));
        tiles.clear();
        step(true);
        expect(right() < .5, called + "and the next one keeps them: " + std::to_string(right()));
        expect(astray == 0, called + "tiles read at other heights than they hold: " + std::to_string(astray));
    }
}

// A sky from blend() has its destination. So the clouds move for nearly as long as the transition of the host takes,
// and end with it.
void cloudPace() {
    using namespace gpu::detail;
    namespace render = raysynapse::render;
    for (const int fps : {30, 60, 144}) {
        render::OpenSky a;
        a.tier = render::SkyTier::medium;
        a.clouds.cover = .5f, a.clouds.density = 1, a.clouds.thickness = 1000;
        auto b = a;
        b.clouds.density = 2, b.clouds.thickness = 3000; // The density passes from 1 to 2 as the share does.
        SkyWork work;
        double time = 0;
        const auto shown = [&](float share) {
            auto sky = render::blend(a, b, share);
            sky.time = time += 1. / fps;
            render::Perspective camera{{0, 0, 0}, {0, 0, -1}, 1.f, 16.f / 9.f, .1f, 1000.f};
            camera.eye = {0, 2, 0};
            SkyWork::Inputs in{.size = {640, 360}, .cut = work.clouds.arrives(0), .ready = true};
            work.plan(0, sky, camera, in);
            std::vector<float> density;
            for (const auto& p : work.clouds.list.after)
                if (p.program == CLOUD_MARCH) {
                    CloudFrame shape;
                    std::memcpy(&shape, work.clouds.list.constants.data() + p.uses[1].id, sizeof(shape));
                    density.push_back(shape.matter.x / 120 - 1);
                }
            return density.empty() ? -1 : glm::mix(density.front(), density.back(), work.clouds.over.spot.w);
        };
        const auto rest = [&](float share, float seconds) {
            float last = 0;
            for (int i = 0; i < int(seconds * float(fps)); ++i)
                last = shown(share);
            return last;
        };
        for (const auto& [seconds, gently] : {std::pair(5.f, false), std::pair(5.f, true), std::pair(20.f, false), std::pair(20.f, true)}) {
            const auto called = std::to_string(fps) + " frames a second, a change in " + std::to_string(int(seconds)) + (gently ? " s that begins gently: " : " s: ");
            near(rest(0, 10), 0, 1e-4, called + "at rest");
            std::vector<float> way;
            for (int i = 1; i <= int(seconds * float(fps)); ++i) {
                const float x = float(i) / (seconds * float(fps));
                way.push_back(shown(gently ? x * x * (3 - 2 * x) : x));
            }
            const float end = way.back();
            for (int i = 0; i < 3 * fps; ++i)
                way.push_back(shown(1));
            expect(end > (seconds > 5 ? .9f : .55f), called + "the picture arrives with the game: " + std::to_string(end));
            near(way.back(), 1, 1e-4, called + "and stays there");
            float most = 0, back = 0;
            int still = 0;
            for (std::size_t i = 1; i < way.size(); ++i) {
                back = std::max(back, way[i - 1] - way[i]), still += way[i] == way[i - 1] && i < std::size_t(seconds * float(fps));
                if (i >= std::size_t(fps))
                    most = std::max(most, way[i] - way[i - std::size_t(fps)]);
            }
            expect(back == 0, called + "it never goes back");
            expect(most < std::min(.34f, (gently ? 3 : 1.7f) / seconds), called + "no second has much more than its share: " + std::to_string(most));
            expect(float(still) < .45f * float(way.size()), called + "it moves most of the time: " + std::to_string(still) + " of " + std::to_string(way.size()) + " frames at rest");
        }
        // Forward, and back before it is complete.
        near(rest(0, 9), 0, 1e-4, "at rest again");
        for (int i = 0; i < 3 * fps; ++i)
            shown(float(i) / float(5 * fps));
        for (int i = 3 * fps; i > 0; --i)
            shown(float(i) / float(5 * fps));
        near(rest(0, 9), 0, 1e-4, "a change that turns back ends where it began");
        // A host that stops halfway sees the weather of that moment.
        for (int i = 0; i < 2 * fps; ++i)
            shown(float(i) / float(5 * fps));
        const float stops = rest(.4f, 5);
        expect(stops > 0 && stops < .5f, "one that stops has the picture stop before it: " + std::to_string(stops));
        near(rest(.4f, 5), stops, 1e-4, "and it stands still");
        near(rest(.4f, 25), .4f, 1e-3, "and gets its own maps in the end");
    }
}

// A browser may refuse a program with more bindings than these, while native adapters accept it.
void bindings() {
    using namespace gpu::detail;
    unsigned most = 0;
    for (const auto& program : clouds::programs) {
        const std::string name = std::string(program.name) + ": ";
        unsigned textures = 0, images = 0, buffers = 0, blocks = 0, uses = 0;
        std::set<int> numbers;
        std::set<std::pair<char, int>> registers;
        for (const auto& b : program.binds) {
            const bool sampler = b.kind == SkyBind::smooth || b.kind == SkyBind::wrap, writes = b.kind == SkyBind::writes, block = b.kind == SkyBind::constants;
            if (!sampler)
                ++(block ? blocks : b.shape == SkyShape::numbers ? buffers : writes ? images : textures);
            uses += !sampler;
            expect(numbers.insert(b.at).second, name + "a number for each binding: " + std::to_string(b.at));
            expect(registers.insert({sampler ? 's' : block ? 'b' : writes ? 'u' : 't', b.slot}).second, name + "a register for each binding: " + std::to_string(b.slot));
            expect(b.slot < (sampler ? 2 : block ? 4 : writes ? skyWrites : skyReads), name + "a register that Direct3D 12 has: " + std::to_string(b.slot));
        }
        expect(textures <= 16, name + "sampled textures, 16 at most: " + std::to_string(textures));
        expect(images <= 4 && buffers <= 8 && blocks <= 12, name + "storage textures, storage buffers and blocks of constants");
        expect(uses <= SkyPass{}.uses.size(), name + "room for all of them in a pass: " + std::to_string(uses));
        most = std::max(most, textures);
    }
    expect(most > 8, "the count sees the textures of the march: " + std::to_string(most));
}

// The passes of the clouds: every list must be valid on every backend.
void clouds() {
    using namespace gpu::detail;
    namespace render = raysynapse::render;
    render::OpenSky sky;
    sky.tier = render::SkyTier::medium;
    render::Perspective camera{{0, 0, 0}, {0, 0, -1}, 1.f, 16.f / 9.f, .1f, 1000.f};
    camera.eye = {0, 2, 0};
    SkyWork work;
    work.track = SkyTrack(3);
    work.clouds = CloudWork(3);
    float gain = 1, held = 0; // Exposure, share of the rain in the air.
    std::set<unsigned> shown;
    const auto step = [&](unsigned slot, glm::uvec2 size, bool cut = false, bool ready = true) {
        sky.time += 1 / 60.;
        sky.driftX += .2;
        // As in the pipeline: a new view starts with a cut, and so do the clouds that a view waited for.
        SkyWork::Inputs in{.size = size, .gain = gain, .cut = cut || shown.insert(slot).second || work.clouds.arrives(slot)};
        in.ready = ready, in.held = held;
        work.plan(slot, sky, camera, in);
        const auto fault = skyListFault(work.clouds.list, gpu::detail::clouds::programs, work.clouds.items, CLOUD_GIVEN);
        expect(fault.empty(), "list of cloud passes: " + fault);
        for (const auto& p : work.clouds.list.before)
            if (p.program == CLOUD_MAKE_NEAR || p.program == CLOUD_MAKE_FAR || p.program == CLOUD_MAKE_HIGH) {
                CloudFrame shape;
                std::memcpy(&shape, work.clouds.list.constants.data() + p.uses[0].id, sizeof(shape));
                expect(shape.matter.x == 120, "maps hold clouds that have grown, also while they grow");
            }
    };
    const auto memory = [&] {
        std::uint64_t sum = 0;
        for (const auto& item : work.clouds.items)
            sum += item.bytes();
        return sum;
    };
    // Frames until everything requested is complete, and the maximum number of passes in one of
    // them.
    unsigned most = 0, frames = 0;
    std::uint64_t peak = 0;
    const auto passes = [&] { return unsigned(work.clouds.list.before.size() + work.clouds.list.after.size()); };
    const auto wait = [&](unsigned limit) {
        most = frames = 0;
        do {
            step(0, {1920, 1080});
            most = std::max(most, passes());
        } while (work.clouds.coming && ++frames < limit);
        return !work.clouds.coming;
    };
    step(0, {1920, 1080});
    expect(work.clouds.list.empty() && !memory(), "a clear sky costs nothing for clouds");
    sky.clouds.cover = .4f;
    step(0, {1920, 1080}, false, false);
    expect(!work.clouds.on && work.clouds.coming && !memory(), "clouds wait for their programs");
    expect(wait(60) && frames > 8 && most <= 40, "their maps come over some frames in play: " + std::to_string(frames) + ", with passes " + std::to_string(most));
    expect(work.clouds.on && work.clouds.marched, "clouds of the window");
    // The density in the constants of the pass that every frame has.
    const auto density = [&] {
        for (const auto& p : work.clouds.list.before)
            if (p.program == CLOUD_MAKE_SHADOW) {
                CloudFrame shape;
                std::memcpy(&shape, work.clouds.list.constants.data() + p.uses[1].id, sizeof(shape));
                return shape.matter.x;
            }
        return -1.f;
    };
    expect(density() > 0 && density() < 1, "clouds that come in play begin thin");
    // Ray parameters in the constants of the march. 0 without it.
    const auto rays = [&] {
        CloudLamp l;
        for (const auto& p : work.clouds.list.after)
            if (p.program == CLOUD_MARCH)
                std::memcpy(&l, work.clouds.list.constants.data() + p.uses[6].id, sizeof(l));
        return l;
    };
    const auto turns = [&] { return rays().block.z; }; // Frames from turn to turn of a group.
    expect(turns() == 1, "every ray works while clouds come");
    for (int i = 0; i < 30; ++i)
        step(0, {1920, 1080});
    const float half = density();
    expect(half > 1 && half < 10 && work.clouds.grows, "after half a second they are still thin, and a game can wait for them");
    for (int i = 0; i < 40; ++i)
        step(0, {1920, 1080});
    near(density(), 120, 1e-3, "after a second they are all there");
    expect(turns() == 1, "but the boxes fade in for two seconds");
    for (int i = 0; i < 60; ++i)
        step(0, {1920, 1080});
    expect(turns() == 2 && !work.clouds.grows, "then half of the rays do");
    step(0, {1600, 900});
    expect(turns() == 1, "all of them in a picture of another size");
    step(0, {1600, 900});
    expect(turns() == 2, "and half again behind it");
    step(0, {1600, 900}, true);
    expect(turns() == 1, "all of them behind a cut");
    // Rays that last hold exposed light, so they follow automatic exposure, in each view by itself.
    step(0, {1600, 900});
    step(1, {512, 512});
    gain = 3;
    step(0, {1600, 900});
    expect(rays().exposed.y == 3, "kept rays get the new exposure");
    step(0, {1600, 900});
    expect(rays().exposed == glm::vec4(1, 1, 3, 3), "once, but those that waited still need it");
    step(1, {512, 512});
    expect(rays().exposed.y == 3, "and those of another view when it draws again");
    gain = 1;
    step(0, {1600, 900}, true);
    expect(rays().exposed == glm::vec4(1), "a cut keeps no rays");
    step(1, {512, 512});
    for (int i = 0; i < 120; ++i) {
        step(0, {1920, 1080});
        if (i > 60)
            most = i == 61 ? 0 : std::max(most, passes());
        if (i % 3 == 0)
            step(1, {512, 512});
        expect(work.clouds.on && work.clouds.own && work.clouds.high == CLOUD_NOTHING, "low clouds alone");
    }
    expect(most <= 16, "a small share of the maps in each frame: " + std::to_string(most));
    // The light in clouds follows the sun, whether it moves slowly, fast or jumps.
    {
        const auto calm = sky;
        const auto blocks = [&](float degrees, bool cut = false) {
            sky.sun = glm::vec3(glm::rotate(glm::mat4(1), glm::radians(degrees), {0, 0, 1}) * glm::vec4(sky.sun, 0));
            step(0, {1920, 1080}, cut);
            return std::ranges::count_if(work.clouds.list.before, [](const auto& p) { return p.program == CLOUD_MAKE_DEPTHS; });
        };
        expect(blocks(0) == 1 && blocks(.005f) == 1 && blocks(0) == 1, "one block for a usual day");
        int all = 0;
        for (int i = 0; i < 30; ++i)
            all += int(blocks(.1f));
        expect(all >= 90 && all <= 110, "a turn while a fast sun goes on by a degree and a half: " + std::to_string(all));
        expect(blocks(20) == 12 && blocks(0) == 12 && blocks(0) == 12 && blocks(0) == 12 && blocks(0) == 1, "all in four frames after a jump");
        expect(blocks(20, true) == CloudDepths::blocks && blocks(0) == 1, "and at once behind a cut");
        sky = calm;
        step(0, {1920, 1080}, true);
    }
    // Lightning reaches the constants of the march, the image and the list of segments, and is gone after a
    // second.
    {
        const auto calm = sky;
        sky.clouds.storms[2] = {.x = 3000, .z = -20000, .radius = 5000, .flashes = 10};
        sky.lightning.bolts = 1;
        const auto storm = render::skyStorm(sky, 2);
        const auto first = render::flashes(storm, 0, 600).at(0);
        sky.time = first.start + .05 - 1 / 60.;
        step(0, {1920, 1080});
        expect(work.clouds.bolts.empty() && work.clouds.over.flash == glm::vec4(0), "no lightning before the storm is seen");
        sky.time = first.start + .05 - 1 / 60.;
        step(0, {1920, 1080}, true);
        const auto lamp = [&] {
            for (const auto& p : work.clouds.list.after)
                if (p.program == CLOUD_MARCH) {
                    CloudLamp l;
                    std::memcpy(&l, work.clouds.list.constants.data() + p.uses[6].id, sizeof(l));
                    return l;
                }
            return CloudLamp{};
        };
        const auto surfaces = [&] { // Its entry in the header of the cloud shadow map.
            for (const auto& p : work.clouds.list.before)
                if (p.program == CLOUD_SHADOW_HEAD) {
                    CloudHead h;
                    std::memcpy(&h, work.clouds.list.constants.data() + p.uses[0].id, sizeof(h));
                    return h.flash;
                }
            return FlashHead{.color = glm::vec4(-1), .base = glm::vec4(-1)};
        };
        const auto given = [&] { return work.light.back().flash[0]; };
        expect(!work.clouds.bolts.empty() && work.clouds.bolts.size() <= boltMost, "a bolt has lines");
        expect(surfaces().color.y > 0 && surfaces().base.w == 1 && work.lightning().y > 0, "and lights surfaces and drops");
        expect(given().y > 0 && work.now.shine.blend, "and the light of the sky, at once");
        expect(lamp().flash[0].w > 0 && lamp().flash[4].w > 0 && work.clouds.over.flash.g > 0, "and lights clouds");
        // Views beside the window get the same flash, also one that starts with it, one drawn before the window and a small one.
        {
            const auto light = work.clouds.lightning;
            const auto head = surfaces();
            const auto drops = work.lightning();
            const auto clouds = lamp().flash;
            const auto tier = sky.tier;
            const auto same = [&](unsigned slot, glm::uvec2 size, const char* what) {
                sky.time = first.start + .05 - 1 / 60.;
                step(slot, size);
                expect(work.clouds.on && work.clouds.lightning.shares == light.shares && work.clouds.lightning.more == light.more && work.clouds.lightning.places == light.places &&
                           work.lightning() == drops, std::string("the same shares in ") + what);
                const auto strike = flashHead(work.clouds.lightning);
                expect(strike.color == head.color && strike.base == head.base && strike.foot == head.foot && surfaces().base.w == -1,
                       std::string("the same bolt on surfaces, from the map that the window has written, in ") + what);
                expect(size.x < 256 || lamp().flash == clouds, std::string("the same light in the clouds of ") + what);
                expect(!work.now.shine.blend, std::string("and the light of the sky, which has the flash already, is left alone by ") + what);
            };
            same(1, {512, 512}, "a second view");
            work.clouds.release(2), shown.erase(2);
            same(2, {512, 512}, "a view that starts in a flash");
            same(2, {128, 128}, "a small view");
            sky.tier = render::SkyTier::high;
            same(1, {512, 512}, "a view that is drawn before the window in a new tier");
            sky.tier = tier;
            int alone = 0; // Frames until another view writes that map, once the window no longer draws.
            for (; alone < 40 && surfaces().base.w != 1; ++alone)
                sky.time = first.start + .05 - 1 / 60., step(1, {512, 512});
            expect(alone > 1 && alone <= 14, "without the window the next view takes over: " + std::to_string(alone));
            step(1, {512, 512});
            sky.time = first.start + .05 - 1 / 60.;
            step(0, {1920, 1080}, true);
        }
        sky.time = first.start + 1.2;
        step(0, {1920, 1080});
        if (render::flashLights(storm, sky.time).intensity <= 0)
            expect(work.clouds.bolts.empty() && lamp().flash[0].w == 0 && work.clouds.over.flash == glm::vec4(0) && surfaces().base.w == 0 && work.lightning() == glm::vec3(0) &&
                       given() == glm::vec4(0) && work.now.shine.blend, "nothing is left of it, and the light of the sky is mixed without it");
        sky = calm;
        step(0, {1920, 1080});
        expect(work.clouds.bolts.empty() && work.clouds.over.flash == glm::vec4(0), "no storm, no lightning");
        step(0, {1920, 1080}, true);
    }

    const auto before = memory();
    work.clouds.release(1);
    expect(memory() < before, "a target gives its memory back");
    step(2, {128, 128});
    expect(work.clouds.on && !work.clouds.own, "a small target shows the whole sky");

    // High clouds are added to them, and then remain alone.
    sky.highClouds.cirrus = .4f;
    expect(wait(400) && frames > 5 && most <= 30, "maps of high clouds come over some frames: " + std::to_string(frames) + ", with passes " + std::to_string(most));
    expect(work.clouds.on && work.clouds.marched && work.clouds.high == HIGH_SKY && work.clouds.shafts == CLOUD_SHAFTS, "both kinds");
    sky.clouds.cover = 0;
    step(0, {1920, 1080});
    expect(work.clouds.marched, "low clouds do not vanish at once");
    for (int i = 0; i < 420; ++i)
        step(0, {1920, 1080});
    expect(work.clouds.on && work.clouds.own && !work.clouds.marched && work.clouds.high == HIGH_SKY && work.clouds.shafts == CLOUD_NOTHING, "high clouds alone");
    sky.clouds.storms[1] = {.x = 9000, .z = -20000, .radius = 4000};
    expect(wait(90) && work.clouds.marched, "a storm is a low cloud");

    // Another tier, after a cut: all at once.
    sky.clouds.cover = .4f;
    for (const auto tier : {render::SkyTier::low, render::SkyTier::high, render::SkyTier::medium}) {
        sky.tier = tier;
        step(0, {1920, 1080}, true);
        expect(work.clouds.on && !work.clouds.coming, "a cut makes all maps at once");
        unsigned made = 0;
        for (const auto& p : work.clouds.list.before)
            if (p.program == CLOUD_MAKE_FAR || p.program == CLOUD_MAKE_NEAR) {
                CloudFrame shape;
                std::memcpy(&shape, work.clouds.list.constants.data() + p.uses[0].id, sizeof(shape));
                made += shape.eye.z == float(cloudSizes(tier).columns) && shape.eye.w == float(cloudSizes(tier).boxes) && shape.matter.x == 120;
            }
        expect(made > 20, "with the sizes of the new tier and all their density: " + std::to_string(made));
        peak = 0;
        for (int i = 0; i < 60; ++i) {
            step(0, {1920, 1080});
            peak = std::max(peak, memory());
        }
        expect(work.clouds.own && work.clouds.marched, "each tier has clouds of its own for a view");
        near(density(), 120, 1e-3, "clouds behind a cut are all there");
        const unsigned limit = tier == render::SkyTier::low ? 47 : tier == render::SkyTier::medium ? 110 : 200;
        // The air alone takes 8.4 MB, and the milky way one at night.
        expect(peak < (limit - 9.5) * 1e6, "megabytes of a tier with everything: " + std::to_string(peak / 1e6 + 9.5) + " of " + std::to_string(limit));
    }
    // A cut to another place draws the whole sky again, one at the same place does not.
    const auto strips = [&] { return std::ranges::count_if(work.clouds.list.before, [](const auto& p) { return p.program == CLOUD_MAKE_WHOLE; }); };
    step(0, {1920, 1080}, true);
    step(0, {1920, 1080}, true);
    expect(strips() <= 1, "a cut at the same place keeps the whole sky"); // Every second frame has rows.
    camera.eye.y = 9000;
    step(0, {1920, 1080}, true);
    expect(strips() == 16, "a cut to another height does not");
    camera.eye.y = 2;
    step(0, {1920, 1080}, true);
    // The light inside the clouds: 48 blocks, each with the sun that it was made for. The low noon shows behind a cut at once.
    {
        render::OpenSky day;
        day.tier = render::SkyTier::medium;
        day.clouds.cover = .4f;
        SkyWork views;
        views.track = SkyTrack(2);
        views.clouds = CloudWork(2);
        std::map<std::array<int, 3>, glm::vec3> light;
        const int each = int(cloudTier(day.tier).blocks); // In a frame.
        int blocks = 0;
        bool ordered = true;
        const auto draw = [&](unsigned slot, bool cut, bool ready = true) {
            day.time += 1 / 60.;
            SkyWork::Inputs in{.size = {640, 360}, .cut = cut || views.clouds.arrives(slot)};
            in.ready = ready;
            views.plan(slot, day, camera, in);
            blocks = 0, ordered = true;
            bool sky = false;
            for (const auto& p : views.clouds.list.before) {
                sky |= p.program == CLOUD_MAKE_WHOLE;
                if (p.program != CLOUD_MAKE_DEPTHS)
                    continue;
                CloudLamp lamp;
                std::memcpy(&lamp, views.clouds.list.constants.data() + p.uses[6].id, sizeof(lamp));
                light[{int(lamp.block.x), int(lamp.block.y), int(lamp.block.w)}] = glm::vec3(lamp.toLight);
                ++blocks, ordered &= !sky;
            }
        };
        const auto share = [&] { return std::ranges::count_if(light, [&](const auto& b) { return glm::distance(b.second, glm::normalize(day.sun)) < 1e-3f; }); };
        const auto turn = [&](float height) { day.sun = {std::sqrt(1 - height * height), height, 0}; };
        // The first clouds of a sky wait for their programs, and then all of their light is there.
        turn(.8f);
        for (int i = 0; i < 5; ++i)
            draw(0, i == 0, false);
        expect(light.empty(), "no light in clouds before their programs");
        draw(0, false), draw(0, false);
        expect(light.size() == 48 && share() == 48 && !views.clouds.coming, "the first clouds have all of their light: " + std::to_string(share()));
        const auto rayClock = [&] {
            for (const auto& p : views.clouds.list.after)
                if (p.program == CLOUD_MARCH) {
                    SkyFrame constants;
                    std::memcpy(&constants, views.clouds.list.constants.data() + p.uses[0].id, sizeof(constants));
                    return constants.clock.z;
                }
            return -1.f;
        };
        expect(rayClock() == 0 && views.now.frame.clock.z > 0, "waiting for cloud programs uses no ray turns");
        draw(0, false);
        expect(rayClock() == 1, "the next march follows the first one");
        // Clouds come up in a clear sky. Half of their light is there when the camera cuts to another time.
        views.clouds = CloudWork(2), light.clear();
        day.clouds.cover = 0;
        draw(0, true);
        day.clouds.cover = .4f;
        for (int i = 0; i < 60 && light.size() < 24; ++i)
            draw(0, false);
        expect(views.clouds.coming, "the clouds are still coming");
        turn(.3f);
        draw(0, true);
        expect(light.size() == 48 && share() == 48 && ordered && !views.clouds.coming, "a cut while clouds are coming makes all light in them for the new sun: " + std::to_string(share()));
        draw(0, true);
        expect(blocks == each, "a cut in the same light renews as much as any frame");
        turn(.6f);
        draw(0, true);
        expect(blocks == 48 && share() == 48 && ordered, "a cut to another sun makes the light in clouds first, then the whole sky: " + std::to_string(blocks) + " blocks, " + std::to_string(share()) + " right" + (ordered ? "" : ", too late"));
        // The hour changes a frame before the cut, and so does the air alone.
        turn(.5f);
        draw(0, false);
        draw(0, true);
        expect(blocks == 48 && share() == 48, "a cut after another hour makes the light that is still behind: " + std::to_string(blocks));
        draw(0, true);
        expect(blocks == each, "once");
        day.air.visibility = 5000;
        draw(0, true);
        expect(std::ranges::count_if(views.clouds.list.before, [](const auto& p) { return p.program == CLOUD_MAKE_WHOLE; }) == 16, "a cut to other air draws the whole sky again");
        // The low tier makes this light without its finest maps.
        day.tier = render::SkyTier::low;
        for (int i = 0; i < 60; ++i)
            draw(0, false);
        day.tier = render::SkyTier::medium;
        draw(0, true);
        expect(blocks == 48 && ordered, "a cut to another tier makes the light in clouds again: " + std::to_string(blocks));
        // Another view cuts, the window does not: the light belongs to the window and its updates continue.
        draw(1, false);
        turn(.7f);
        draw(0, false);
        const auto followed = share();
        expect(blocks >= each && blocks < 48 && followed == blocks, "without a cut the light follows in turns: " + std::to_string(blocks));
        draw(1, true);
        expect(blocks == 0 && share() == followed, "a cut of another view leaves it to the window");
        for (int i = each; i < 48; i += each)
            draw(0, false);
        expect(share() == 48, "and it is whole after a turn: " + std::to_string(share()));
    }
    // Another tier in play keeps the clouds, below them and above.
    for (const auto tier : {render::SkyTier::low, render::SkyTier::high, render::SkyTier::low}) {
        sky.tier = tier, sky.highClouds = {};
        for (int i = 0; i < 20; ++i) {
            step(0, {1920, 1080});
            expect(work.clouds.on && work.clouds.own && work.clouds.marched, "a change of tier keeps the low clouds");
        }
        expect(!work.clouds.coming, "and its boxes follow soon");
    }
    camera.eye.y = 3000;
    step(0, {1920, 1080});
    expect(work.clouds.own && work.clouds.marched, "also from above");
    camera.eye.y = 2;
    step(0, {1920, 1080});
    sky.tier = render::SkyTier::medium;
    // Both pictures of the whole sky together show it once, and every row of one is made once in a turn.
    step(0, {1280, 720}, true);
    std::map<float, int> rows;
    float share = 0;
    for (int i = 0; i < 40; ++i) {
        step(0, {1280, 720});
        expect(strips() <= 1, "at most one share of the whole sky in a frame");
        for (const auto& p : work.clouds.list.before)
            if (p.program == CLOUD_MAKE_WHOLE && i < 32) {
                CloudLamp l;
                std::memcpy(&l, work.clouds.list.constants.data() + p.uses[6].id, sizeof(l));
                ++rows[l.part.x];
            }
        if (i == 31)
            expect(rows.size() == 16 && std::ranges::all_of(rows, [](const auto& r) { return r.second == 1; }), "all of it in 32 frames");
        const auto w = work.clouds.over.whole;
        expect(std::abs(w.x - 1) < 1e-5f && std::abs(w.y - 1) < 1e-5f, "both pictures of the whole sky are exposed as the view");
        expect(w.z >= 0 && w.z <= 1 && (i == 0 || w.z == share || w.z < .05f || std::abs(w.z - share - 1 / 32.f) < 1e-5f), "one goes over to the next evenly");
        share = w.z;
    }
    sky.clouds = {}, sky.highClouds = {};
    for (int i = 0; i < 600; ++i)
        step(0, {1280, 720});
    expect(!work.clouds.on && !work.clouds.coming && !memory(), "the memory of clouds that are long gone comes back");
    sky.clouds.cover = 1;
    expect(wait(60) && work.clouds.on && memory() > 0, "clouds come again");
    {
        // A window that was larger leaves the pictures that all views share as large as they were, until another tier.
        const auto settled = [&](glm::uvec2 size) {
            for (int i = 0; i < 100; ++i)
                step(0, size);
            return memory();
        };
        const auto anew = [&](glm::uvec2 size) {
            sky.tier = render::SkyTier::low, settled(size);
            sky.tier = render::SkyTier::medium;
            return settled(size);
        };
        const auto first = anew({640, 360}), large = settled({1280, 720}), again = settled({640, 360});
        expect(first < again && again < large, "a smaller window gives most of its memory back");
        for (int i = 0; i < 4; ++i)
            expect(settled({1280, 720}) == large && settled({640, 360}) == again, "new sizes of the window add nothing");
        expect(anew({640, 360}) == first, "and another tier gives back the rest");
    }
    held = 1;
    step(0, {1280, 720}, true);
    expect(work.clouds.marched && work.clouds.carried() == glm::vec2(0), "the air can hold the rain of a closed sky");
    sky.clouds.cover = .5f;
    step(0, {1280, 720}, true);
    near(work.clouds.carried().x, 1, 1e-5, "but not the curtains below single clouds");
    held = 0;
    step(0, {200, 300}, true);
    expect(!work.clouds.marched && work.clouds.carried() == glm::vec2(0, 1), "a small picture has them on the far plane alone");

    // The conversion of depth, for both directions of it.
    const auto vp = glm::perspectiveRH_ZO(1.f, 1.5f, .1f, 5000.f) * glm::lookAt(glm::vec3(3, 4, 5), glm::vec3(2, 4, -5), glm::vec3(0, 1, 0));
    const auto forward = glm::normalize(glm::vec3(-1, 0, -10));
    auto turned = vp;
    for (int i = 0; i < 4; ++i)
        turned[i].z = vp[i].w - vp[i].z;
    const auto flat = glm::orthoRH_ZO(-9.f, 9.f, -6.f, 6.f, .1f, 5000.f) * glm::lookAt(glm::vec3(3, 4, 5), glm::vec3(2, 4, -5), glm::vec3(0, 1, 0));
    auto flatTurned = flat;
    for (int i = 0; i < 4; ++i)
        flatTurned[i].z = flat[i].w - flat[i].z;
    bool ahead = false;
    for (const auto& m : {vp, turned, flat, flatTurned}) {
        const auto k = cloudDepth(m, {3, 4, 5}, forward);
        ahead = !ahead;
        expect((k.x > .5f * k.z) == ahead, "the shaders can tell whether an empty pixel is 1 or 0");
        for (const float d : {.5f, 20.f, 900.f}) {
            const auto c = m * glm::vec4(glm::vec3(3, 4, 5) + d * forward, 1);
            const float z = c.z / c.w;
            near((k.y - z * k.w) / (z * k.z - k.x), d, .02 * d, "metres from depth");
        }
    }
}
} // namespace

OpenSky at(double height) { // The sun, with a full moon high up.
    OpenSky s;
    s.sun = {float(std::cos(height / degrees)), float(std::sin(height / degrees)), 0};
    s.moon = glm::normalize(glm::vec3(-.8f, .6f, .1f));
    return s;
}

// Artistic settings of the host: every number has a name and a range, has no effect at its neutral value, and applies
// to image and light alike.
void look() {
    struct Field { const char* name; std::function<float&(SkyLook&)> value; float low, high; };
    constexpr float most = 1e6f; // For values that scale light.
    const std::array fields{
        Field{"saturation", [](SkyLook& l) -> float& { return l.saturation; }, 0, 3}, Field{"dusk", [](SkyLook& l) -> float& { return l.dusk; }, 0, 3},
        Field{"horizonGlow", [](SkyLook& l) -> float& { return l.horizonGlow; }, 0, most}, Field{"nightColor", [](SkyLook& l) -> float& { return l.nightColor.x; }, 0, most},
        Field{"nightColor", [](SkyLook& l) -> float& { return l.nightColor.z; }, 0, most}, Field{"nightVision", [](SkyLook& l) -> float& { return l.nightVision; }, 0, 1},
        Field{"nightLight", [](SkyLook& l) -> float& { return l.nightLight; }, 0, most}, Field{"galaxy", [](SkyLook& l) -> float& { return l.galaxy; }, 0, most},
        Field{"twinkle", [](SkyLook& l) -> float& { return l.twinkle; }, 0, 2}, Field{"airTint", [](SkyLook& l) -> float& { return l.airTint.y; }, 0, most},
        Field{"airReach", [](SkyLook& l) -> float& { return l.airReach; }, .05f, 20}, Field{"cloudColor", [](SkyLook& l) -> float& { return l.cloudColor.y; }, 0, most},
        Field{"cloudShade", [](SkyLook& l) -> float& { return l.cloudShade.z; }, 0, most}, Field{"cloudContrast", [](SkyLook& l) -> float& { return l.cloudContrast; }, 0, 4},
        Field{"silver", [](SkyLook& l) -> float& { return l.silver; }, 0, most}, Field{"halo", [](SkyLook& l) -> float& { return l.halo; }, 0, most},
        Field{"rainbow", [](SkyLook& l) -> float& { return l.rainbow; }, 0, most}, Field{"faintStars", [](SkyLook& l) -> float& { return l.faintStars; }, 0, most},
        Field{"starSize", [](SkyLook& l) -> float& { return l.starSize; }, .5f, 4}, Field{"starGlow", [](SkyLook& l) -> float& { return l.starGlow; }, 0, most},
        Field{"starColor", [](SkyLook& l) -> float& { return l.starColor; }, 0, 3}, Field{"galaxyColor", [](SkyLook& l) -> float& { return l.galaxyColor.y; }, 0, most},
        Field{"galaxyContrast", [](SkyLook& l) -> float& { return l.galaxyContrast; }, 0, 3}, Field{"nebulae", [](SkyLook& l) -> float& { return l.nebulae; }, 0, most},
        Field{"aureole", [](SkyLook& l) -> float& { return l.aureole; }, 0, most}, Field{"sunEdge", [](SkyLook& l) -> float& { return l.sunEdge; }, 0, 4}};
    const auto refused = [](const OpenSky& s) -> std::string {
        try {
            validateOpenSky(s);
        } catch (const std::invalid_argument& e) {
            return e.what();
        }
        return {};
    };
    for (const auto& f : fields) {
        const std::string name = std::string("SkyLook::") + f.name;
        for (const float ok : {f.low, f.high}) {
            OpenSky s;
            f.value(s.look) = ok;
            expect(refused(s).empty(), name + " takes the ends of its range");
            expect(s == OpenSky{} ? ok == 0 : true, "a change of " + name + " is seen");
        }
        for (const float bad : {f.low - .01f, f.high * 1.01f, std::numeric_limits<float>::quiet_NaN()}) {
            OpenSky s;
            f.value(s.look) = bad;
            expect(refused(s).starts_with(name + " must be in ["), name + " refuses what lies outside");
        }
    }
    using gpu::detail::skyFrame, gpu::detail::skyKey;
    // All at their upper ends by day and at night: no constant overflows.
    for (const double height : {60., -12., -40.}) {
        OpenSky s = at(height);
        s.sunlight = s.moonlight = s.stars = 1e6f;
        for (const auto& f : fields)
            f.value(s.look) = f.high;
        s.look.nightColor = s.look.galaxyColor = s.look.airTint = s.look.cloudColor = s.look.cloudShade = glm::vec3(most);
        validateOpenSky(s);
        const auto frame = skyFrame(s);
        for (const auto& v : {frame.sunLight, frame.moonLight, frame.stars[0], frame.stars[1], frame.stars[2], frame.colour[0], frame.colour[1], frame.colour[2],
                              frame.own[0], frame.own[1], frame.own[2], frame.airTint, frame.glow, frame.cloudColor, frame.cloudShade, frame.optics, frame.starLook,
                              frame.galaxyLook, frame.nightLook})
            expect(!glm::any(glm::isinf(v)) && !glm::any(glm::isnan(v)), "finite constants at the ends of all ranges");
    }
    // Neutral values are bit-identical, at every hour and height.
    for (const double height : {60., 2., -1., -5., -8., -12., -40.})
        for (const double h : {0., 2., 12., 400.}) {
            const auto c = detail::skyColours(at(height), h);
            expect(c.sky == detail::skyPlain && c.own == detail::skyPlain, "a neutral look changes no bit of the colours");
            const auto f = skyFrame(at(height), h);
            expect(f.own[0].w == 0 && f.airTint == glm::vec4(0, 0, 0, 1) && f.glow == glm::vec4(0, 1, 0, 0) && f.cloudColor == glm::vec4(1) &&
                       f.cloudShade == glm::vec4(1) && f.optics == glm::vec4(1, 1, 0, 0) && f.starLook == glm::vec4(1) && f.galaxyLook == glm::vec4(1) && f.nightLook == glm::vec4(1, 1, 1, 0),
                   "nor of the constants");
        }
    // The night comes with the end of dusk, and never where the sun still shines.
    double last = 0;
    for (double height = 0; height > -20; height -= .1) {
        const double night = detail::skyColours(at(height), 0).night;
        expect(night >= last && night - last < .03, "the night comes without a step");
        last = night;
    }
    near(detail::skyColours(at(-5), 0).night, 0, 0, "no night in dusk");
    near(detail::skyColours(at(-14), 0).night, 1, 0, "night after it");
    near(detail::skyColours(at(-14), 400).night, 0, 0, "from space the same sun is up");
    // The eye has no colour vision in faint light, at the same brightness as white light.
    auto eye = at(-30);
    eye.look.nightVision = 1;
    const auto rows = detail::skyColours(eye, 0);
    for (const glm::dvec3 light : {glm::dvec3(1), glm::dvec3(.2, .5, 1), glm::dvec3(1, .8, .3)}) {
        const auto c = detail::skyColour(light, rows.sky);
        near(c.x / c.z, detail::nightBlue.x / detail::nightBlue.z, 1e-9, "one blue for all faint light");
        near(c.y / c.z, detail::nightBlue.y / detail::nightBlue.z, 1e-9, "one blue for all faint light");
    }
    near(glm::dot(detail::skyColour(glm::dvec3(1), rows.sky), detail::skyLuma), 1, 1e-3, "white light keeps its luminance");
    near(detail::nightEye.x + detail::nightEye.y + detail::nightEye.z, 1, 1e-12, "the rods take one of one");
    expect(rows.own == detail::skyPlain && skyFrame(eye).own[0].w == 1, "stars and moon keep their colours");
    // The light of the moon on the scene follows the sky, and that of the sun does not.
    auto blue = at(-30), noon = at(40);
    blue.look.nightColor = noon.look.nightColor = {.25f, .5f, 2};
    noon.look.nightVision = noon.look.dusk = 0, noon.look.nightLight = 50;
    const auto plain = openSkyLight(at(-30), 0).radiance, tinted = openSkyLight(blue, 0).radiance;
    near(tinted.x / plain.x, .25, 1e-6, "red of the moonlight"), near(tinted.z / plain.z, 2, 1e-6, "blue of the moonlight");
    expect(openSkyLight(noon, 0).radiance == openSkyLight(at(40), 0).radiance && skyFrame(noon).colour == skyFrame(at(40)).colour, "none of it by day");
    // Dusk alone, and all colours.
    auto dusk = at(-1);
    dusk.look.dusk = 2;
    const auto colour = [](const OpenSky& s) { const auto c = detail::skyColour({.8, .5, .3}, detail::skyColours(s, 0).sky); return c.x / c.z; };
    expect(colour(dusk) > 1.3 * colour(at(-1)), "dusk is stronger");
    // At any strength no channel clips: the curve compresses smoothly before that, and the brightness
    // stays.
    auto strongest = at(-1);
    strongest.look.saturation = 3;
    {
        const auto deep = detail::skyColours(strongest, 0);
        double before = 0;
        for (int i = 0; i <= 1000; ++i) {
            const glm::dvec3 light(1, .6, .001 * i);
            const auto c = detail::skyColour(light, deep.sky, deep.soft);
            const double y = glm::dot(c, detail::skyLuma), low = std::min(c.x, std::min(c.y, c.z)) / y;
            near(y, std::max(0., glm::dot(glm::dvec3(glm::dot(deep.sky[0], light), glm::dot(deep.sky[1], light), glm::dot(deep.sky[2], light)), detail::skyLuma)), 1e-9, "as bright as before");
            expect(low >= .4 * deep.soft - 1e-9 && (i == 0 || std::abs(low - before) < .01), "blue bends before it runs out");
            before = low;
        }
        expect(deep.soft > 0 && skyFrame(strongest).colour[0].w > 0 && skyFrame(at(-1)).colour[0].w == 0, "and nothing bends in nature");
    }
    dusk.sun = at(40).sun;
    near(colour(dusk), colour(at(40)), 0, "and the day the same");
    dusk.sun = at(-30).sun;
    near(colour(dusk), colour(at(-30)), 0, "and the night");
    auto grey = at(20);
    grey.look.saturation = 0;
    const auto g = openSkyLight(grey, 0).radiance;
    near(g.x / g.z, 1, 1e-6, "no colour in sunlight without saturation");
    near(glm::dot(glm::dvec3(g), detail::skyLuma) / glm::dot(glm::dvec3(openSkyLight(at(20), 0).radiance), detail::skyLuma), 1, 1e-3, "but as much light");
    // Parts of the night one by one.
    auto parts = at(-30);
    parts.look.nightLight = 5, parts.look.galaxy = 3;
    const auto before = skyFrame(at(-30)), after = skyFrame(parts);
    near(after.stars[1].w / before.stars[1].w, 5, 1e-5, "the glow of the air");
    near(after.stars[2].w / before.stars[2].w, 3, 1e-5, "the milky way");
    near(after.stars[0].w / before.stars[0].w, 1, 0, "and not the stars");
    auto red = at(-30);
    red.moonColor = {1, .3f, .1f};
    const auto low = skyFrame(red).moonLight;
    expect(low.x > 2 * low.y && low.y > low.z, "a moon in eclipse is red");
    // Surfaces receive a change of the look, although no celestial body has moved.
    for (const auto& f : fields) {
        OpenSky s = at(-30);
        auto& v = f.value(s.look);
        v = v == 0 ? .5f : 1.5f * v;
        const std::string name = f.name;
        const bool gathered = name != "sunEdge" && !name.starts_with("air") && !name.starts_with("cloud") && name != "silver" && name != "halo" && name != "rainbow" && name != "dusk";
        expect(skyKey(s, 0).same(skyKey(at(-30), 0)) != gathered, "the light of the sky follows " + name);
    }
}

// Transition between two skies: both end points, no jump between them, and the rules for values
// that cannot be blended.
void blending() {
    OpenSky a = at(30), b = at(-20);
    a.tier = SkyTier::high, a.time = 77, a.driftX = 5000, a.sunlight = 10, a.starTurn = .1f;
    a.air.visibility = 100000, a.clouds.cover = .3f, a.clouds.rain = 0;
    b.tier = SkyTier::low, b.starTurn = float(2 * detail::skyPi - .1), b.moonlight = 100, b.air.visibility = 1000, b.air.hazeTop = 300;
    b.clouds.cover = 1, b.clouds.heaps = 0, b.clouds.rain = 16, b.clouds.height = 500, b.highClouds.cirrus = .5f;
    b.look.nightVision = 1, b.look.airReach = 4, b.look.nightLight = 16, b.look.starSize = 3, b.look.galaxyColor = {3, 1, 0}, b.shootingStars = 100;
    expect(blend(a, b, 0) == a, "a share of 0 is the first one");
    OpenSky end = b;
    end.tier = a.tier, end.time = a.time, end.driftX = a.driftX, end.driftZ = a.driftZ;
    expect(blend(a, b, 1) == end, "a share of 1 is the other with tier, time and drift of the first");
    const auto half = blend(a, b, .5f);
    expect(half.tier == SkyTier::high && half.time == 77 && half.driftX == 5000, "tier, time and drift on the way");
    near(half.air.visibility, 1000 * 2 / 1.01, .01, "haze by the light it takes");
    near(half.air.hazeTop, 600, .1, "the end of the haze comes down from above");
    near(half.moonlight, 10, 1e-4, "faint light by ratio");
    near(half.look.nightLight, 4, 1e-4, "the glow too");
    near(half.look.airReach, 1.6, 1e-5, "reach by the air that counts");
    expect(half.look.starSize == 2 && half.look.galaxyColor == glm::vec3(2, 1, .5f) && half.shootingStars == 50, "stars and milky way go along");
    // A new field needs a line in sky-blend.hpp, or it jumps. Then write its new size here.
    expect(sizeof(OpenSky) == 1288 && sizeof(SkyAir) == 80 && sizeof(SkyClouds) == 232 && sizeof(SkyStorm) == 40 && sizeof(SkyHighClouds) == 168 &&
           sizeof(SkyLook) == 140 && sizeof(LightningLook) == 72, "blend knows every field of a sky");
    auto wild = a, still = a;
    wild.lightning = {.color = {3, 1, 1}, .strength = 3, .bolts = .75f, .width = 4, .duration = 2, .flicker = true}, still.lightning.flicker = false;
    const auto flash = blend(still, wild, .5f).lightning;
    expect(flash.color.x == 2 && flash.strength == 2 && flash.bolts == .5f && flash.width == 2 && flash.duration == 1.5f, "lightning goes along");
    expect(!flash.flicker && blend(wild, wild, .5f).lightning.flicker, "and flickers on the way only when both skies do");
    near(half.clouds.rain, 4, 1e-4, "the root of rain");
    near(std::sin(half.starTurn), 0, 1e-6, "the stars turn the shorter way");
    near(altitude(half.sun), 5, 1e-3, "the sun goes along the arc");
    near(glm::length(half.sun), 1, 1e-6, "and stays a direction");
    auto up = a, down = a;
    up.sun = {0, 0, 1}, down.sun = {0, 0, -1};
    near(blend(up, down, .5f).sun.y, 1, 1e-6, "opposite ways go over the top");
    expect(blend(a, a, .3f).clouds == a.clouds && blend(a, a, .3f).air == a.air && blend(a, a, .3f).look == a.look, "nothing changes between two of the same");
    // Absent clouds do not contribute their shape.
    auto clear = a, lid = a;
    clear.clouds = {}, clear.clouds.height = 9000, lid.clouds = b.clouds;
    near(blend(clear, lid, .01f).clouds.height, 500, 1e-3, "a new layer thickens where it will lie");
    // The visible state as numbers, so that a step is detectable.
    const auto shown = [](const OpenSky& s) {
        const auto& c = s.clouds;
        const auto& h = s.highClouds;
        const auto f = gpu::detail::skyFrame(s);
        std::vector<double> v{f.sun.x, f.sun.y, f.sun.z, f.moon.x, f.moon.y, std::log(f.moonLight.y), f.hazeLoss.y, f.stars[0].x, f.stars[1].z, f.colour[0].x, f.colour[2].z,
                              f.airTint.w, s.look.nightVision, c.cover, c.cover * c.heaps, c.cover * c.height / 5000, c.cover * c.thickness / 5000, c.cover * std::sqrt(c.rain) / 5,
                              c.cover * float(c.seed) / 10, h.cirrus, h.cirrus * h.cirrusHeight / 10000, h.cirrus * float(h.seed) / 10, h.cirrus * h.tufts, h.veil, h.ripples, h.ripples * h.ripplesHeight / 5000, h.sheet / 10};
        for (const auto& t : h.trails)
            v.push_back(t.from == t.to ? 0 : t.density), v.push_back(t.from == t.to ? 0 : t.density * t.from.x / 1000);
        for (const auto& storm : c.storms) {
            const double much = double(storm.radius) / 5000 * (1 - glm::smoothstep(.7f, 1.f, storm.age));
            v.push_back(much), v.push_back(much * storm.x / 20000), v.push_back(much * storm.age), v.push_back(much * storm.rain / 50), v.push_back(storm.flashes / 10);
        }
        return v;
    };
    auto other = b, gone = b;
    a.clouds.storms[0] = {.x = 1000, .z = 0, .radius = 5000, .age = .5f, .flashes = 6}, a.clouds.storms[1] = {.x = -20000, .radius = 4000, .age = .4f};
    b.clouds.storms[0] = {.x = 3000, .z = 0, .radius = 6000, .age = .6f}, b.clouds.storms[2] = {.x = 20000, .radius = 4000, .age = .6f, .flashes = 4};
    gone.clouds.storms[0] = {.x = 40000, .z = 0, .radius = 6000, .age = .6f};
    other.clouds.seed = 9, other.clouds.storms[0] = b.clouds.storms[0];
    a.highClouds.cirrus = .3f, a.highClouds.trails[0] = {{0, 0}, {9000, 0}}, a.highClouds.trails[1] = {{1000, 0}, {9000, 0}};
    b.highClouds.trails[0] = {{5000, 0}, {9000, 9000}}, other.highClouds.seed = 4, other.highClouds.tufts = 1;
    const OpenSky empty = at(10);
    for (const auto& first : std::array{a, empty})
        for (const auto& second : std::array{b, other, gone, empty}) {
            constexpr int steps = 4000;
            auto before = shown(blend(first, second, 0));
            double worst = 0;
            std::size_t which = 0;
            for (int i = 1; i <= steps; ++i) {
                const auto here = blend(first, second, float(i) / steps);
                validateOpenSky(here);
                const auto now = shown(here);
                for (std::size_t k = 0; k < now.size(); ++k)
                    if (std::abs(now[k] - before[k]) > worst)
                        worst = std::abs(now[k] - before[k]), which = k;
                before = now;
            }
            expect(worst < .01, "no jump from one sky to another: " + std::to_string(worst) + " in number " + std::to_string(which));
            // The same in reverse, except for storms, whose start and end differ.
            const auto there = shown(blend(first, second, .3f)), back = shown(blend(second, first, .7f));
            for (std::size_t k = 0; k < there.size() - 5 * first.clouds.storms.size(); ++k)
                near(there[k], back[k], 2e-3, "the way back, number " + std::to_string(k));
        }
    for (const float bad : {-.1f, 1.1f, std::numeric_limits<float>::quiet_NaN()}) {
        bool thrown = false;
        try {
            (void)blend(a, b, bad);
        } catch (const std::invalid_argument&) {
            thrown = true;
        }
        expect(thrown, "a share outside of 0 to 1 is refused");
    }
}

int main() {
    settings();
    look();
    blending();
    positions();
    light();
    air();
    packing();
    slices();
    tiers();
    sharedPictures();
    clearing();
    track();
    sharedLight();
    bindings();
    cloudMaps();
    cloudPace();
    clouds();
    if (!failures)
        std::puts("open-sky: ok");
    return failures != 0;
}
