#pragma once
// The clouds of render::OpenSky in numbers: how many clouds of which size give the asked cover, and what stands over a
// place. The shaders follow the same rules from the same whole numbers, so a game can ask here whether it rains on the
// player or whether a plane is in cloud. Needs GLM alone. Lengths inside are kilometres.
#include "open-sky.hpp"
#include <span>

namespace engine::render {
// A map of the game's own that says where clouds are: 0 clear, 255 closed. Rows run toward +Z. It covers a square of the
// world and its border goes on outside of it. The look of the clouds still comes from SkyClouds.
struct SkyCoverMap {
    std::span<const std::uint8_t> cover; // across * down values, kept alive by the caller.
    unsigned across = 0, down = 0;
    double x = 0, z = 0;  // World metres of the corner with the smallest X and Z.
    double width = 0;     // Metres along each side. 0: there is no map.
    float weight = 1;     // 0 follows SkyClouds::cover, 1 the map. [0, 1].
};
// What is above a place on the ground.
struct SkyCloudsHere {
    float cover = 0;          // 0 none, 1 thick cloud. The edges and clouds that dissolve lie between.
    float base = 0, top = 0;  // Metres above the sea, of the lowest base and the highest top. Both 0 where there is none.
    float rain = 0;           // Millimetres an hour that fall there.
    float clearFrom = 0, clearTo = 0; // The widest clear air between two clouds, one above the other. Both 0 for one cloud.
    [[nodiscard]] bool holds(float height) const { return cover > 0 && height > base && height < top && !(height > clearFrom && height < clearTo); }
};

namespace detail {
inline constexpr double cloudUnit = 24; // CLOUD_UNIT: what repeats in the moving air repeats after so many kilometres.
inline constexpr std::array<float, 4> cloudCells{.6f, 1.2f, 2.4f, 4.8f};
inline constexpr double cloudHeaped = .34; // The most of the ground that heaps cover. What is left becomes a layer.

inline double cloudMod(double a, double b) { return a - b * std::floor(a / b); }
inline double cloudEase(double a, double b, double x) {
    const double t = std::clamp((x - a) / (b - a), 0., 1.);
    return t * t * (3 - 2 * t);
}
// The level of the field of a layer that leaves `share` of the ground above it, for cells and for rolls: quantiles that
// were measured over 24 skies. A layer shows where it is thicker than about 130 m, so a thin one starts lower. The more it
// covers, the lower: its last gaps close where the field has no lumps.
inline double cloudLevel(double share, double rolls, double thick) {
    constexpr std::size_t n = 14;
    constexpr std::array<double, n> shares{1, .995, .95, .9, .8, .7, .6, .5, .4, .3, .2, .1, .05, .005};
    constexpr std::array<double, n> cells{-.3, .142, .227, .269, .329, .380, .432, .491, .553, .609, .662, .724, .765, .848};
    constexpr std::array<double, n> waves{-.3, .209, .290, .331, .387, .432, .472, .513, .553, .594, .639, .693, .733, .813};
    const auto at = [&](std::size_t i) { return cells[i] * (1 - rolls) + waves[i] * rolls; };
    const double thin = std::pow((.12 + (.115 - .035 * rolls) * cloudEase(.3, .8, share)) / thick, 2) / 3.5;
    for (std::size_t i = 1; i < n; ++i)
        if (share >= shares[i])
            return at(i - 1) + (at(i) - at(i - 1)) * (shares[i - 1] - share) / (shares[i - 1] - shares[i]) - thin;
    return at(n - 1) + .15 * (1 - share / shares[n - 1]);
}

// What the state comes to.
struct CloudNumbers {
    double heaps = 0, full = 0;       // How many heaps there are, and how many cover all that heaps can.
    double sheet = 0;                 // Share of the rest under a layer.
    double sheetBase = 0, sheetThick = 0, level = 0;
    std::array<double, 4> sizes{};    // Of the clouds in the four sizes of cell.
    double skew = 2, aspect = 1;      // Power of the sizes, height over width.
};
// Expected share of the ground under heaps, by the rules of cloudHeap and cloudCrowd in the shader.
inline double cloudShare(double heaps, const CloudNumbers& n, const SkyClouds& c) {
    constexpr std::array<double, 5> spread{-1.6, -.8, 0, .8, 1.6}, weight{.12, .23, .3, .23, .12};
    const double area = .04 + .1 / (n.skew + 1) + .0625 / (2 * n.skew + 1);
    const auto grown = [](double v) { return v <= 0 ? 0 : v >= .15 ? v - .075 : v * v / .3; };
    double sum = 0;
    for (std::size_t i = 0; i < 5; ++i)
        for (std::size_t j = 0; j < 5; ++j) {
            const double m = (1 + c.groups * (2 * cloudEase(.3, .7, .5 + .135 * spread[i]) - 1)) *
                             (1 + c.streets * (2 * cloudEase(.3, .7, .5 + .17 * spread[j]) - 1));
            double open = 1;
            for (const double size : n.sizes) {
                const double p = std::max(0., heaps * m * size);
                open *= 1 - 1.6 * area * (grown(p) - grown(p - 1));
            }
            sum += weight[i] * weight[j] * (1 - open);
        }
    return sum * (1 - .36 * sum);
}
inline CloudNumbers cloudNumbers(const SkyClouds& c) {
    CloudNumbers n;
    const double deep = c.thickness / 1000., large = cloudEase(.3, 3, deep), shift = c.size * 2. - 1;
    constexpr std::array<double, 4> flat{.45, .8, 1.1, .25}, tall{.15, .35, .9, 1.3};
    for (std::size_t i = 0; i < 4; ++i)
        n.sizes[i] = std::max(.02, std::lerp(flat[i], tall[i], large) * (1 + shift * (double(i) - 1.5) / 1.5 * .9));
    n.aspect = std::lerp(.35, 1.1, cloudEase(.3, 3.5, deep));
    // Heaps never fill the sky. What they cannot cover becomes a layer that spreads from their upper half, but a few
    // scraps of a layer would only look lost.
    const double want = double(c.cover) * c.heaps, most = cloudHeaped;
    const double heaped = want <= .3 ? want : std::min(want, .3 + (most - .3) * (1 - std::exp(-(want - .3) / (most - .3))));
    n.sheet = std::clamp(1 - (1 - c.cover) / (1 - heaped), 0., 1.);
    n.sheet *= std::lerp(1, cloudEase(0, .12, n.sheet), double(c.heaps));
    const auto demand = [&](double share) {
        double low = 0, high = 6;
        for (int i = 0; i < 24; ++i) {
            const double middle = (low + high) / 2;
            (cloudShare(middle, n, c) < share ? low : high) = middle;
        }
        return (low + high) / 2;
    };
    n.heaps = heaped > 0 ? demand(heaped) : 0;
    n.full = demand(most);
    n.sheetThick = std::lerp(std::max(.28, deep), std::clamp(.3 * deep, .28, .45), double(c.heaps)); // Thinner ones would never close.
    n.sheetBase = c.height / 1000. + c.heaps * .3 * deep;
    n.level = cloudLevel(n.sheet, c.rolls, n.sheetThick);
    return n;
}

// Constants of the cloud shaders, as open-sky-cloud-shape.slang lays them out and explains them.
struct alignas(16) CloudFrame {
    glm::vec4 place{0, 0, 0, 1};
    glm::ivec4 unit{0};
    glm::vec4 drift{0};
    glm::vec4 eye{0};
    glm::vec4 nearRise{0};
    std::array<glm::vec4, 3> boxes{};
    glm::vec4 farPlace{0}, farWide{0}, highPlace{0};
    glm::vec4 reach{0};
    glm::vec4 heaps{0}, habit{0}, sizes{0};
    glm::vec4 sheet{0}, weave{0};
    glm::vec4 wind{0}, streets{0};
    glm::vec4 matter{0}, rain{0};
    glm::vec4 map{0, 0, 1, 0};
    std::array<glm::vec4, 8> storms{};
};
static_assert(sizeof(CloudFrame) == 30 * 16);

// The part of the constants that says what the clouds are. `eye` is a place in the scene, in metres: the numbers are
// most exact around it.
inline CloudFrame cloudState(const OpenSky& s, glm::dvec2 eye, const SkyCoverMap* map = nullptr) {
    const auto& c = s.clouds;
    const auto n = cloudNumbers(c);
    CloudFrame f;
    const glm::dvec2 air = glm::dvec2(-s.driftX, -s.driftZ) / 1000., e = eye / 1000. + air; // The camera in endless air.
    const glm::dvec2 unit = glm::floor(e / cloudUnit), place = air - unit * cloudUnit, at = e - unit * cloudUnit;
    const double whole = std::floor(s.time);
    f.place = {place, s.time - whole, 1};
    f.unit = {glm::ivec2(unit), int(whole), int(c.seed)};
    f.eye = {at, 0, 0};
    f.drift.z = float(cloudMod(1.2 * s.time / 1000, cloudUnit)); // Billows rise by 1.2 metres a second.
    const double speed = glm::length(glm::dvec2(c.wind));
    const glm::dvec2 along = speed > .1 ? glm::dvec2(c.wind) / speed : glm::dvec2(1, 0);
    // Streets lie along the wind, in the two nearest of eight fixed directions, so they never turn as a whole.
    constexpr double part = std::numbers::pi / 8;
    const double turn = cloudMod(std::atan2(along.y, along.x) / part, 8), first = std::floor(turn);
    const auto way = [&](double i) { const double a = std::fmod(i, 8) * part; return glm::vec2(std::cos(a), std::sin(a)); };
    f.wind = {along, 1 - (turn - first), turn - first};
    f.streets = {way(first), way(first + 1)};
    const bool mapped = map && map->width > 0 && map->weight > 0;
    const double base = c.height / 1000., tall = c.thickness / 1000.;
    const double heaps = mapped ? std::max(.001, n.heaps) : n.heaps, sheet = mapped ? std::max(.001, n.sheet) : n.sheet;
    double low = 1e3, top = .5;
    if (heaps > 0)
        low = std::min(low, base), top = std::max(top, base + tall * 1.15 + .25);
    if (sheet > 0)
        low = std::min(low, n.sheetBase - .1), top = std::max(top, n.sheetBase + n.sheetThick * 1.35 + .3);
    const double anvil = c.ceiling / 1000., plain = top;
    bool wet = c.rain > 0, stormy = false;
    for (std::size_t i = 0; i < c.storms.size(); ++i) {
        const auto& storm = c.storms[i];
        if (storm.radius <= 0)
            continue;
        const glm::dvec2 middle = glm::dvec2(storm.x, storm.z) / 1000. + place;
        f.storms[2 * i] = {middle, storm.radius / 1000, storm.age};
        f.storms[2 * i + 1] = {anvil + 1.2, storm.anvil / 1000, storm.rain, float(i)};
        stormy = true, wet = wet || storm.rain > 0;
    }
    if (stormy)
        low = std::min(low, base), top = std::max(top, anvil + 1.7);
    if (low > 1e2)
        low = base; // No clouds at all.
    f.reach = {low - (stormy ? wet ? .8 : .5 : wet ? .6 : .25), top, plain, stormy ? anvil : 0}; // Room for scraps, and for the shelf of a storm.
    f.heaps = {heaps, base, tall, n.aspect};
    f.habit = {c.groups, c.streets, n.skew, c.shear};
    f.sizes = {n.sizes[0], n.sizes[1], n.sizes[2], n.sizes[3]};
    f.sheet = {sheet, n.sheetBase, n.sheetThick, c.rolls};
    f.weave = {.06, c.ragged, wet ? .6 : 0, n.level};
    f.matter = {120 * c.density, .15, .004, 1};
    f.rain = {c.rain, 14 * c.density, n.full, c.heaps};
    if (mapped)
        f.map = {-(glm::dvec2(map->x, map->z) / 1000. + place), map->width / 1000, std::min(1.f, map->weight)};
    return f;
}

// The rules of open-sky-cloud-bodies.slang for one column. Names and numbers are the same there.
struct CloudReader {
    CloudFrame cloud;
    const SkyCoverMap* map = nullptr;

    struct Puff { glm::vec3 head, foot; float headSize, footSize, soft; };
    // What stands in the column: the highest and lowest point, and how much of it has not dissolved.
    struct Column { float top = -1e3f, base = 1e3f, solid = 0; };
    using Dice = glm::uvec3;

    [[nodiscard]] Dice dice(glm::ivec2 cell, std::uint32_t salt) const {
        Dice v(std::uint32_t(cell.x), std::uint32_t(cell.y), salt * 747796405u + std::uint32_t(cloud.unit.w));
        v = v * 1664525u + 1013904223u;
        v.x += v.y * v.z, v.y += v.z * v.x, v.z += v.x * v.y;
        v ^= v >> 16u;
        v.x += v.y * v.z, v.y += v.z * v.x, v.z += v.x * v.y;
        return v;
    }
    static glm::vec3 rand(Dice v) { return glm::vec3(v >> 8u) / 16777216.f; }
    static float ease(float a, float b, float x) {
        const float t = std::clamp((x - a) / (b - a), 0.f, 1.f);
        return t * t * (3 - 2 * t);
    }
    static float mix(float a, float b, float t) { return a + (b - a) * t; }
    static float share(float v) { return std::clamp(v, 0.f, 1.f); }
    static glm::vec2 circle(float a) { return {std::cos(a), std::sin(a)}; }
    [[nodiscard]] glm::ivec2 whole(glm::ivec2 cell, float size) const { return cell + glm::ivec2(cloud.unit) * int(24 / size + .5f); }
    [[nodiscard]] glm::vec2 wind() const { return {cloud.wind.x, cloud.wind.y}; }

    [[nodiscard]] float corners(glm::ivec2 c, glm::vec2 f, std::uint32_t salt) const {
        const glm::vec2 u = f * f * (3.f - 2.f * f);
        const auto h = [&](int x, int y) { return rand(dice(c + glm::ivec2(x, y), salt)).x; };
        return mix(mix(h(0, 0), h(1, 0), u.x), mix(h(0, 1), h(1, 1), u.x), u.y);
    }
    [[nodiscard]] float field(glm::vec2 air, float size, std::uint32_t salt) const {
        const glm::vec2 p = air / size, i = glm::floor(p);
        return corners(whole(glm::ivec2(i), size), p - i, salt);
    }
    [[nodiscard]] float bands(glm::vec2 air, glm::vec2 along, float apart, std::uint32_t salt) const {
        const glm::vec2 q = air + glm::vec2(cloud.unit) * 24.f, p(glm::dot(q, along) / (6 * apart), glm::dot(q, {-along.y, along.x}) / apart);
        const glm::vec2 i = glm::floor(p);
        return corners(glm::ivec2(i), p - i, salt);
    }
    // Share of heaps over their most, and of a layer over the rest, as the map of the game asks for.
    [[nodiscard]] glm::vec2 asked(glm::vec2 air) const {
        const glm::vec2 uv = glm::clamp((air + glm::vec2(cloud.map)) / cloud.map.z, 0.f, 1.f);
        const auto at = [&](float u, unsigned n) { return std::clamp(u * float(n) - .5f, 0.f, float(n - 1)); };
        const float x = at(uv.x, map->across), y = at(uv.y, map->down);
        const auto i = std::size_t(x), j = std::size_t(y), i1 = std::min<std::size_t>(i + 1, map->across - 1), j1 = std::min<std::size_t>(j + 1, map->down - 1);
        const auto texel = [&](std::size_t a, std::size_t b) { return float(map->cover[b * map->across + a]) / 255; };
        const float s = mix(mix(texel(i, j), texel(i1, j), x - float(i)), mix(texel(i, j1), texel(i1, j1), x - float(i)), y - float(j));
        const float h = std::min(s * cloud.rain.w, float(cloudHeaped));
        const float rest = share(1 - (1 - s) / (1 - h));
        return {h / float(cloudHeaped), rest * mix(1, ease(0, .12f, rest), cloud.rain.w)};
    }
    [[nodiscard]] float crowd(glm::vec2 air) const {
        float c = cloud.heaps.x;
        const float g = .6f * field(air, 12, 40) + .4f * field(air, 4.8f, 41);
        c *= mix(1, 2 * ease(.3f, .7f, g), cloud.habit.x);
        if (cloud.habit.y > 0) {
            const float street = cloud.wind.z * bands(air, {cloud.streets.x, cloud.streets.y}, 3.2f, 42) +
                                 cloud.wind.w * bands(air, {cloud.streets.z, cloud.streets.w}, 3.2f, 43);
            c *= mix(1, 2 * ease(.3f, .7f, street), cloud.habit.y);
        }
        if (cloud.map.w > 0)
            c = mix(c, cloud.rain.z * std::log(1 - .75f * asked(air).x) / std::log(.25f), cloud.map.w);
        for (std::size_t i = 0; cloud.reach.w > 0 && i < 4; ++i) // Air sinks around a storm.
            if (const auto& a = cloud.storms[2 * i]; a.z > 0)
                c *= mix(1, ease(2, 5, glm::length(air - glm::vec2(a)) / a.z), .9f * ease(0, .2f, a.w) * (1 - ease(.8f, 1, a.w)));
        return c;
    }
    [[nodiscard]] float floorAt(glm::vec2 air) const { return .08f * (field(air, 3, 50) - .5f); }
    // How much higher than the bases of other clouds the ragged base of a storm hangs: cloudStormFloor.
    [[nodiscard]] float stormFloor(glm::vec2 air) const {
        float shift = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            const auto& a = cloud.storms[2 * i];
            if (a.z <= 0)
                continue;
            const glm::vec2 d = (air - glm::vec2(a)) / a.z;
            const float q = glm::length(d);
            if (q > 2.6f)
                continue;
            const float ahead = glm::dot(d, wind()) / std::max(.01f, q), out = q + .35f * (field(air, 2.4f, 53) - .5f), band = (out - 1.15f) / .2f;
            const float shelf = .45f * ease(.35f, .85f, ahead) * std::exp(-band * band) * (cloud.storms[2 * i + 1].z > 0 ? 1.f : .3f);
            const float rags = .35f * (field(air, 1.2f, 54) - .5f) + .2f * (field(air, .48f, 55) - .5f);
            shift += (.55f * ease(.75f, 1.7f, out) + rags - shelf) * (1 - ease(2, 2.6f, q));
        }
        return shift;
    }

    void puff(Column& o, glm::vec2 air, glm::vec2 foot, float low, float z, float r, float soft, bool stands, float tail = 0) const {
        if (r < .015f)
            return;
        const float y = std::max(z - r, -.25f * r), up = std::max(0.f, y), from = std::max(0.f, y - tail);
        const glm::vec2 head = foot + wind() * cloud.habit.w * up, start = stands ? foot : foot + wind() * cloud.habit.w * from;
        const float headY = low + y, startY = low + (stands ? -.25f * r : from), startSize = stands ? r * 1.15f : .9f * r;
        const glm::vec2 lean = head - start, d = air - start;
        const float length2 = glm::dot(lean, lean), t = length2 > 1e-6f ? share(glm::dot(d, lean) / length2) : 1;
        const float size = mix(startSize, r, t), away = glm::length(d - lean * t);
        if (away >= size)
            return;
        const float half = std::sqrt(size * size - away * away);
        const float top = mix(startY, headY, t) + half, base = std::max(stands ? low : -1e3f, std::min(startY, headY) - half);
        if (top <= base) // The rim of a dome ends below its flat base.
            return;
        o.top = std::max(o.top, top), o.base = std::min(o.base, base);
        o.solid = std::max(o.solid, share(2 * half / .18f) * (1 - .7f * ease(.45f, 1, soft)));
    }
    // The cloud of a cell. Its radius is 0 where there is none.
    struct Heap { glm::vec2 centre{0}; float radius = 0, high = 0, fall = 0, part = 0; std::uint32_t life = 1, since = 0, salt = 0; glm::ivec2 whole{0}; };
    [[nodiscard]] Heap heapOf(int level, glm::ivec2 cell) const {
        const float size = cloudCells[std::size_t(level)];
        Heap h;
        h.whole = whole(cell, size);
        const auto v = dice(h.whole, std::uint32_t(level));
        h.life = std::uint32_t((1000.f + 900.f * rand(v).x) * (1.f + .35f * float(level)));
        const std::uint32_t t = std::uint32_t(cloud.unit.z) + (v.y >> 4u) % h.life;
        h.since = t % h.life, h.salt = 16u + std::uint32_t(level) + (t / h.life) * 64u, h.part = cloud.place.z;
        const float age = (float(h.since) + h.part) / float(h.life);
        const auto a = rand(dice(h.whole, h.salt));
        h.centre = (glm::vec2(cell) + .5f + (glm::vec2(a) - .5f) * .8f) * size;
        const float grown = share((crowd(h.centre) * cloud.sizes[level] - a.z) / .15f);
        if (grown <= .01f)
            return h;
        const auto b = rand(dice(h.whole, h.salt + 32u));
        const float up = ease(0, .3f, age), late = ease(.62f, 1, age);
        const float r = size * mix(.2f, .45f, std::pow(b.x, cloud.habit.z)) * std::sqrt(grown), little = 1 - ease(.1f, .6f, r);
        const float most = 2 * r * cloud.heaps.w * mix(.6f, 1.5f, b.y) * mix(1, .45f, little);
        h.high = cloud.heaps.z * (1 - std::exp(-1.2f * most / cloud.heaps.z)) * mix(.35f, 1, up) * std::sqrt(grown);
        h.fall = std::max(late, .75f * little * b.z);
        const float radius = r * mix(.65f, 1, up) * (1 - .3f * late) * ease(0, .06f, age) * (1 - ease(.94f, 1, age));
        h.radius = radius <= .02f ? 0 : radius;
        return h;
    }
    // Whether no cloud comes closer than `margin` to a square of air. Says no when it is not sure.
    [[nodiscard]] bool clear(glm::vec2 corner, float width, float margin) const {
        if (cloud.sheet.x > .001f || cloud.map.w > 0)
            return false;
        const auto away = [&](glm::vec2 at) { return glm::length(glm::max(glm::vec2(0), glm::max(corner - at, at - corner - width))); };
        for (std::size_t i = 0; i < 4; ++i)
            if (const auto& a = cloud.storms[2 * i]; a.z > 0 && away(glm::vec2(a)) < 2.6f * a.z + cloud.habit.w * cloud.storms[2 * i + 1].x + margin)
                return false;
        if (cloud.heaps.x <= 0)
            return true;
        for (int level = 0; level < 4; ++level) {
            const float size = cloudCells[std::size_t(level)], reach = 1.3f * size + cloud.habit.w * cloud.heaps.z + margin; // No cloud of this size reaches farther.
            const glm::ivec2 from(glm::floor((corner - reach) / size)), to(glm::floor((corner + width + reach) / size));
            for (int z = from.y; z <= to.y; ++z)
                for (int x = from.x; x <= to.x; ++x)
                    if (const auto h = heapOf(level, {x, z}); h.radius > 0 && away(h.centre) < 2.4f * h.radius + cloud.habit.w * h.high + margin)
                        return false;
        }
        return true;
    }
    void heap(Column& o, glm::vec2 air, int level, glm::ivec2 cell) const {
        const auto h = heapOf(level, cell);
        if (h.radius <= 0 || glm::length(air - h.centre) > 3 * h.radius + cloud.habit.w * h.high)
            return;
        const glm::ivec2 w = h.whole;
        const glm::vec2 centre = h.centre;
        const float radius = h.radius, high = h.high, fall = h.fall, part = h.part;
        const std::uint32_t life = h.life, since = h.since, salt = h.salt;
        const float low = cloud.heaps.y + floorAt(centre);
        const auto aged = [&](glm::vec2 off) { return share(fall + cloud.weave.y * .6f * ease(-.2f, .9f, glm::dot(off, wind()) / radius)); };
        const auto c0 = rand(dice(w, salt + 33u));
        const float turn = c0.x * 2 * std::numbers::pi_v<float>, stretch = mix(1, 1.8f, c0.y);
        const glm::vec2 along = circle(turn);
        for (int i = 0; i < 2 + level; ++i) {
            const auto c = rand(dice(w, salt + 1024u * std::uint32_t(i + 1)));
            const float away = std::sqrt((float(i) + .6f * c.x) / float(2 + level));
            glm::vec2 off = circle(2.39996323f * float(i) + 1.5f * c.y) * away * .7f * radius;
            off += along * glm::dot(off, along) * (stretch - 1);
            const float dome = radius * mix(.45f, .68f, c.z) * mix(1, .75f, away);
            puff(o, air, centre + off, low, std::min(high, 1.3f * dome) * mix(.3f, .75f, c.x), dome, aged(off), true);
        }
        const int stages = level < 3 ? 4 : 5;
        const float span = float(life) / float(3 + level);
        for (int k = 0; k < 1 + level; ++k) {
            const auto c = rand(dice(w, salt + 1024u * std::uint32_t(k + 9)));
            const float away = k == 0 ? .15f * c.x : mix(.35f, .8f, c.x);
            glm::vec2 off = circle(2.39996323f * float(k) + 2 * c.y + turn) * away * .7f * radius;
            off += along * glm::dot(off, along) * (stretch - 1);
            const float wide = radius * mix(.3f, .48f, c.z) * mix(1, .75f, away), tower = std::min(5 * wide, high * mix(.65f, 1, c.y) * (1 - .55f * away * away));
            for (int j = 0; j < stages; ++j) {
                float f = (float(since % std::uint32_t(span)) + part) / span + (float(j) + .6f * c.x) / float(stages);
                const std::uint32_t again = since / std::uint32_t(span) + (f >= 1 ? 0u : 1u);
                f -= std::floor(f);
                const auto e = rand(dice(w, salt + 1024u * (16u + std::uint32_t(k * 8 + j) + 64u * again)));
                const float ball = wide * mix(.8f, 1.15f, e.x) * mix(1.1f, .72f, f) * ease(0, .2f, f) * (1 - ease(.82f, 1, f));
                const float z = tower * (1 - std::pow(1 - f, 1.7f)) * mix(.85f, 1, e.z);
                const float below = tower * (std::pow(std::min(1.f, 1 - f + 1 / float(stages)), 1.7f) - std::pow(1 - f, 1.7f));
                const glm::vec2 sway = (glm::vec2(e.y, e.z) - .5f) * .8f * wide * ease(0, .3f, f);
                puff(o, air, centre + off + sway, low, z, ball, std::max(aged(off + sway) * (1 - .6f * f), .8f * ease(.72f, 1, f)), z < 1.6f * ball, std::max(.3f * ball, below - .5f * ball));
            }
        }
    }
    void storm(Column& o, glm::vec2 air, int index) const {
        const auto &a = cloud.storms[std::size_t(2 * index)], &b = cloud.storms[std::size_t(2 * index + 1)];
        if (a.z <= 0 || a.w <= 0 || a.w >= 1)
            return;
        const float grow = ease(0, .3f, a.w), fall = ease(.7f, 1, a.w), r = a.z * mix(.45f, 1, grow) * (1 - .5f * fall), low = cloud.heaps.y;
        const float high = (b.x - low) * mix(.2f, 1, grow) * (1 - .35f * fall);
        const glm::vec2 at(a.x, a.y);
        const glm::ivec2 w(int(b.w), index);
        for (int i = 0; i < 8; ++i) {
            const auto c = rand(dice(w, 900u + std::uint32_t(i)));
            const float out = std::sqrt((float(i) + .5f) / 8);
            puff(o, air, at + circle(2.39996323f * float(i) + c.y) * out * r, low, high * mix(.16f, .32f, c.x) * (1 - .5f * out), r * mix(.42f, .6f, c.z), fall, true);
        }
        for (int k = 0; k < 12; ++k) {
            const auto c = rand(dice(w, 920u + std::uint32_t(k)));
            const bool line = k > 5;
            const float turn = line ? std::atan2(-cloud.wind.y, -cloud.wind.x) + (c.x - .5f) * 1.1f + .5f : 1.2566f * float(k) + c.x;
            const float out = k == 0 ? 0 : line ? mix(.8f, 1.8f, (float(k) - 6 + c.y) / 6) : mix(.45f, .75f, c.y);
            const float tall = k == 0 ? 1.03f : line ? mix(.62f, .12f, out - .8f) : mix(.5f, .9f, c.z);
            const float wide = k == 0 ? .6f : line ? mix(.36f, .2f, out - .8f) : .36f;
            const glm::vec2 foot = at + circle(turn) * out * r;
            const int stages = k == 0 ? 9 : 4;
            const std::uint32_t span = k == 0 ? 2400u : 1500u;
            for (int j = 0; j < stages; ++j) {
                float f = (float((std::uint32_t(cloud.unit.z) + std::uint32_t(k) * 311u) % span) + cloud.place.z) / float(span) + (float(j) + .5f * c.z) / float(stages);
                f -= std::floor(f);
                const auto e = rand(dice(w, 1000u + std::uint32_t(k * 16 + j)));
                const float ball = wide * r * mix(.85f, 1.15f, e.x) * mix(1.1f, .85f, f) * ease(0, .15f, f) * (1 - ease(.88f, 1, f)) * (k == 0 ? 1 + .3f * ease(.55f, .85f, f) : 1);
                const float z = tall * high * (1 - std::pow(1 - f, 1.5f));
                puff(o, air, foot + (glm::vec2(e.y, e.z) - .5f) * .7f * wide * r, low, z, ball, std::max(fall, k == 0 ? 0 : .7f * ease(.85f, 1, f)), z < 1.6f * ball, .3f * ball);
            }
        }
    }
    [[nodiscard]] float stormRain(glm::vec2 air) const {
        float wet = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            const auto &a = cloud.storms[2 * i], &b = cloud.storms[2 * i + 1];
            if (a.z <= 0 || b.z <= 0)
                continue;
            const float d = glm::length(air - glm::vec2(a) - wind() * .35f * a.z) / a.z;
            wet = std::max(wet, b.z * ease(.2f, .4f, a.w) * (1 - ease(.85f, 1, a.w)) * ease(1, .3f, d));
        }
        return wet;
    }
    [[nodiscard]] float roll(glm::vec2 air, glm::vec2 along, float bend) const {
        const glm::vec2 p = air + glm::vec2(cloud.unit) * 24.f;
        return .5f + .5f * std::cos(6.2831853f * (glm::dot(p, {-along.y, along.x}) / 1.3f + bend));
    }
    // x: base above that of the state, y: thickness, below zero the distance to it.
    [[nodiscard]] glm::vec2 sheet(glm::vec2 air) const {
        if (cloud.sheet.x <= 0)
            return {0, -1e3f};
        const glm::vec2 bent = air + .5f * (glm::vec2(field(air, 1.2f, 60), field(air, 1.2f, 61)) - .5f);
        const float broad = field(air, 8, 67), middle = field(air, 2.4f, 65), fine = field(air, .8f, 66), size = 1.6f;
        const glm::ivec2 home(glm::floor(bent / size));
        float first = 1e3f, second = 1e3f;
        for (int k = 0; k < 9; ++k) {
            const glm::ivec2 c = home + glm::ivec2(k % 3 - 1, k / 3 - 1);
            const auto v = dice(whole(c, size), 62);
            const auto r = rand(v);
            const float turn = 6.2831853f * (float((std::uint32_t(cloud.unit.z) + (v.y >> 8u)) % 5400u) + cloud.place.z) / 5400;
            const float g = glm::length((glm::vec2(c) + .5f + (glm::vec2(r) - .5f) * .75f) * size + .2f * circle(turn) - bent);
            if (g < first)
                second = first, first = g;
            else
                second = std::min(second, g);
        }
        float lump = ease(0, .7f, second - first) * (1 - .4f * first * first);
        if (cloud.sheet.w > 0) {
            const float bend = 2.5f * broad + .7f * middle, which = ease(.35f, .65f, cloud.wind.w);
            const float waves = mix(roll(bent, {cloud.streets.x, cloud.streets.y}, bend), roll(bent, {cloud.streets.z, cloud.streets.w}, bend), which);
            lump = mix(lump, .15f + .75f * waves, cloud.sheet.w);
        }
        float level = cloud.weave.w;
        if (cloud.map.w > 0) {
            const float s = asked(air).y, most = std::clamp(s, .001f, .999f);
            const float thin = (.12f + (.115f - .035f * cloud.sheet.w) * ease(.3f, .8f, s)) / cloud.sheet.z;
            level = mix(level, .5f - .32f * std::tanh(.42f * std::log(most / (1 - most))) - .55f * ease(.97f, 1, s) + .3f * ease(.02f, 0, s) - thin * thin / 3.5f, cloud.map.w);
        }
        const float over = .42f * lump + .33f * broad + .15f * middle + .1f * fine - level;
        const float thick = over > 0 ? cloud.sheet.z * std::sqrt(share(over * 3.5f)) * mix(.5f, 1.25f, lump) : over * .8f;
        const float relief = cloud.weave.x * (field(bent, 1.2f, 68) + .5f * field(bent, .6f, 69) - .75f);
        return {relief - .2f * std::min(thick, .4f) * (1 - share(over * 3.5f)), thick};
    }
    // Thickness of the anvils, without the streaks at their edge.
    [[nodiscard]] float anvil(glm::vec2 air) const {
        float most = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            const auto &a = cloud.storms[2 * i], &b = cloud.storms[2 * i + 1];
            if (cloud.reach.w <= 0 || a.z <= 0 || a.w <= .25f || a.w >= 1)
                continue;
            const float spread = ease(.25f, .75f, a.w), r = a.z, end = b.y * mix(.15f, 1, spread);
            const glm::vec2 d = air - glm::vec2(a) - wind() * cloud.habit.w * (b.x - cloud.heaps.y);
            const float x = glm::dot(d, wind()), y = glm::dot(d, {-cloud.wind.y, cloud.wind.x}), wide = mix(.8f, 1.5f, spread) * r + .32f * std::max(0.f, x);
            const float s = std::min((end - x) * .7f, std::min(x + mix(1, 1.9f, spread) * r, (wide - std::abs(y)) * .95f));
            if (s <= 0)
                continue;
            const float deep = 1.9f * std::exp(-std::pow(std::max(0.f, glm::length(d) - .5f * r) / (1.1f * r), 1.5f)) + .25f + .55f * (1 - share(x / std::max(1.f, end)));
            most = std::max(most, deep * ease(0, .6f * r + .08f * std::max(0.f, x), s) * (1 - ease(.85f, 1, a.w)));
        }
        return most;
    }
    // `air` is the place in the air frame. The billows that shaders add move the surface by up to 150 m more.
    [[nodiscard]] SkyCloudsHere at(glm::vec2 air) const {
        Column o;
        if (cloud.heaps.x > 0 || cloud.map.w > 0)
            for (int level = 3; level >= 0; --level) {
                const glm::ivec2 home(glm::floor(air / cloudCells[std::size_t(level)]));
                for (int k = 0; k < 25; ++k)
                    heap(o, air, level, home + glm::ivec2(k % 5 - 2, k / 5 - 2));
            }
        for (int i = 0; i < 4; ++i)
            storm(o, air, i);
        if (const float shift = stormFloor(air); shift != 0 && o.solid > 0) { // Under a storm the base is not flat.
            const bool flat = o.base < cloud.heaps.y + .05f;
            o.base = flat ? cloud.heaps.y + shift : std::max(o.base, cloud.heaps.y + shift);
            if (o.top <= o.base)
                o = {};
        }
        glm::vec2 clear{0};
        const auto s = sheet(air);
        if (s.y > 0) {
            const float low = cloud.sheet.y + s.x;
            clear = {o.top, low};
            o.base = std::min(o.base, low), o.top = std::max(o.top, low + s.y), o.solid = std::max(o.solid, share(s.y / .26f));
        }
        if (const float ice = anvil(air); ice > .05f) {
            if (cloud.reach.w - ice - o.top > clear.y - clear.x)
                clear = {o.top, cloud.reach.w - ice};
            o.base = std::min(o.base, cloud.reach.w - ice), o.top = std::max(o.top, cloud.reach.w);
            o.solid = std::max(o.solid, share(ice / .9f));
        }
        SkyCloudsHere here;
        if (o.solid > 0)
            here = {o.solid, o.base * 1000, o.top * 1000, 0};
        if (clear.x > 0 && clear.y > clear.x)
            here.clearFrom = clear.x * 1000, here.clearTo = clear.y * 1000;
        if (cloud.rain.x > 0 && s.y > 0)
            here.rain = cloud.rain.x * ease(.45f, .8f, s.y / cloud.sheet.z);
        here.rain = std::max(here.rain, stormRain(air));
        return here;
    }
};
} // namespace detail

// Answers for many places under one sky. Make it once a frame: that takes some hundredths of a millisecond, and each
// question a few thousandths. A place counts from the origin of the scene, in metres.
class SkyCloudField {
    detail::CloudReader reader_;
    glm::dvec2 near_{0};
    OpenSky sky_;
    const SkyCoverMap* map_ = nullptr;

public:
    // `around` is where the questions will be, for example the player. The map, if any, must outlive the field.
    explicit SkyCloudField(const OpenSky& sky, glm::dvec2 around = {}, const SkyCoverMap* map = nullptr) : near_(around), sky_(sky), map_(map) {
        validateOpenSky(sky);
        if (map && map->width > 0 && (map->across == 0 || map->down == 0 || map->cover.size() < std::size_t(map->across) * map->down))
            throw std::invalid_argument("SkyCoverMap::cover must hold across times down values");
        reader_ = {detail::cloudState(sky, around, map), map};
    }
    [[nodiscard]] SkyCloudsHere at(double x, double z) const {
        const glm::dvec2 place(x, z);
        if (glm::length(place - near_) < 1e5)
            return reader_.at(glm::vec2(place / 1000. + glm::dvec2(reader_.cloud.place)));
        const detail::CloudReader there{detail::cloudState(sky_, place, map_), map_}; // Far away the numbers start anew.
        return there.at(glm::vec2(place / 1000. + glm::dvec2(there.cloud.place)));
    }
};
} // namespace engine::render
