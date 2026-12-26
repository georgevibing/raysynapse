// CPU contracts for the clouds of the open sky: the cover that was asked for, clouds that stay with the air when its
// numbers wrap, storms, a map of the game, and the tiles that keep the maps up to date.
#include "open-sky-clouds.hpp"
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <string>

namespace {
using namespace engine;
using render::OpenSky;
using render::SkyCloudField;
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "open-sky-clouds: FAILED %s\n", what.c_str());
        ++failures;
    }
}
void near(double value, double wanted, double error, const std::string& what) {
    expect(std::abs(value - wanted) <= error, what + ": " + std::to_string(value) + ", not " + std::to_string(wanted));
}
OpenSky day(float cover, float heaps = 1, float thickness = 1300) {
    OpenSky s;
    s.time = 3600, s.driftX = 21600, s.driftZ = 7200;
    s.clouds = {.cover = cover, .heaps = heaps, .height = 1200, .thickness = thickness};
    return s;
}
// Share of the ground with cloud above it, over 100 km.
double measured(const OpenSky& s, int side = 80) {
    const SkyCloudField field(s);
    const double step = 100000. / side;
    int covered = 0, all = 0;
    for (int z = -side / 2; z < side / 2; ++z)
        for (int x = -side / 2; x < side / 2; ++x, ++all)
            covered += field.at(x * step + 310, z * step + 170).cover > .5f;
    return double(covered) / all;
}

void cover() {
    expect(!OpenSky{}.clouds.any(), "the default sky has no clouds");
    expect(SkyCloudField(OpenSky{}).at(0, 0).cover == 0, "nothing stands over a place without clouds");
    near(measured(day(0)), 0, 0, "no cover");
    for (const float asked : {.15f, .3f, .6f, .85f})
        near(measured(day(asked)), asked, .08, "heaps at a cover of " + std::to_string(asked));
    for (const float asked : {.3f, .6f, .85f})
        near(measured(day(asked, 0, 400)), asked, .08, "a layer at a cover of " + std::to_string(asked));
    near(measured(day(1, 0, 450)), 1, .01, "overcast");
    near(measured(day(1, 0, 200)), 1, .01, "a thin overcast");
    auto s = day(.3f);
    const double before = measured(s);
    s.clouds.seed = 8;
    near(measured(s), before, .06, "another seed has the same cover");
    double last = 0;
    for (int i = 1; i <= 25; ++i) { // No cover in between may jump.
        const double now = measured(day(float(i) / 25), 40);
        expect(now > last - .02 && now < last + (i < 25 ? .1 : .16), "the cover follows smoothly at " + std::to_string(i / 25.) + ": " + std::to_string(last) + " to " + std::to_string(now));
        last = now;
    }
}

void moving() {
    // The same air over another place, and the same sky with the numbers of the air counted from elsewhere.
    auto s = day(.45f);
    const SkyCloudField here(s), other(s, {50000, -61000});
    auto later = s;
    later.driftX += 7321, later.driftZ -= 40123;
    const SkyCloudField moved(later);
    int cloudy = 0;
    for (int i = 0; i < 400; ++i) {
        const double x = i % 20 * 1700. - 15000, z = i / 20 * 1900. - 17000;
        const auto a = here.at(x, z), b = other.at(x, z), c = moved.at(x + 7321, z - 40123);
        cloudy += a.cover > 0;
        // On an outline the last bit of a float may decide, so a thin edge may differ.
        expect(std::abs(a.cover - b.cover) < .2f && (a.cover < .3f || std::abs(a.top - b.top) < 40), "the origin of the numbers does not matter");
        expect(std::abs(a.cover - c.cover) < .2f && (a.cover < .3f || std::abs(a.top - c.top) < 40), "clouds go with the air");
    }
    expect(cloudy > 100 && cloudy < 320, "some of those places have clouds");
    // Across the wrap of the drift, the height of the tops changes no more than anywhere else.
    double most = 0;
    for (double x = 23990; x < 24010; x += .5) {
        s.driftX = -x, s.driftZ = 0;
        const auto a = SkyCloudField(s).at(0, 0);
        s.driftX = -x - .5;
        const auto b = SkyCloudField(s).at(0, 0);
        most = std::max(most, double(std::abs(a.cover - b.cover)));
    }
    expect(most < .1, "no jump where the numbers of the air wrap");
}

void life() {
    // In a second nothing jumps. In half an hour most heaps are others.
    auto s = day(.35f);
    auto next = s, late = s;
    next.time += 1, late.time += 2400;
    const SkyCloudField a(s), b(next), c(late);
    int jumps = 0, changed = 0, cloudy = 0;
    for (int i = 0; i < 2500; ++i) {
        const double x = i % 50 * 610., z = i / 50 * 590.;
        const auto p = a.at(x, z), q = b.at(x, z), r = c.at(x, z);
        jumps += std::abs(p.cover - q.cover) > .3f || (p.cover > .4f && q.cover > .4f && std::abs(p.top - q.top) > 120);
        cloudy += p.cover > .5f, changed += p.cover > .5f && (r.cover < .5f || std::abs(p.top - r.top) > 100);
    }
    expect(jumps < 25, "clouds change slowly: " + std::to_string(jumps) + " of 2500 places jumped in a second");
    expect(changed > cloudy / 2, "clouds come and go");
}

void storms() {
    auto s = day(0);
    s.clouds.wind = {10, 0};
    s.clouds.storms[2] = {.x = 20000, .z = -3000, .radius = 5000, .age = .5f, .anvil = 40000, .rain = 30};
    expect(s.clouds.any(), "a storm alone is a cloud");
    const SkyCloudField field(s);
    const auto core = field.at(20500, -3000);
    expect(core.cover == 1 && core.top > 11000, "the core reaches the ceiling: " + std::to_string(core.top));
    near(core.rain, 30, 6, "rain below the core");
    const auto far = field.at(36000, -3000);
    expect(far.cover > 0 && far.base > 9000, "the anvil reaches downwind");
    expect(far.rain == 0 && field.at(-20000, 0).cover == 0, "and nothing else is there");
    expect(core.holds(6000) && !far.holds(6000), "a plane at 6 km is in the core, not in the anvil");
    // Its base is ragged, higher at the rim, with a shelf where it goes to, and the maps reach down to all of it.
    double lowest = 1e9, highest = 0, ahead = 0, behind = 0;
    for (int i = -30; i <= 30; ++i) {
        const double low = field.at(20000 + i * 200., -3000).base;
        lowest = std::min(lowest, low), highest = std::max(highest, low < 3000 ? low : 0);
        (i > 21 && i < 28 ? ahead : behind) += i > 21 && i < 28 ? low / 6 : i > -28 && i < -21 ? low / 6 : 0;
    }
    expect(highest - lowest > 200, "the base of a storm is ragged: " + std::to_string(lowest) + " to " + std::to_string(highest));
    expect(behind - ahead > 200, "the shelf hangs lower ahead: " + std::to_string(ahead) + ", behind " + std::to_string(behind));
    const auto levels = render::detail::cloudState(s, {20000, -3000}, nullptr);
    float lowestFloor = 1;
    const render::detail::CloudReader reader{levels};
    for (int i = 0; i < 14400; ++i)
        lowestFloor = std::min(lowestFloor, reader.stormFloor(glm::vec2(levels.storms[4]) + glm::vec2(i % 120 - 60, i / 120 - 60) * .2f));
    expect(levels.heaps.y + lowestFloor - .04f > levels.reach.x, "the maps hold the shelf: " + std::to_string(lowestFloor));
    s.clouds.storms[2].age = 1;
    expect(SkyCloudField(s).at(20000, -3000).cover == 0, "a storm of age 1 is gone");
    auto wet = day(1, 0, 2500);
    wet.clouds.rain = 6;
    double sum = 0;
    const SkyCloudField rain(wet);
    for (int i = 0; i < 100; ++i)
        sum += rain.at(i * 700., 0).rain;
    expect(sum / 100 > 2 && sum / 100 <= 6, "it rains from a thick layer: " + std::to_string(sum / 100));
}

// A heap and a layer above it, with clear air between them.
void layers() {
    const SkyCloudField high(day(.8f, 1, 4000));
    int apart = 0;
    for (int i = 0; i < 4000; ++i) {
        const auto here = high.at(i % 64 * 700. - 22000, i / 64 * 700. - 22000);
        if (here.clearTo <= here.clearFrom)
            continue;
        ++apart;
        expect(here.clearFrom > here.base && here.clearTo < here.top, "clear air lies between two clouds");
        expect(!here.holds((here.clearFrom + here.clearTo) / 2) && here.holds((here.base + here.clearFrom) / 2) && here.holds((here.clearTo + here.top) / 2), "and is not in them");
    }
    expect(apart > 20, "a layer stands over some of the heaps");
    expect(render::detail::cloudNumbers(day(.35f).clouds).sheet < .01, "a few scraps of a layer are left out");
}

void maps() {
    const std::vector<std::uint8_t> half{0, 0, 255, 255};
    const render::SkyCoverMap map{.cover = half, .across = 4, .down = 1, .x = -20000, .z = -20000, .width = 40000};
    const SkyCloudField field(day(.1f, .5f), {}, &map);
    int left = 0, right = 0;
    for (int i = 0; i < 400; ++i) {
        const double z = i / 10 * 900. - 18000;
        left += field.at(-19000 + i % 10 * 1000., z).cover > 0, right += field.at(8000 + i % 10 * 1100., z).cover > 0;
    }
    int outside = 0;
    for (int i = 0; i < 1600; ++i)
        outside += field.at(-70000 + i % 40 * 1000., i / 40 * 1500. - 30000).cover > 0 && i % 40 < 38;
    expect(outside == 0, "nothing where the map is clear: " + std::to_string(outside));
    expect(left <= 4 && right > 380, // A wide cloud may reach over the border.
           "a map says where clouds are: " + std::to_string(left) + " and " + std::to_string(right));
    try {
        const render::SkyCoverMap small{.cover = half, .across = 4, .down = 4, .width = 100};
        (void)SkyCloudField(day(.1f), {}, &small);
        expect(false, "a map that is too small is refused");
    } catch (const std::invalid_argument& e) {
        expect(std::string(e.what()).starts_with("SkyCoverMap::cover"), "the message names the map");
    }
}

void tiles() {
    using namespace gpu::detail;
    const auto medium = cloudSizes(render::SkyTier::medium), low = cloudSizes(render::SkyTier::low);
    near(double(medium.columns) * medium.columns * medium.layers(false) * 4 / 1e6, 24.8, .1, "megabytes of the boxes on medium");
    expect(low.layers(false) == 0 && low.layers(true) == 14, "low has no boxes, only room for storms");
    auto s = day(.3f);
    s.clouds.storms[1] = {.x = 9000, .z = 9000, .radius = 4000};
    const auto f = cloudFrame(s, {5000, 60, -9000}, medium, {});
    std::vector<CloudTask> out, again;
    CloudSchedule plan(medium), twin(medium);
    // The start writes every tile once, and no program asks for more blocks than there are in a frame.
    std::map<std::pair<int, int>, std::set<std::pair<int, int>>> seen;
    int written = 0;
    for (int step = 0; step < CloudSchedule::startSteps; ++step) {
        plan.start(f, step, out), twin.start(f, step, again);
        std::map<int, int> blocks;
        for (const auto& w : out) {
            expect(++blocks[int(w.pass)] <= 32, "blocks of constants in a frame");
            expect(int(w.groups.z) == w.tiles.size.y && int(w.groups.x) * 8 == w.tiles.size.x, "groups of a tile");
            for (int i = 0; i < w.tiles.size.y; ++i, ++written)
                seen[{int(w.pass), w.tiles.size.z}].insert({int(w.tiles.tiles[std::size_t(i)].x), int(w.tiles.tiles[std::size_t(i)].y)});
        }
    }
    std::size_t different = 0;
    for (const auto& [key, places] : seen)
        different += places.size();
    expect(different == std::size_t(written), "no tile twice at the start");
    expect(written == 36 + 2 * 144 + 3 * 144 + 36, "all tiles at the start: " + std::to_string(written));
    // Later every tile comes round in its time, the near ones first, and the same state gives the same tiles.
    seen.clear();
    std::map<std::pair<int, int>, float> close; // Tiles of the first box within 2.4 km, by their first texel.
    for (int i = 0; i < 1160; ++i) {
        plan.frame(f, out), twin.frame(f, again);
        expect(out.size() == again.size() && (out.empty() || std::memcmp(&out[0].tiles, &again[0].tiles, sizeof(CloudTiles)) == 0), "the same tiles for the same state");
        expect(out.size() <= 5, "a few tiles in a frame");
        int renewed = 0;
        for (const auto& w : out)
            for (int k = 0; k < w.tiles.size.y; ++k) {
                const auto t = w.tiles.tiles[std::size_t(k)];
                seen[{int(w.pass), w.tiles.size.z}].insert({int(t.x), int(t.y)});
                if (w.pass != CloudStep::boxes || w.tiles.size.z >= medium.boxes)
                    continue;
                ++renewed;
                const glm::vec2 d = glm::max(glm::vec2(0), glm::max(glm::vec2(t.z, t.w) - glm::vec2(f.eye), glm::vec2(f.eye) - glm::vec2(t.z, t.w) - 1.28f));
                if (w.tiles.size.z == 0 && glm::length(d) < 2.4f && i < 150)
                    close[{int(t.x), int(t.y)}] = glm::length(d);
            }
        expect(renewed <= 2, "two tiles of the boxes in a frame at most");
    }
    expect(close.size() >= 16, "the near tiles are new after 144 frames: " + std::to_string(close.size()));
    for (int i = 0; i < 3; ++i)
        expect(seen[{int(CloudStep::boxes), i}].size() == 144, "every tile of every box comes round: " + std::to_string(seen[{int(CloudStep::boxes), i}].size()));
    expect(seen[{int(CloudStep::boxes), 3}].size() == 36, "and those of a storm");
    expect(seen[{int(CloudStep::columns), 0}].size() == 144 && seen[{int(CloudStep::columns), 1}].size() == 144 && seen[{int(CloudStep::high), 0}].size() == 36, "so do the far maps");
    // The way of the camera only makes tiles later that lie behind it.
    const auto count = [&](glm::vec2 ahead) {
        CloudSchedule some(medium);
        for (int step = 0; step < CloudSchedule::startSteps; ++step)
            some.start(f, step, out);
        int behind = 0, before = 0;
        for (int i = 0; i < 1152; ++i) {
            some.frame(f, out, ahead);
            for (const auto& w : out)
                for (int k = 0; k < w.tiles.size.y && w.pass == CloudStep::boxes && w.tiles.size.z == 0; ++k)
                    ++(w.tiles.tiles[std::size_t(k)].w + .64f > f.eye.y ? behind : before);
        }
        return glm::ivec2(before, behind);
    };
    const auto all = count({0, 0}), north = count({0, -1});
    expect(std::abs(all.x - north.x) <= all.x / 20 && north.y < all.y * 4 / 5, "tiles behind the camera wait: " + std::to_string(all.y) + " to " + std::to_string(north.y));
    // A tile that stays as it is has no cloud, now and at its next turn.
    auto few = day(.012f);
    for (const float cover : {0.f, .012f}) {
        few.clouds.cover = cover;
        few.clouds.storms = {};
        const auto g = cloudFrame(few, {5000, 60, -9000}, medium, {});
        CloudSchedule sparse(medium);
        for (int step = 0; step < CloudSchedule::startSteps; ++step)
            sparse.start(g, step, again);
        std::map<std::pair<int, int>, glm::vec2> empty;
        for (const auto& w : again)
            for (int k = 0; k < w.tiles.size.y && w.pass == CloudStep::boxes && w.tiles.size.z == 0; ++k)
                empty[{int(w.tiles.tiles[std::size_t(k)].x), int(w.tiles.tiles[std::size_t(k)].y)}] = glm::vec2(w.tiles.tiles[std::size_t(k)].z, w.tiles.tiles[std::size_t(k)].w);
        const auto tilesHere = empty.size();
        for (int i = 0; i < 1500; ++i) {
            sparse.frame(g, again);
            for (const auto& w : again)
                for (int k = 0; k < w.tiles.size.y && w.pass == CloudStep::boxes && w.tiles.size.z == 0 && i > 600; ++k)
                    empty.erase({int(w.tiles.tiles[std::size_t(k)].x), int(w.tiles.tiles[std::size_t(k)].y)});
        }
        expect(cover > 0 ? !empty.empty() && empty.size() < tilesHere : empty.size() == tilesHere, "empty tiles are left alone: " + std::to_string(empty.size()));
        const SkyCloudField field(few);
        for (const auto& [texel, at] : empty)
            for (int k = 0; k < 169; ++k) {
                const glm::dvec2 place = (glm::dvec2(at) + glm::dvec2(k % 13, k / 13) * (1.28 / 12) - glm::dvec2(g.place)) * 1000.;
                expect(field.at(place.x, place.y).cover == 0, "a tile that was left alone has no cloud");
            }
    }
    // A tile keeps its corner in the endless air when the camera flies on: that is what lets its texels stay.
    const auto corner = [&](glm::dvec3 eye) {
        const auto g = cloudFrame(s, eye, medium, {});
        CloudSchedule(medium).start(g, CloudSchedule::farSteps, again);
        std::map<std::pair<int, int>, glm::dvec2> where;
        for (const auto& w : again)
            for (int i = 0; i < w.tiles.size.y; ++i)
                if (const auto t = w.tiles.tiles[std::size_t(i)]; w.pass == CloudStep::boxes && w.tiles.size.z == 0)
                    where[{int(t.x), int(t.y)}] = glm::dvec2(t.z, t.w) + glm::dvec2(g.unit) * 24.;
        return where;
    };
    const auto a = corner({5000, 60, -9000}), b = corner({5800, 60, -9000});
    int kept = 0;
    for (const auto& [texel, place] : a)
        if (const auto at = b.find(texel); at != b.end())
            kept += glm::length(at->second - place) < 1e-3;
    expect(kept > 0 && !a.empty(), "tiles stay where they are in the air");
    // The numbers of the model that the shapes were made with.
    const auto n = render::detail::cloudNumbers(day(.35f).clouds);
    near(n.sizes[0], .27945, .3, "clouds of the first size");
    expect(f.reach.x < 1.2f && f.reach.y > 13, "the levels hold the storm");
}
} // namespace

int main() {
    cover();
    moving();
    life();
    storms();
    layers();
    maps();
    tiles();
    if (failures)
        return 1;
    std::puts("open-sky-clouds: ok");
}
