// SPDX-License-Identifier: MIT
#pragma once
// What stands in Toy Town: its measures, its houses and its people. All of it is made from numbers here, so there is no
// file to load but the font.
#include <raysynapse/materials/sky.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace town {
using glm::vec2, glm::vec3, glm::vec4, glm::mat4;
namespace render = raysynapse::render;

// Deterministic pseudo-random numbers on every platform.
struct Chance {
    std::uint32_t state;
    float operator()() {
        state ^= state << 13, state ^= state >> 17, state ^= state << 5;
        return float(state >> 8) / 16777216.f;
    }
    float between(float low, float high) { return low + (high - low) * (*this)(); }
};

// ---- Measures, in metres ----
constexpr float half = 24, bank = 3;                         // Half a side of the town and half the width of the river.
constexpr vec3 bridgeAt{-7, 0, 0}, bridgeSize{3.4f, .16f, 7.2f}; // It turns up around its far end.
constexpr float bridgeRise = .45f;                           // In the middle.
constexpr float stonesAt = 8, hops = 4;                      // Three stones, so four hops.
constexpr vec3 raftSize{3.2f, .2f, 2.6f};
constexpr float raftAt = 16, raftEnd = 1.65f;                // How far its middle is from the middle of the river at a bank.
constexpr float raftSpeed = 1.1f, raftStays = 2.5f;          // Metres in a second, and seconds.
constexpr int raftHolds = 7;                                 // People.
constexpr vec3 fountain{-7, 0, -12};
constexpr vec3 terraceLow{8, 0, -21}, terraceHigh{21, 1.6f, -11};
constexpr float rise = .2f, tread = .36f;
constexpr vec2 ledge{9.2f, 12.6f};                           // From x to x there is no rail on the south side of the terrace, and people jump down.
constexpr vec3 gardenLow{12, 0, 7}, gardenHigh{21, 1.1f, 20}, gateAt{12, 0, 13.5f}; // The wall, with a gate and a gap at the back.
constexpr float gateWide = 2;
struct Lawn {
    vec2 low, high; // x and z.
};
constexpr std::array lawns{Lawn{{-3, 5}, {9.5f, 17}}, Lawn{{12.5f, 7.5f}, {20.5f, 19.5f}}, Lawn{{-14, 6}, {-10.2f, 15}}};

enum class Look { stone, slab, grass, wood, plank, white, cream, sky, rose, mint, tile, slate, moss, leaf, dark, glass, water, gold, skin, red, blue, yellow, green, violet, orange, count };
struct House {
    vec3 at;
    float turn;  // Quarter turns: 0 has its door on the side of +z.
    vec3 size;   // Of its walls.
    Look walls, roof;
    [[nodiscard]] mat4 place() const { return glm::rotate(glm::translate(mat4(1), at), turn * glm::half_pi<float>(), vec3(0, 1, 0)); }
    [[nodiscard]] vec3 step() const { return vec3(place() * vec4(0, 0, size.z / 2 + 1.1f, 1)); } // In front of the door.
};
constexpr std::array houses{
    House{{-18.5f, 0, -8.5f}, 1, {5, 3.2f, 5}, Look::cream, Look::tile},   House{{-18.5f, 0, -16.5f}, 1, {6, 4.6f, 5}, Look::sky, Look::slate},
    House{{-11.5f, 0, -20}, 0, {5, 3.6f, 4.6f}, Look::rose, Look::slate},   House{{-4, 0, -20}, 0, {6, 3, 4.6f}, Look::white, Look::tile},
    House{{2.2f, 0, -9}, 3, {5.4f, 4.2f, 4.4f}, Look::mint, Look::tile},    House{{-19, 0, 8}, 1, {5, 3, 5}, Look::white, Look::moss},
    House{{-19, 0, 16.5f}, 1, {6, 4.4f, 5}, Look::rose, Look::tile},        House{{-10.5f, 0, 20.4f}, 2, {5, 3.2f, 4.2f}, Look::sky, Look::tile},
    House{{-2.5f, 0, 20.6f}, 2, {6, 4, 4}, Look::cream, Look::slate}};
constexpr std::array stalls{vec3(10.6f, 1.6f, -18.6f), vec3(14.4f, 1.6f, -18.6f), vec3(18.2f, 1.6f, -18.6f)};
constexpr std::array benches{vec3(-1, 0, 8), vec3(3.4f, 0, 14.6f), vec3(16.5f, 0, 17.8f)};
constexpr std::array trees{vec3(1.5f, 0, 6.8f), vec3(7.6f, 0, 8), vec3(5.4f, 0, 11.2f), vec3(.2f, 0, 12.6f), vec3(8.2f, 0, 15.4f), vec3(-12.2f, 0, 8), vec3(-12, 0, 13.4f), vec3(18.6f, 0, 9.6f), vec3(14.4f, 0, 16.4f),
                           vec3(-22, 0, -22), vec3(4.6f, 0, -21.6f), vec3(6.2f, 0, -20), vec3(-22.4f, 0, 21.6f), vec3(10.2f, 0, 20.6f), vec3(3.8f, 0, 21.4f)};
constexpr std::array lamps{vec3(-10.2f, 0, -8), vec3(-3.8f, 0, -15.6f), vec3(-9.8f, 0, 4.6f), vec3(-4.2f, 0, 4.6f), vec3(8.6f, 1.6f, -11.6f), vec3(10.8f, 0, 11.4f)};

// ---- Geometry ----
// A box with round edges, as wooden bricks have.
inline render::Geometry rounded(vec3 size, float r) {
    render::Geometry g;
    const vec3 h = size / 2.f;
    r = std::min(r, .49f * std::min({size.x, size.y, size.z}));
    const auto cuts = [&](float e) { return std::array{-e, -e + r * .35f, -e + r, e - r, e - r * .35f, e}; };
    for (int a = 0; a < 3; ++a)
        for (const float side : {1.f, -1.f}) {
            const int u = (a + 1) % 3, v = (a + 2) % 3;
            const auto first = std::uint32_t(g.vertices.size());
            for (const float y : cuts(h[v]))
                for (const float x : cuts(h[u])) {
                    vec3 p, along(0);
                    p[a] = side * h[a], p[u] = x, p[v] = y, along[u] = 1;
                    const vec3 inner = glm::clamp(p, -(h - r), h - r), n = glm::normalize(p - inner);
                    g.vertices.push_back({inner + n * r, n, vec2(x, y), vec4(glm::normalize(along - n * n[u]), -1), vec4(1)});
                }
            for (std::uint32_t j = 0; j < 5; ++j)
                for (std::uint32_t i = 0; i < 5; ++i) {
                    const auto p = first + j * 6 + i, q = p + 6;
                    if (side > 0)
                        g.indices.insert(g.indices.end(), {p, p + 1, q + 1, p, q + 1, q});
                    else
                        g.indices.insert(g.indices.end(), {p, q + 1, p + 1, p, q, q + 1});
                }
        }
    return g;
}
// A roof with two sides, `size.y` high, on top of y = 0. Its ridge runs along x.
inline render::Geometry gable(vec3 size) {
    render::Geometry g;
    const vec3 h = size / 2.f;
    const auto face = [&](std::initializer_list<vec3> corners) {
        const auto* p = corners.begin();
        const vec3 along = glm::normalize(p[1] - p[0]), n = glm::normalize(glm::cross(along, p[2] - p[0]));
        const auto first = std::uint32_t(g.vertices.size());
        for (const auto& c : corners)
            g.vertices.push_back({c, n, vec2(glm::dot(c, along), c.y), vec4(along, 1), vec4(1)});
        for (std::uint32_t i = 2; i < corners.size(); ++i)
            g.indices.insert(g.indices.end(), {first, first + i - 1, first + i});
    };
    const vec3 a(-h.x, 0, h.z), b(h.x, 0, h.z), c(h.x, 0, -h.z), d(-h.x, 0, -h.z), left(-h.x, size.y, 0), right(h.x, size.y, 0);
    face({a, b, right, left}), face({c, d, left, right}), face({b, c, right}), face({d, a, left}), face({d, c, b, a});
    return g;
}
// A clear morning for a toy: bright all around, warmer near the sun.
inline raysynapse::materials::Panorama morning(vec3 sun) {
    raysynapse::materials::Panorama p{.width = 256, .height = 128, .pixels = {}};
    for (unsigned y = 0; y < p.height; ++y)
        for (unsigned x = 0; x < p.width; ++x) {
            const float around = (float(x) + .5f) / float(p.width) * glm::two_pi<float>() - glm::pi<float>(), down = (float(y) + .5f) / float(p.height) * glm::pi<float>();
            const vec3 way(std::sin(down) * std::cos(around), std::cos(down), std::sin(down) * std::sin(around)); // The middle is +x. See docs/sky.md.
            const float near = std::max(glm::dot(way, sun), 0.f);
            const vec3 sky = glm::mix(vec3(.93f, .89f, .82f), vec3(.30f, .52f, .80f), std::pow(std::max(way.y, 0.f), .55f)) + vec3(1, .8f, .5f) * (.35f * std::pow(near, 24.f) + .12f * std::pow(near, 4.f));
            p.pixels.push_back(glm::mix(sky, vec3(.66f, .60f, .52f), glm::smoothstep(0.f, .05f, -way.y)));
        }
    return p;
}

// ---- Models ----
class Kit {
    render::MeshBuilder b;
    std::array<std::optional<render::MeshBuilder::MaterialId>, std::size_t(Look::count)> made;

    static render::Material paint(Look look) {
        const auto of = [](const char* name, vec3 base, float roughness = .5f, float metallic = 0) {
            render::Material m;
            m.name = name, m.base = vec4(base, 1), m.roughness = roughness, m.metallic = metallic;
            return m;
        };
        switch (look) {
        case Look::stone: return of("Paving", {.62f, .55f, .45f}, .8f);
        case Look::slab: return of("Darker paving", {.55f, .48f, .39f}, .8f);
        case Look::grass: return of("Lawn", {.25f, .42f, .13f}, .9f);
        case Look::wood: return of("Wood", {.62f, .40f, .20f}, .6f);
        case Look::plank: return of("Darker wood", {.38f, .21f, .10f}, .6f);
        case Look::white: return of("White paint", {.84f, .81f, .74f});
        case Look::cream: return of("Cream paint", {.86f, .68f, .38f});
        case Look::sky: return of("Light blue paint", {.33f, .56f, .68f});
        case Look::rose: return of("Rose paint", {.80f, .42f, .36f});
        case Look::mint: return of("Mint paint", {.42f, .66f, .52f});
        case Look::tile: return of("Red roof", {.62f, .13f, .07f});
        case Look::slate: return of("Blue roof", {.10f, .17f, .30f});
        case Look::moss: return of("Green roof", {.13f, .30f, .16f});
        case Look::leaf: return of("Leaves", {.10f, .29f, .12f}, .7f);
        case Look::dark: return of("Iron", {.05f, .055f, .065f}, .45f);
        case Look::glass: return of("Window", {.06f, .10f, .15f}, .12f);
        case Look::gold: return of("Brass", {.90f, .62f, .22f}, .3f, 1);
        case Look::skin: return of("Beech", {.80f, .56f, .36f}, .45f);
        case Look::red: return of("Red", {.72f, .07f, .05f}, .35f);
        case Look::blue: return of("Blue", {.06f, .20f, .60f}, .35f);
        case Look::yellow: return of("Yellow", {.90f, .58f, .05f}, .35f);
        case Look::green: return of("Green", {.07f, .38f, .17f}, .35f);
        case Look::violet: return of("Violet", {.34f, .13f, .46f}, .35f);
        case Look::orange: return of("Orange", {.88f, .29f, .04f}, .35f);
        default: break;
        }
        auto water = of("Water", {.03f, .22f, .30f}, .08f);
        water.base.a = .82f, water.blend = true;
        return water;
    }

  public:
    Kit& add(render::Geometry shape, Look look, const mat4& at = mat4(1)) {
        auto& id = made[std::size_t(look)];
        if (!id)
            id = b.material(paint(look));
        (void)b.mesh(std::move(shape), *id, at);
        return *this;
    }
    Kit& put(vec3 low, vec3 high, Look look, float edge = .04f, const mat4& at = mat4(1)) { return add(rounded(high - low, edge), look, glm::translate(at, (low + high) / 2.f)); }
    Kit& round(vec3 foot, float bottom, float top, float height, Look look, const mat4& at = mat4(1)) { return add(render::cylinder(top, bottom, height, 28), look, glm::translate(at, foot + vec3(0, height / 2, 0))); }
    render::Scene finish() { return b.finish(); }
};

// Where people can walk.
inline render::Scene ground() {
    Kit kit;
    for (int x = -int(half); x < int(half); x += 2) // Bricks of two metres, on both sides of the river.
        for (int z = int(bank); z < int(half); z += 3)
            for (const float side : {1.f, -1.f}) {
                const float a = side * float(z), b = side * float(std::min(z + 3, int(half)));
                kit.put({x, -1.6f, std::min(a, b)}, {x + 2, 0, std::max(a, b)}, ((x / 2 + z / 3) & 1) ? Look::stone : Look::slab, .03f);
            }
    for (const auto& l : lawns)
        kit.put({l.low.x, -.1f, l.low.y}, {l.high.x, .05f, l.high.y}, Look::grass, .04f);
    kit.put(terraceLow, terraceHigh, Look::wood, .05f);
    for (int i = 0; i < 7; ++i) // Stairs from the west.
        kit.put({terraceLow.x - tread * float(7 - i), 0, -17.5f}, {terraceLow.x - tread * float(6 - i), rise * float(i + 1), -13.5f}, i % 2 ? Look::wood : Look::plank, .025f);
    const float run = 6, angle = std::atan2(terraceHigh.y, run); // A ramp from the south.
    kit.add(rounded({3.2f, .2f, std::hypot(run, terraceHigh.y)}, .04f), Look::plank,
            glm::rotate(glm::translate(mat4(1), vec3(17, terraceHigh.y / 2, terraceHigh.z + run / 2) - vec3(0, std::cos(angle), std::sin(angle)) * .1f), angle, vec3(1, 0, 0)));
    return kit.finish();
}
// Obstacles without walkable surfaces.
inline render::Scene things() {
    Kit kit;
    kit.put({-half, -1.7f, -bank}, {half, -1.4f, bank}, Look::slate);
    for (const float side : {-1.f, 1.f}) // The posts and the rope of the raft.
        kit.round({raftAt + raftSize.x / 2 + .35f, 0, side * (bank + .3f)}, .09f, .07f, 1.05f, Look::plank);
    kit.add(render::cylinder(.025f, .025f, 2 * bank + .6f, 10), Look::cream, glm::rotate(glm::translate(mat4(1), vec3(raftAt + raftSize.x / 2 + .35f, .92f, 0)), glm::half_pi<float>(), vec3(1, 0, 0)));
    for (const float z : {-1.5f, 0.f, 1.5f})
        kit.round({stonesAt, -1.4f, z}, .62f, .5f, 1.4f, Look::stone);
    for (const auto& h : houses) {
        const auto at = h.place();
        const vec3 e = h.size / 2.f;
        kit.put({-e.x, 0, -e.z}, {e.x, h.size.y, e.z}, h.walls, .06f, at);
        const float high = h.size.z * .42f;
        kit.add(gable({h.size.x + .7f, high, h.size.z + .8f}), h.roof, glm::translate(at, {0, h.size.y - .02f, 0}));
        kit.put({e.x * .4f, h.size.y + .4f, -.8f}, {e.x * .4f + .6f, h.size.y + high + .4f, -.2f}, Look::plank, .03f, at);
        kit.put({-.55f, 0, e.z - .02f}, {.55f, 2, e.z + .08f}, Look::plank, .03f, at);
        kit.add(render::sphere(.06f, 12, 8), Look::gold, glm::translate(at, {.38f, 1, e.z + .11f}));
        for (const float x : {-1.f, 1.f})
            for (float y = 1.5f; y < h.size.y - .5f; y += 1.6f) {
                kit.put({x * e.x * .62f - .5f, y - .5f, e.z - .02f}, {x * e.x * .62f + .5f, y + .5f, e.z + .05f}, Look::white, .02f, at);
                kit.put({x * e.x * .62f - .4f, y - .4f, e.z}, {x * e.x * .62f + .4f, y + .4f, e.z + .07f}, Look::glass, .01f, at);
            }
    }
    kit.round(fountain, 2, 2, .5f, Look::white).round(fountain, 1.75f, 1.75f, .52f, Look::slate).round(fountain, .28f, .2f, 1.5f, Look::white);
    kit.round(fountain + vec3(0, 1.4f, 0), .3f, .9f, .22f, Look::white).add(render::sphere(.22f), Look::gold, glm::translate(mat4(1), fountain + vec3(0, 1.8f, 0)));
    for (std::size_t i = 0; i < trees.size(); ++i) {
        const auto t = trees[i];
        const float s = .85f + .1f * float(i * 7 % 5);
        kit.round(t, .2f * s, .16f * s, 1 * s, Look::plank);
        if (i % 3) {
            for (int k = 0; k < 3; ++k)
                kit.round(t + vec3(0, (.8f + .85f * float(k)) * s, 0), (1.15f - .27f * float(k)) * s, .06f, 1.35f * s, Look::leaf);
        } else
            kit.add(render::sphere(1.15f * s, 24, 14), Look::leaf, glm::translate(mat4(1), t + vec3(0, 1.9f * s, 0)));
    }
    for (std::size_t i = 0; i < stalls.size(); ++i) {
        const auto s = stalls[i];
        const auto cloth = std::array{Look::red, Look::blue, Look::yellow}[i];
        kit.put(s + vec3(-1.2f, 0, -.5f), s + vec3(1.2f, .95f, .5f), Look::plank);
        for (const float x : {-1.15f, 1.15f})
            for (const float z : {-.5f, .5f})
                kit.round(s + vec3(x, 0, z), .05f, .05f, 2.2f, Look::wood);
        for (int k = 0; k < 6; ++k)
            kit.add(rounded({.46f, .06f, 1.6f}, .02f), k % 2 ? Look::white : cloth, glm::rotate(glm::translate(mat4(1), s + vec3(-1.15f + .46f * float(k), 2.3f, .1f)), .22f, vec3(1, 0, 0)));
        for (int k = 0; k < 5; ++k)
            kit.add(render::sphere(.15f, 16, 10), std::array{Look::orange, Look::green, Look::red}[std::size_t(k + int(i)) % 3], glm::translate(mat4(1), s + vec3(-.8f + .4f * float(k), 1.09f, .1f)));
    }
    for (const auto& s : benches) {
        kit.put(s + vec3(-.9f, .38f, -.22f), s + vec3(.9f, .46f, .22f), Look::wood, .02f);
        for (const float x : {-.7f, .7f})
            kit.put(s + vec3(x - .06f, 0, -.2f), s + vec3(x + .06f, .4f, .2f), Look::dark, .01f);
    }
    for (const auto& l : lamps) {
        kit.round(l, .07f, .05f, 2.6f, Look::dark).add(render::sphere(.2f, 20, 12), Look::cream, glm::translate(mat4(1), l + vec3(0, 2.7f, 0)));
    }
    // The wall of the garden, and a low one around the town with two gaps for the river.
    const auto wall = [&](vec2 a, vec2 b, float high, Look look) { kit.put({std::min(a.x, b.x) - .15f, 0, std::min(a.y, b.y) - .15f}, {std::max(a.x, b.x) + .15f, high, std::max(a.y, b.y) + .15f}, look); };
    const vec3 l = gardenLow, h = gardenHigh;
    wall({l.x, l.z}, {h.x, l.z}, h.y, Look::white), wall({l.x, h.z}, {h.x, h.z}, h.y, Look::white);
    wall({l.x, l.z}, {l.x, gateAt.z - gateWide / 2 - .15f}, h.y, Look::white), wall({l.x, gateAt.z + gateWide / 2 + .15f}, {l.x, h.z}, h.y, Look::white);
    wall({h.x, l.z}, {h.x, 15.5f}, h.y, Look::white), wall({h.x, 17.5f}, {h.x, h.z}, h.y, Look::white);
    for (const float s : {-1.f, 1.f}) {
        wall({-half, s * (half - .15f)}, {half, s * (half - .15f)}, .7f, Look::plank);
        wall({s * (half - .15f), bank + .15f}, {s * (half - .15f), half}, .7f, Look::plank), wall({s * (half - .15f), -half}, {s * (half - .15f), -bank - .15f}, .7f, Look::plank);
    }
    // Rails along the two open sides of the terrace, with a gap where people jump down.
    const float t = terraceHigh.y;
    const auto rail = [&](vec2 a, vec2 b) { kit.put({std::min(a.x, b.x) - .05f, t, std::min(a.y, b.y) - .05f}, {std::max(a.x, b.x) + .05f, t + .7f, std::max(a.y, b.y) + .05f}, Look::white, .03f); };
    rail({8.1f, -20.9f}, {8.1f, -17.6f}), rail({8.1f, -13.4f}, {8.1f, -11.1f}), rail({8.1f, -11.1f}, {ledge.x, -11.1f}), rail({ledge.y, -11.1f}, {15.3f, -11.1f}), rail({18.7f, -11.1f}, {20.9f, -11.1f});
    return kit.finish();
}
inline render::Scene water() {
    Kit kit;
    return kit.add(render::plane(2 * half, 2 * bank), Look::water, glm::rotate(glm::translate(mat4(1), vec3(0, -.42f, 0)), -glm::half_pi<float>(), vec3(1, 0, 0))).finish();
}
// Its origin is the end that it turns around.
inline render::Scene bridge() {
    Kit kit;
    constexpr int planks = 12;
    const float deep = bridgeSize.z / planks;
    const auto top = [](float part) { return bridgeRise * std::sin(part * glm::pi<float>()); };
    for (int i = 0; i < planks; ++i) {
        const float part = (float(i) + .5f) / planks, y = top(part), lean = std::atan2(top(float(i + 1) / planks) - top(float(i) / planks), deep);
        kit.add(rounded({bridgeSize.x, bridgeSize.y, deep * 1.04f}, .03f), i % 2 ? Look::wood : Look::plank, glm::rotate(glm::translate(mat4(1), vec3(0, y - bridgeSize.y / 2 + .03f, bridgeSize.z * part)), -lean, vec3(1, 0, 0)));
        for (const float x : {-1.f, 1.f})
            if (i % 2)
                kit.round({x * (bridgeSize.x / 2 - .08f), y, bridgeSize.z * part}, .06f, .06f, .8f, Look::red);
    }
    return kit.finish();
}
inline render::Scene raft() { // People stand on y = 0.
    Kit kit;
    const vec3 e = raftSize / 2.f;
    for (int i = 0; i < 8; ++i)
        kit.put({-e.x + .4f * float(i) + .01f, -raftSize.y, -e.z}, {-e.x + .4f * float(i + 1) - .01f, 0, e.z}, i % 2 ? Look::wood : Look::plank, .03f);
    for (const float z : {-.7f, .7f}) // Two barrels keep it up.
        kit.add(render::cylinder(.24f, .24f, raftSize.x - .3f, 24), Look::red, glm::rotate(glm::translate(mat4(1), vec3(0, -raftSize.y - .2f, z * e.z)), glm::half_pi<float>(), vec3(0, 0, 1)));
    return kit.finish();
}
inline render::Scene raftHand() { // It holds the rope.
    Kit kit;
    return kit.round({}, .04f, .04f, .95f, Look::dark).put({-.05f, .88f, -.12f}, {.4f, .96f, .12f}, Look::dark, .03f).finish();
}
inline render::Scene gate() { // Its origin is the hinge.
    Kit kit;
    for (int i = 0; i < 7; ++i)
        kit.put({-.04f, .12f, .03f + .28f * float(i)}, {.04f, 1.15f, .27f + .28f * float(i)}, Look::red, .02f);
    return kit.put({.03f, .3f, 0}, {.09f, .42f, gateWide - .02f}, Look::plank, .02f).put({.03f, .8f, 0}, {.09f, .92f, gateWide - .02f}, Look::plank, .02f).finish();
}
constexpr float crateSize = 1.3f;
inline render::Scene crate() { // Stands on y = 0.
    Kit kit;
    const float e = crateSize / 2;
    kit.put({-e + .03f, .03f, -e + .03f}, {e - .03f, crateSize - .03f, e - .03f}, Look::yellow);
    for (int a = 0; a < 3; ++a)
        for (const float x : {-1.f, 1.f})
            for (const float y : {-1.f, 1.f}) {
                vec3 at, size(.16f);
                at[a] = 0, at[(a + 1) % 3] = x * (e - .08f), at[(a + 2) % 3] = y * (e - .08f), size[a] = crateSize;
                kit.add(rounded(size, .03f), Look::orange, glm::translate(mat4(1), at + vec3(0, e, 0)));
            }
    return kit.finish();
}
// A person, 1.65 metres high, facing +z.
inline render::Scene person(Look coat, bool hat = false) {
    Kit kit;
    kit.round({}, .27f, .25f, .1f, coat).round({0, .1f, 0}, .25f, .13f, 1.05f, coat);
    kit.add(render::sphere(.13f, 20, 10), coat, glm::scale(glm::translate(mat4(1), vec3(0, 1.15f, 0)), vec3(1, .5f, 1)));
    kit.add(render::sphere(.23f, 24, 16), Look::skin, glm::translate(mat4(1), vec3(0, 1.4f, 0)));
    for (const float x : {-1.f, 1.f})
        kit.add(render::sphere(.03f, 10, 8), Look::dark, glm::translate(mat4(1), vec3(x * .08f, 1.43f, .212f)));
    if (hat)
        kit.round({0, 1.54f, 0}, .27f, .27f, .04f, Look::dark).round({0, 1.56f, 0}, .17f, .15f, .3f, Look::dark).round({0, 1.58f, 0}, .175f, .172f, .06f, Look::gold);
    return kit.finish();
}
// A bird, 30 centimetres long before the game makes it larger, that stands on y = 0 and looks along +z. Its wings are models of their own, and turn around z.
inline render::Scene bird(Look feathers) {
    Kit kit;
    kit.add(render::sphere(.1f, 20, 14), feathers, glm::scale(glm::translate(mat4(1), vec3(0, .13f, 0)), vec3(.9f, .85f, 1.4f)));
    kit.add(render::sphere(.07f, 18, 12), feathers, glm::translate(mat4(1), vec3(0, .23f, .1f)));
    kit.add(render::cylinder(0, .022f, .07f, 10), Look::orange, glm::rotate(glm::translate(mat4(1), vec3(0, .225f, .195f)), glm::half_pi<float>(), vec3(1, 0, 0)));
    kit.add(rounded({.09f, .02f, .16f}, .009f), feathers, glm::rotate(glm::translate(mat4(1), vec3(0, .16f, -.18f)), .35f, vec3(1, 0, 0)));
    for (const float x : {-1.f, 1.f}) {
        kit.add(render::sphere(.013f, 8, 6), Look::dark, glm::translate(mat4(1), vec3(x * .045f, .25f, .148f)));
        kit.round({x * .035f, 0, 0}, .008f, .008f, .06f, Look::orange);
    }
    return kit.finish();
}
inline render::Scene wing(Look feathers) { // To the right, from its joint.
    Kit kit;
    return kit.add(rounded({.17f, .02f, .15f}, .009f), feathers, glm::translate(mat4(1), vec3(.085f, 0, 0))).add(rounded({.12f, .018f, .1f}, .008f), Look::white, glm::translate(mat4(1), vec3(.22f, 0, -.015f))).finish();
}
// Perches for birds: ridges, treetops, lamps, posts, rails and walls.
inline std::vector<vec3> perches() {
    std::vector<vec3> all{fountain + vec3(0, 2.02f, 0), {14, 2.3f, -11.1f}, {19.8f, 2.3f, -11.1f}, {16, 1.1f, 7}, {12, 1.1f, 18.4f}, {21, 1.1f, 11}};
    for (const auto& h : houses)
        for (const float x : {-.32f, .1f})
            all.emplace_back(h.place() * vec4(h.size.x * x, h.size.y - .02f + h.size.z * .42f, 0, 1));
    for (const auto& l : lamps)
        all.push_back(l + vec3(0, 2.9f, 0));
    for (const float side : {-1.f, 1.f})
        all.emplace_back(raftAt + raftSize.x / 2 + .35f, 1.05f, side * (bank + .3f));
    for (std::size_t i = 0; i < trees.size(); ++i)
        all.push_back(trees[i] + vec3(0, (i % 3 ? 3.82f : 3.05f) * (.85f + .1f * float(i * 7 % 5)), 0));
    return all;
}
constexpr std::array coats{Look::red, Look::blue, Look::yellow, Look::green, Look::violet, Look::orange, Look::white};
} // namespace town
