// CPU contracts for the high clouds: validation messages, the packed constants, continuous drift and the order in
// which the maps are generated.
#include "open-sky-bolt.hpp"
#include "open-sky-high.hpp"
#include "open-sky-optics.hpp"
#include "open-sky-rain.hpp"
#include "upscaling/cloud-inputs.hpp"
#include "../render/weather-state.hpp"
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>

namespace {
using namespace raysynapse::render;
namespace gpu = raysynapse::gpu::detail;
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "open-sky-high: FAILED %s\n", what.c_str());
        ++failures;
    }
}
OpenSky cirrus() {
    OpenSky s;
    s.tier = SkyTier::medium;
    s.highClouds.cirrus = .5f;
    return s;
}

void settings() {
    validateOpenSky({});
    expect(!SkyHighClouds{}.any(), "the default has no high clouds");
    const auto rejects = [](const std::string& field, const std::function<void(SkyHighClouds&)>& set) {
        OpenSky sky;
        set(sky.highClouds);
        try {
            validateOpenSky(sky);
        } catch (const std::invalid_argument& e) {
            expect(std::string(e.what()).starts_with(field), "the message names " + field);
            return;
        }
        expect(false, field + " is refused");
    };
    const float none = std::numeric_limits<float>::quiet_NaN();
    rejects("SkyHighClouds::cirrus ", [](auto& c) { c.cirrus = 1.1f; });
    rejects("SkyHighClouds::cirrusHeight", [](auto& c) { c.cirrusHeight = 100; });
    rejects("SkyHighClouds::cirrusThickness", [](auto& c) { c.cirrusThickness = 0; });
    rejects("SkyHighClouds::cirrusDensity", [&](auto& c) { c.cirrusDensity = none; });
    rejects("SkyHighClouds::veil", [](auto& c) { c.veil = -1; });
    rejects("SkyHighClouds::crystals", [](auto& c) { c.crystals = 2; });
    rejects("SkyHighClouds::ripples ", [&](auto& c) { c.ripples = none; });
    rejects("SkyHighClouds::ripplesHeight", [](auto& c) { c.ripplesHeight = 1; });
    rejects("SkyHighClouds::ripplesThickness", [](auto& c) { c.ripplesThickness = 1; });
    rejects("SkyHighClouds::ripplesDensity", [](auto& c) { c.ripplesDensity = 500; });
    rejects("SkyHighClouds::ripplesSize", [](auto& c) { c.ripplesSize = 0; });
    rejects("SkyHighClouds::rows", [](auto& c) { c.rows = -1; });
    rejects("SkyHighClouds::sheet", [](auto& c) { c.sheet = 201; });
    rejects("SkyHighClouds::droplets", [](auto& c) { c.droplets = 0; });
    rejects("SkyHighClouds::trailLength", [](auto& c) { c.trailLength = 0; });
    rejects("SkyHighClouds::tufts", [](auto& c) { c.tufts = 2; });
    rejects("SkyHighClouds::direction", [&](auto& c) { c.direction = none; });
    rejects("SkyHighClouds::seed", [](auto& c) { c.seed = 70000; });
    rejects("SkyHighClouds::cirrusHeight", [](auto& c) { c.cirrusHeight = 2000, c.cirrusThickness = 3000; });
    rejects("SkyTrail::from", [&](auto& c) { c.trails[1].from.x = none; });
    rejects("SkyTrail::age", [](auto& c) { c.trails[3].age = -1; });
    rejects("SkyTrail::density", [](auto& c) { c.trails[0].density = 9; });
}

void packing() {
    auto s = cirrus();
    auto f = gpu::highFrame(s, gpu::skyFrame(s));
    expect(f.ice == glm::vec4(10, 1.6f, 1, .5f), "kilometres, then depth and share");
    expect(f.iceWind.x == 0 && f.iceWind.y == 0 && f.sheetsX == glm::vec4(0) && f.sheetsZ == glm::vec4(0), "nothing has moved at the start");
    expect(f.body.w == 1 && f.power.w > 21, "lit by the sun, with a place for its dogs");
    for (const auto& l : f.lines)
        expect(l == glm::vec4(0), "no trail of an aircraft");
    // The clouds are continuous where the shaders wrap. A step of the drift is a step of the clouds, also across
    // the seam.
    const auto apart = [](float a, float b) { const double d = std::abs(double(a) - b); return std::min(d, gpu::highWide - d); };
    for (double x : {0., 1e5, 202000., 3.1e8, -5e6}) {
        s.driftX = x, s.time = std::abs(x) / 15;
        const auto a = gpu::highFrame(s, gpu::skyFrame(s));
        s.driftX += 10, s.time += 1;
        const auto b = gpu::highFrame(s, gpu::skyFrame(s));
        expect(a.iceWind.x >= 0 && a.iceWind.x < float(gpu::highWide) + 1e-3f, "the drift stays within one tile");
        expect(apart(a.iceWind.x, b.iceWind.x) < .025 && apart(a.middleWind.x, b.middleWind.x) < .025, "no jump after " + std::to_string(x) + " m");
        expect(glm::length(a.sheetsX - b.sheetsX) < .012f, "the sheets slide slowly");
    }
    // Trails of aircraft: wider and thinner toward the old end.
    s = cirrus();
    s.highClouds.trails[2] = {{0, 0}, {40000, 0}, 1800, .8f};
    f = gpu::highFrame(s, gpu::skyFrame(s));
    expect(f.lines[4] == glm::vec4(0, 0, 40, 0) && f.lines[5].y > 5 * f.lines[5].x && f.lines[5].w < f.lines[5].z, "a trail widens and fades");
    // After dusk the moon takes over, but only when it is up, and not before the sun has set at cloud height.
    s = cirrus();
    s.sun = {1, -.1f, 0}, s.moon = {-1, .5f, 0};
    expect(gpu::highFrame(s, gpu::skyFrame(s)).body.w == 1, "the sun still reaches the ice after sunset");
    s.sun = {1, -.3f, 0};
    expect(gpu::highFrame(s, gpu::skyFrame(s)).body.w == 0, "then the moon lights it");
    s.moonlight = 0;
    expect(gpu::highFrame(s, gpu::skyFrame(s)).body.w == 1, "no moon, no light of it");
}

void maps() {
    for (const auto tier : {SkyTier::low, SkyTier::medium, SkyTier::high}) {
        // Every texel of every level once, a map whole before the next begins, a level whole before the next.
        std::map<std::pair<int, unsigned>, std::uint64_t> texels;
        int last = 0;
        unsigned level = 0;
        for (const auto& s : gpu::highSteps(tier)) {
            expect(int(s.map) > last || (int(s.map) == last && s.level >= level), "maps and levels in order");
            last = int(s.map), level = s.level;
            texels[{last, level}] += std::uint64_t(s.size) * s.size;
            expect(s.x + s.size <= gpu::highSize(s.map, tier).size >> s.level, "inside of the map");
        }
        std::uint64_t lasting = 0, working = 0;
        for (std::size_t m = 0; m < gpu::highMaps; ++m) {
            const auto size = gpu::highSize(gpu::HighMap(m), tier);
            (gpu::highLasts(gpu::HighMap(m)) ? lasting : working) += size.bytes();
            for (unsigned l = 0; l < size.levels; ++l)
                expect(texels[{int(m), l}] == std::uint64_t(size.size >> l) * (size.size >> l), "all of a level");
        }
        expect(lasting <= 13'000'000 && working <= 16'000'000, "within the memory that was promised");
        if (tier == SkyTier::low)
            expect(lasting + working <= 7'000'000, "a quarter of it on low");
    }
    gpu::HighBake bake;
    OpenSky s;
    s.tier = SkyTier::medium;
    expect(bake.due(s).empty() && !bake.ready(), "a sky without high clouds makes nothing");
    s.highClouds.cirrus = .5f;
    int frames = 0;
    for (; frames < 100 && !bake.ready(); ++frames)
        expect(!bake.due(s).empty(), "steps until all is made");
    expect(frames == 8 && bake.due(s).empty(), "eight frames, then nothing more");
    s.highClouds.cirrus = .7f, s.highClouds.veil = .4f, s.driftX = 1000, s.time = 60, s.tier = SkyTier::high;
    expect(bake.due(s).empty() && bake.ready(), "weather and quality change without making maps");
    s.highClouds.seed = 5;
    expect(!bake.due(s, true).empty() && bake.ready(), "another sky, at once for a cut");
    s.tier = SkyTier::low;
    expect(gpu::highPictureSize({1921, 1080}, s.tier) == glm::uvec2(481, 270) && gpu::highFrame(s, gpu::skyFrame(s)).bake.x == 4, "the shader knows the size of a small picture");
    expect(!bake.due(s).empty() && !bake.ready(), "smaller maps are made again");
    const auto step = gpu::highStep(gpu::highFrame(s, gpu::skyFrame(s)), {gpu::HighMap::cells, 0, 256, 0, 256}, 5);
    expect(step.bake == glm::vec4(256, 0, 256, 5), "the part and the seed");
}

void bolts() {
    Storm s;
    s.flashRate = 30, s.look.bolts = 1;
    const glm::dvec3 eye{4e5, 60, -4e5};
    s.centre = {eye.x + 5000, eye.z};
    std::size_t lit = 0, frames = 0;
    for (; frames < 1200; ++frames) {
        const auto lines = gpu::boltPieces(s, double(frames) / 30, eye);
        lit += !lines.empty();
        const auto light = flashLights(s, double(frames) / 30);
        const auto places = gpu::flashPlaces(s, double(frames) / 30, -100);
        expect(lines.empty() || light.intensity > 0, "no bolt without its light");
        // The channel fades before the light, but not at peak intensity.
        expect(!lines.empty() || light.intensity < .02 * flashCandela, "a bolt while its light is bright");
        expect((places.color.y > 0) == (light.intensity > 0) && (places.places[0].w > 0) == (light.intensity > 0), "and light for the clouds");
        if (light.intensity > 0)
            expect(std::abs(places.places[5].y - .001f * (light.foot.y + 100)) < 1e-4f && std::abs(3 * places.places[0].w + places.places[4].w - 1) < 1e-5f, "kilometres above the sea, shares of one");
        expect(lines.size() <= gpu::boltMost, "within the buffer");
        for (const auto& l : lines) {
            expect(std::abs(l.from.x) < 24000 && l.from.y + eye.y < s.top && l.light.y > 0 && l.from.w != 0, "near the camera, below the top, and bright");
        }
    }
    expect(lit > 100 && lit < frames, "it comes and goes");
    // The richest channels fill a path. All of it and its glow fit the buffer.
    s.look = {.bolts = 1, .forks = 1, .glow = 10, .branches = 3, .reach = 3};
    std::size_t longest = 0;
    for (int f = 0; f < 1200; ++f)
        longest = std::max(longest, gpu::boltPieces(s, f / 30., eye).size());
    expect(longest > boltSegments && longest <= gpu::boltMost, "a full path keeps its glow: " + std::to_string(longest));
    s.look = {.bolts = 1};
    s.look.bolts = 0, s.look.crawlers = 0;
    std::size_t shines = 0;
    for (int f = 0; f < 1200; ++f) {
        expect(gpu::boltPieces(s, f / 30., eye).empty(), "a flash inside the cloud has no line");
        shines += gpu::flashPlaces(s, f / 30., 0).color.y > 0;
    }
    expect(shines > 100, "only its light");
    s.look.bolts = 1;
    // Settings of the host: no line, no glow, no light on clouds.
    const auto lines = [&] {
        std::array<double, 2> sum{};
        for (int f = 0; f < 600; ++f)
            for (const auto& l : gpu::boltPieces(s, f / 30., eye))
                sum[l.from.w < 0] += l.light.y;
        return sum;
    };
    const auto common = lines();
    s.look.glow = 0;
    expect(common[1] > 0 && lines()[1] == 0 && std::abs(lines()[0] / common[0] - 1) < 1e-6, "without glow");
    s.look.line = 0;
    expect(lines()[0] == 0, "without a line");
    s.look.clouds = 0;
    for (int f = 0; f < 600; ++f)
        if (const auto p = gpu::flashPlaces(s, f / 30., 0); p.color.y > 0)
            expect(p.places[3].w == 0 && p.places[1].w == 1 && p.places[2].w == 1, "without light on clouds, but on rain and ground");
    s.look = {.color = {4, 1, .2f}};
    for (int f = 0; f < 600; ++f)
        if (const auto c = gpu::flashPlaces(s, f / 30., 0).color; c.y > 0)
            expect(c.x > 2 * c.z, "orange lightning");
    // The air reddens a distant flash, as it does the channel.
    const auto seen = [&](float away) {
        OpenSky sky;
        auto frame = gpu::skyFrame(sky);
        frame.eye = {4e5, 60, -4e5, .06f}, frame.clock.w = .5f;
        gpu::FlashPlaces f;
        f.color = {1, 1, 1, 0};
        f.places[0].w = .2f, f.places[4] = {400 + away, 1.5f, -400, .4f}, f.places[5] = {400 + away, 0, -400, 0};
        return gpu::flashSeen(f, frame, sky.air);
    };
    const auto close = seen(.01f), far = seen(40), farther = seen(80);
    expect(close.y > 0 && std::abs(close.x / close.z / (seen(0).x / seen(0).z) - 1) < .01f, "no color of its own nearby");
    expect(far.x / far.z > 1.2f * close.x / close.z && farther.x / farther.z > far.x / far.z && farther.x < 1e3f, "redder far away");
    expect(gpu::flashSeen({}, gpu::skyFrame({}), {}) == glm::vec3(0), "nothing without a flash");
}

// The light of a flash on surfaces and drops.
void flashOnSurfaces() {
    OpenSky sky;
    sky.air.seaLevel = -40;
    sky.clouds.storms[1] = {.x = 3000, .z = -2000, .radius = 4000, .flashes = 30};
    sky.lightning.bolts = 1;
    const auto storm = skyStorm(sky, 1);
    const double when = flashes(storm, 0, 600).at(0).start + .05;
    const auto lit = flashLights(storm, when);
    const auto light = [&](const OpenSky& s, double seconds) {
        return gpu::flashLight(gpu::flashPlaces(skyStorm(s, 1), seconds, s.air.seaLevel, gpu::flashUnit(s)), gpu::skyFrame(s), s.air);
    };
    const auto l = light(sky, when);
    expect(std::abs(l.shares.x - lit.below) < 1e-6f && std::abs(l.shares.y - lit.within - gpu::flashBack * lit.below) < 1e-6f,
           "the light from below the cloud, and that from in it and from its lit underside");
    expect(glm::distance(glm::vec3(l.places[4]), lit.foot) < .01f && glm::distance(glm::vec3(l.places[3]), lit.base) < .01f, "metres of the scene");
    // Its lux beside those of the sun, whose light above the air is OpenSky::sunlight.
    const glm::vec3 color(l.shares.z, l.shares.w, l.more.x);
    const double lux = lit.intensity, grey = glm::dot(glm::dvec3(color), detail::skyLuma);
    expect(std::abs(grey / (lux * sky.sunlight / detail::sunLux) - 1) < .05, "in the unit of the sun: " + std::to_string(grey / (lux * sky.sunlight / detail::sunLux)));
    // Around a camera it falls with the distance, faster than the inverse square in dense air.
    const auto around = [&](const gpu::FlashLight& f, float away) { return gpu::flashAround(f, lit.foot + glm::vec3(away, 1, 0)); };
    expect(around(l, 100) > 5 * around(l, 1000) && around(l, 1000) > 3 * around(l, 4000) && around(l, 4000) > 0, "less far away");
    auto other = sky;
    other.air.visibility = 2000;
    expect(around(light(other, when), 4000) < .5f * around(l, 4000), "and in haze");
    other = sky, other.sunlight = 8;
    expect(std::abs(light(other, when).shares.w / l.shares.w - 2) < 1e-3f, "a brighter unit of light");
    other = sky, other.lightning.ground = .5f;
    expect(std::abs(light(other, when).shares.x / l.shares.x - .5f) < 1e-3f, "what the game chooses");
    // Rain and haze around a camera scatter light as well: brighter the denser they are, never brighter than their
    // light allows. `w` is the light that they scatter, and 1/2pi is the maximum.
    const auto shine = [&](const OpenSky& s, float falls) {
        const auto places = gpu::flashPlaces(skyStorm(s, 1), when, s.air.seaLevel, gpu::flashUnit(s));
        return gpu::flashLight(places, gpu::skyFrame(s), s.air, falls).more;
    };
    const auto dry = shine(sky, 0), wet = shine(sky, .002f), dense = shine(sky, 1);
    constexpr float whole = 1 / 6.2831853f;
    expect(dry.w > 0 && wet.w > 1.5f * dry.w && dry.w < .25f * whole, "rain shines more than clear air");
    expect(dense.w <= 1.0001f * whole && wet.y > dry.y && wet.z < dry.z, "and takes that light from the beam");
    const auto falls = [&](glm::dvec3 p) { return gpu::fallsAround(sky.clouds, sky.air, p); };
    expect(std::abs(falls({3000, 0, -2000}) - weather::rainLoss(40)) < 1e-6 && falls({9000, 0, -2000}) == 0 && falls({3000, 5000, -2000}) == 0,
           "below the storm, not beside it and not above");
    // As a part of the light of the sky.
    {
        const auto wetter = [&](float fall) {
            return gpu::flashLight(gpu::flashPlaces(skyStorm(sky, 1), when, sky.air.seaLevel, gpu::flashUnit(sky)), gpu::skyFrame(sky), sky.air, fall);
        };
        const auto rain = wetter(.002f);
        const glm::vec3 eye = lit.foot + glm::vec3(900, 2, 0), to(-1, 0, 0);
        const auto s = gpu::flashSky(rain, eye, 3);
        expect(std::abs(s.color.y / rain.shares.w - 3) < 1e-4f && glm::distance(glm::vec3(s.places[4]) + eye, lit.foot) < .01f, "exposed, and from the camera");
        // The mean along a ray, compared with a sum of many steps. The error depends on how far the channel leans. The second
        // shape has the largest error of 1,800 flashes in this view.
        const auto along = [&](glm::vec3 lean) {
            const glm::vec3 b = s.places[4], a = b + lean, d = glm::normalize(glm::vec3(-1, .3f, .2f));
            double sum = 0;
            for (int i = 0; i < 400; ++i)
                for (int k = 0; k < 200; ++k) {
                    const glm::vec3 off = d * float((i + .5) * 900 / 400) - glm::mix(a, b, float((k + .5) / 200));
                    sum += 1 / (glm::dot(off, off) + 1e4) / 80000;
                }
            float away = 0;
            return std::abs(gpu::flashAlong(d, 900, a, b, 1e4f, away) / sum - 1);
        };
        expect(along({486, 1500, -305}) < .25, "light along a way through rain, near enough for a soft glow");
        expect(along({-979, 1500, 206}) < .65, "and with the channel that leans most toward the way");
        const auto dome = [&](const gpu::FlashSky& f, glm::vec3 way) { return gpu::flashDome(f, glm::normalize(way)); };
        expect(dome(s, {-1, .2f, 0}) > 2 * dome(s, {1, .2f, 0}) && dome(s, {1, .2f, 0}) > 0 && dome(s, {0, -1, 0}) == 0, "brighter toward the strike, dark below");
        // The lit cloud base 15 km away is a stripe one texel high. It must not break into spots between texels.
        gpu::FlashSky distant;
        distant.color = {1, 1, 1, 3e-5f};
        for (int k = 0; k < 5; ++k)
            distant.places[k] = {-12000, std::array{5000.f, 3500.f, 2200.f, 1200.f, -60.f}[k], 9000, k == 0 ? 1.f : 0.f};
        const auto texel = [&](glm::ivec2 i) {
            const glm::vec2 p = (glm::vec2(i) + .5f) * (2 / 127.f) - 1.f;
            return dome(distant, {p.x, 1 - std::abs(p.x) - std::abs(p.y), p.y});
        };
        float least = 1e9f, most = 0;
        for (int k = -20; k <= 20; ++k) {
            const float turn = std::atan2(9000.f, -12000.f) + .0025f * float(k);
            glm::vec3 p(std::cos(turn), .08f, std::sin(turn));
            p /= std::abs(p.x) + std::abs(p.y) + std::abs(p.z);
            const glm::vec2 at = (glm::vec2(p.x, p.z) + 1.f) * 63.5f - .5f, part = glm::fract(at);
            const glm::ivec2 i(glm::floor(at));
            const float shown = glm::mix(glm::mix(texel(i), texel(i + glm::ivec2(1, 0)), part.x), glm::mix(texel(i + glm::ivec2(0, 1)), texel(i + 1), part.x), part.y);
            least = std::min(least, shown), most = std::max(most, shown);
        }
        expect(least > .75f * most, "no spots in a mirror below a distant flash");
        const auto matte = [&](const gpu::FlashSky& f, glm::vec3 n) { return f.matte.x + glm::dot(glm::vec3(f.matte.y, f.matte.z, f.matte.w), n); };
        expect(matte(s, to) > 1.2f * matte(s, -to) && matte(s, {0, 1, 0}) > matte(s, {0, -1, 0}), "so a wall that faces it gets more");
        expect(matte(s, {0, 1, 0}) > 1.3f * matte(gpu::flashSky(wetter(0), eye, 3), {0, 1, 0}), "and more in rain");
        expect(gpu::flashSky({}, eye, 3).color == glm::vec4(0) && gpu::flashSky({}, eye, 3).matte == glm::vec4(0), "nothing without a flash");
        const auto head = gpu::flashHead(rain);
        expect(head.base.w == 1 && std::abs(head.color.y - rain.shares.x * rain.shares.w) < 1e-6f * head.color.y && gpu::flashHead({}).base.w == 0, "the channel");
    }
    // Zero in all words says that there is none.
    const auto none = [&](const gpu::FlashLight& f) { return f.shares == glm::vec4(0) && f.more == glm::vec4(0) && gpu::flashAround(f, {}) == 0; };
    other.lightning.ground = 0;
    expect(none(light(other, when)) && none(light(sky, when - 1)) && none(gpu::FlashLight{}), "none");
}

void rain() {
    gpu::RainFall r;
    r.windAloft = {13, 0}, r.base = 1500, r.speed = 6.5f;
    auto f = gpu::rainFrame(r, 0, {});
    // Falls 1.5 km in 231 s in a wind that is weaker by a quarter of 13 m/s on the way: 750 m behind its cloud.
    expect(std::abs(f.lean.x * 1.5f * 1.5f + .75f) < 1e-4f && f.lean.y == 0, "rain trails behind its cloud");
    r.speed = 1;
    expect(gpu::rainFrame(r, 0, {}).lean.x < 6 * f.lean.x, "snow trails much farther");
    r.windAloft = r.wind;
    expect(gpu::rainFrame(r, 0, {}).lean.x == 0, "straight down in even wind");
    r.humidity = .4f;
    expect(std::abs(1 / gpu::rainFrame(r, 0, {}).lean.z - .667f) < .01f, "dry air ends it after 670 m");
    r.humidity = 1;
    expect(gpu::rainFrame(r, 0, {}).lean.z == 0, "damp air never does");
    r.humidity = 0;
    expect(std::isfinite(gpu::rainFrame(r, 0, {}).lean.z), "no division by nothing");
    const auto a = gpu::rainFrame(r, 1e9, {1e9, -1e9}), b = gpu::rainFrame(r, 1e9 + 1, {1e9 + 10, -1e9});
    expect(a.streaks.x >= 0 && a.streaks.x <= 2048 && a.streaks.y >= 0 && a.streaks.y <= 2048, "drift within one repeat");
    // The shader samples the noise at these scales, and it repeats after 256 cells.
    for (double scale : {1., .125, 4., .5})
        expect(std::fmod(scale * gpu::rainRepeats, 256) == 0, "no jump where the drift wraps");
    expect(std::abs(b.streaks.x - a.streaks.x - .01f) < 3e-4f && std::abs(b.streaks.z - a.streaks.z - .001f) < 3e-4f, "small steps after years");
    // Around the eye: as the air holds it, for half of what the drops scatter, less only where hardly anything falls.
    r.humidity = 1, r.snow = 0;
    f = gpu::rainFrame(r, 0, {});
    for (const float rate : {5.f, 40.f})
        expect(std::abs(gpu::rainNear(f, rate, .8f) / (1000 * weather::rainLoss(rate)) - 1) < .03f, "near rain hides as much as in the air");
    expect(gpu::rainNear(f, 10, -.4f) == 0 && gpu::rainNear(f, 10, 0) < gpu::rainNear(f, 10, .2f), "none above the clouds");
    r.humidity = .4f;
    expect(gpu::rainNear(gpu::rainFrame(r, 0, {}), 10, .7f) == 0, "none where it has dried up");
    r.snow = 1, r.humidity = 1;
    expect(gpu::rainNear(gpu::rainFrame(r, 0, {}), 5, .8f) > 4 * gpu::rainNear(f, 5, .8f), "snow hides far more");
    r.any = false;
    expect(gpu::rainFrame(r, 0, {}).streaks.w == 0 && gpu::rainNear(gpu::rainFrame(r, 0, {}), 10, .8f) == 0, "off when nothing falls");
}

// The table that ships is data. After a change of the formulas or of the colours of the sky write it anew with
//     raysynapse-open-sky-high-tests --write-optics raysynapse/device/open-sky-optics.hpp
void optics() {
    const auto exact = gpu::highOptics();
    const auto texels = gpu::skyOpticsTexels();
    expect(exact.texels.size() == 512 * 5 && texels.size() == 512 * 5 * 4, "the table of rings and bows");
    double worst = 0;
    for (std::size_t i = 0; i < exact.texels.size(); ++i) {
        const auto& t = exact.texels[i];
        const double largest = std::max({std::abs(t.x), std::abs(t.y), std::abs(t.z), 1e-4f}); // An even scatterer gives .08.
        for (int c = 0; c < 3; ++c)
            worst = std::max(worst, std::abs(double(glm::unpackHalf1x16(texels[4 * i + std::size_t(c)])) - t[c]) / largest);
        expect(texels[4 * i + 3] == 0x3c00, "alpha is 1");
    }
    expect(worst < .0045, "the data is that of the formulas, within its packing: " + std::to_string(worst) + ". See optics() in this test");
}
int writeOptics(const char* path) {
    std::ifstream in(path);
    std::string text{std::istreambuf_iterator<char>(in), {}};
    const auto name = text.find("openSkyOptics{"), from = text.find('{', name), to = text.find("};", from);
    if (name == std::string::npos || to == std::string::npos)
        return std::fprintf(stderr, "%s has no table to replace\n", path), 1;
    std::string numbers;
    const auto exact = gpu::highOptics();
    for (std::size_t i = 0; i < exact.texels.size(); ++i) {
        char word[24];
        std::snprintf(word, sizeof word, "%s0x%08x,", i % 11 ? " " : "\n    ", unsigned(gpu::skyOpticsPack(glm::vec3(exact.texels[i]))));
        numbers += word;
    }
    text.replace(from + 1, to - from - 1, numbers + "\n");
    std::ofstream(path) << text;
    return 0;
}
void upscaleDriftConstants() {
    using namespace raysynapse::gpu::upscaling;
    gpu::HighFrame before{};
    before.ice = {10, 1, .5f, .7f};
    before.iceWind = {1, 2, 1, 0};
    before.body = {.2f, .8f, .1f, 1};
    before.power = {4, 4, 4, 22};
    before.bake = {0, 0, 2, 1};
    auto now = before;
    expect(cloudConstants(now, before, {160, 90}, false).mode.x == 0, "first frame or cut skips cloud drift compare");
    expect(cloudConstants(now, before, {0, 90}, true).mode.x == 0, "empty high-cloud extent skips cloud drift compare");
    expect(cloudConstants(now, before, {160, 90}, true).mode.x == 0, "unchanged high clouds during pure turn skip mask pass");
    now.body = {.3f, .7f, .2f, 1};
    now.power = {8, 7, 6, 22};
    now.bake = {0, 0, 4, 2};
    const auto lit = cloudConstants(now, before, {160, 90}, true);
    expect(lit.mode.x == 0 && lit.previous.body == now.body && lit.previous.power == now.power && lit.previous.bake == now.bake,
           "lighting/exposure changes alone skip cloud masks and copy current lighting");
    now.iceWind.x = 1.5f;
    const auto drifted = cloudConstants(now, before, {160, 90}, true);
    expect(drifted.mode.x == 1 && drifted.previous.iceWind.x == 1.f && drifted.previous.body == now.body &&
               drifted.previous.power == now.power && drifted.used.x == 160.f && drifted.used.y == 90.f,
           "wind drift triggers mask pass with previous shape and current lighting");
    now = before;
    now.sheetsX.z = .25f;
    expect(cloudConstants(now, before, {160, 90}, true).mode.x == 1, "sheet evolution triggers cloud drift compare");
    now = before;
    now.lines[0] = {1, 2, 3, 4};
    expect(cloudConstants(now, before, {160, 90}, true).mode.x == 1, "contrail change triggers cloud drift compare");
    now = before;
    now.ice.w = .85f;
    expect(cloudConstants(now, before, {160, 90}, true).mode.x == 1, "cloud cover change triggers cloud drift compare");
}
} // namespace

int main(int count, char** words) {
    if (count == 3 && std::string(words[1]) == "--write-optics")
        return writeOptics(words[2]);
    settings();
    optics();
    rain();
    bolts();
    flashOnSurfaces();
    packing();
    maps();
    upscaleDriftConstants();
    if (!failures)
        std::puts("open-sky-high: ok");
    return failures != 0;
}
