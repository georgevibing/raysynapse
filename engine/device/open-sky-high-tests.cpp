// CPU contracts for the high clouds: messages of their settings, the packed constants, drift without a jump and the
// order in which their maps are made.
#include "open-sky-bolt.hpp"
#include "open-sky-high.hpp"
#include "open-sky-optics.hpp"
#include "open-sky-rain.hpp"
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>

namespace {
using namespace engine::render;
namespace gpu = engine::gpu::detail;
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
    // The clouds go on where the shaders wrap. A step of the drift is a step of the clouds, also across the seam.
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
    // After dusk the moon takes over, but only while there is one, and no sooner than the sun is gone up there.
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
        // The line goes sooner than the light, but not while it is bright.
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
    // What the game chooses: no line, no glow, no light on clouds.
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
    // The air makes a far flash redder, as it does the bolt.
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
    // The shader looks at the noise at these scales, and it repeats after 256 cells.
    for (double scale : {1., .125, 4., .5})
        expect(std::fmod(scale * gpu::rainRepeats, 256) == 0, "no jump where the drift wraps");
    expect(std::abs(b.streaks.x - a.streaks.x - .01f) < 3e-4f && std::abs(b.streaks.z - a.streaks.z - .001f) < 3e-4f, "small steps after years");
    r.any = false;
    expect(gpu::rainFrame(r, 0, {}).streaks.w == 0, "off when nothing falls");
}

// The table that ships is data. After a change of the formulas or of the colours of the sky write it anew with
//     engine-open-sky-high-tests --write-optics engine/device/open-sky-optics.hpp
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
} // namespace

int main(int count, char** words) {
    if (count == 3 && std::string(words[1]) == "--write-optics")
        return writeOptics(words[2]);
    settings();
    optics();
    rain();
    bolts();
    packing();
    maps();
    if (!failures)
        std::puts("open-sky-high: ok");
    return failures != 0;
}
