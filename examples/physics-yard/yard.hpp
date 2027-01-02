// SPDX-License-Identifier: MIT
#pragma once
// What stands in the Physics Yard: its measures, its models and how things are cut into pieces. All of it is made from
// numbers here, so there is no file to load but the dummy.
#include <raysynapse/materials/sky.hpp>
#include <raysynapse/physics/physics.hpp>
#include <raysynapse/physics/vehicle.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace yard {
using glm::vec2, glm::vec3, glm::vec4, glm::mat4, glm::quat;
namespace render = raysynapse::render;
namespace physics = raysynapse::physics;

// ---- What touches what ----
enum class On { ground, house, hero, driver, dummy, thing, car, rubble, nobody };
enum class Of { concrete, wood, iron, glass, rubber };
inline physics::Settings rules() {
    return {.materials = {{.id = Of::concrete, .name = "concrete", .friction = .7f, .density = 2300},
                          {.id = Of::wood, .name = "wood", .friction = .5f, .density = 420},
                          {.id = Of::iron, .name = "iron", .friction = .35f, .bounce = .1f, .density = 7800},
                          {.id = Of::glass, .name = "glass", .friction = .3f, .density = 2500},
                          {.id = Of::rubber, .name = "rubber", .friction = .8f, .bounce = .35f, .density = 400}},
            .layers = {{.id = On::ground, .name = "ground"},
                       {.id = On::house, .name = "house"},                             // Static until it breaks.
                       {.id = On::hero, .name = "hero", .ignores = {On::rubble}},      // Walks over small pieces.
                       {.id = On::driver, .name = "driver", .ignores = {On::car}},     // Sits in it.
                       {.id = On::dummy, .name = "dummy"},
                       {.id = On::thing, .name = "thing"},
                       {.id = On::car, .name = "car"},
                       {.id = On::rubble, .name = "rubble"},
                       {.id = On::nobody, .name = "nobody", .ignores = {On::ground, On::house, On::hero, On::driver, On::dummy, On::thing, On::car, On::rubble, On::nobody}}}};
}

// ---- Measures ----
constexpr float half = 45;                                                  // Half a side of the yard.
constexpr vec3 pondLow{9, -2.8f, -12}, pondHigh{23, -.25f, 2};              // The water ends a little below the edge.
constexpr float stairs = -12.5f, stairsFrom = -4, rise = .18f, tread = .3f; // Eleven steps towards -z.
constexpr int steps = 11;
constexpr float top = rise * steps, landing = stairsFrom - tread * steps;   // The platform.
constexpr vec3 liftAt{-9.4f, 0, landing - 2}, wallAt{0, 0, -14}, paneAt{4.6f, 0, -14}, roofAt{-1, 0, -27}, sweepAt{-7, .95f, 1};
constexpr vec2 wallSize{6, 2.8f}, paneSize{2.6f, 2.2f}, roofSize{7, 5};
constexpr float pillar = 3, ball = .16f; // Metres.
constexpr vec3 pileAt{-2.6f, 0, 5.2f}; // The iron balls, in a frame that keeps them together.

enum class Look { asphalt, concrete, inside, paint, steel, dark, wood, plank, orange, black, tyre, glass, lamp, tail, water, count };
struct Slab { // Something solid that never moves, and its picture.
    vec3 at, size;
    float slope = 0; // Radians around x or, with `sideways`, around z.
    bool sideways = false;
    Look look = Look::concrete;
};
inline std::vector<Slab> slabs() {
    constexpr float deep = 3.6f;
    std::vector<Slab> all;
    const auto put = [&](vec3 low, vec3 high, Look look) { all.push_back({(low + high) / 2.f, high - low, 0, false, look}); };
    // The ground leaves a hole for the pond.
    put({-half, -deep, -half}, {pondLow.x, 0, half}, Look::asphalt), put({pondHigh.x, -deep, -half}, {half, 0, half}, Look::asphalt);
    put({pondLow.x, -deep, -half}, {pondHigh.x, 0, pondLow.z}, Look::asphalt), put({pondLow.x, -deep, pondHigh.z}, {pondHigh.x, 0, half}, Look::asphalt);
    put({pondLow.x, -deep, pondLow.z}, {pondHigh.x, pondLow.y, pondHigh.z}, Look::concrete);
    // A slope into the water.
    const float run = 8, angle = std::atan2(-pondLow.y, run), length = std::hypot(run, pondLow.y);
    all.push_back({vec3(pondLow.x + run / 2, pondLow.y / 2, (pondLow.z + pondHigh.z) / 2) - vec3(std::sin(angle), std::cos(angle), 0) * .2f, {length + .3f, .4f, pondHigh.z - pondLow.z}, -angle, true, Look::concrete});
    for (const float s : {-1.f, 1.f}) // A low wall all around.
        put({s * half - .25f, 0, -half}, {s * half + .25f, 1.1f, half}, Look::concrete), put({-half, 0, s * half - .25f}, {half, 1.1f, s * half + .25f}, Look::concrete);
    for (const float s : {-1.f, 1.f}) {
        const float in = 3 * ball, wide = in + .06f;
        put(pileAt + vec3(s > 0 ? in : -wide, 0, -wide), pileAt + vec3(s > 0 ? wide : -in, .12f, wide), Look::steel);
        put(pileAt + vec3(-in, 0, s > 0 ? in : -wide), pileAt + vec3(in, .12f, s > 0 ? wide : -in), Look::steel);
    }
    for (int i = 0; i < steps; ++i)
        put({stairs - 1.5f, 0, stairsFrom - tread * float(i + 1)}, {stairs + 1.5f, rise * float(i + 1), stairsFrom - tread * float(i)}, Look::concrete);
    put({stairs - 2, 0, landing - 4}, {stairs + 2, top, landing}, Look::concrete);
    const float down = .44f, way = top / std::sin(down); // The ramp behind it, 25 degrees.
    all.push_back({vec3(stairs, top / 2, landing - 4 - top / std::tan(down) / 2) - vec3(0, std::cos(down), std::sin(down)) * .15f, {3, .3f, way}, -down, false, Look::concrete});
    put({paneAt.x - paneSize.x / 2 - .16f, 0, paneAt.z - .1f}, {paneAt.x - paneSize.x / 2 - .01f, paneSize.y + .12f, paneAt.z + .1f}, Look::steel);
    put({paneAt.x + paneSize.x / 2 + .01f, 0, paneAt.z - .1f}, {paneAt.x + paneSize.x / 2 + .16f, paneSize.y + .12f, paneAt.z + .1f}, Look::steel);
    put({sweepAt.x - .16f, 0, sweepAt.z - .16f}, {sweepAt.x + .16f, sweepAt.y - .16f, sweepAt.z + .16f}, Look::steel);
    return all;
}
inline quat turnOf(const Slab& s) { return glm::angleAxis(s.slope, s.sideways ? vec3(0, 0, 1) : vec3(1, 0, 0)); }

// ---- Geometry ----
// A box with round edges. Its texture has two metres a side.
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
                    vec3 p;
                    p[a] = side * h[a], p[u] = x, p[v] = y;
                    const vec3 inner = glm::clamp(p, -(h - r), h - r), n = glm::normalize(p - inner);
                    vec3 along(0);
                    along[u] = 1;
                    along = glm::normalize(along - n * n[u]);
                    g.vertices.push_back({inner + n * r, n, vec2(x, y) / 2.f, vec4(along, -1), vec4(1)});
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
inline mat4 between(vec3 a, vec3 b) { // Turns y along the way from a to b, with its middle halfway.
    const vec3 way = glm::normalize(b - a), up(0, 1, 0);
    const float c = glm::dot(up, way);
    const quat turn = c < -.9999f ? quat(0, 1, 0, 0) : glm::normalize(quat(1 + c, glm::cross(up, way)));
    return glm::translate(mat4(1), (a + b) / 2.f) * glm::mat4_cast(turn);
}

// Deterministic pseudo-random numbers on every platform.
struct Chance {
    std::uint32_t state;
    float operator()() {
        state ^= state << 13, state ^= state >> 17, state ^= state << 5;
        return float(state >> 8) / 16777216.f;
    }
};
// A bright afternoon with thin clouds, drawn from numbers. The sun itself is a light of the scene.
inline raysynapse::materials::Panorama afternoon(vec3 sun) {
    raysynapse::materials::Panorama p{.width = 1024, .height = 512, .pixels = {}};
    Chance chance{2026};
    constexpr unsigned side = 64;
    std::vector<float> lattice(side * side);
    for (auto& v : lattice)
        v = chance();
    const auto noise = [&](vec2 at) {
        float sum = 0, weight = .5f;
        for (int octave = 0; octave < 6; ++octave, weight /= 2, at = at * 2.03f + 7.3f) {
            const vec2 cell = glm::floor(at), f = glm::smoothstep(vec2(0), vec2(1), at - cell);
            const auto value = [&](float x, float y) { return lattice[(unsigned(int(cell.y + y)) % side) * side + unsigned(int(cell.x + x)) % side]; };
            sum += weight * glm::mix(glm::mix(value(0, 0), value(1, 0), f.x), glm::mix(value(0, 1), value(1, 1), f.x), f.y);
        }
        return sum;
    };
    p.pixels.reserve(std::size_t(p.width) * p.height);
    for (unsigned y = 0; y < p.height; ++y)
        for (unsigned x = 0; x < p.width; ++x) {
            const float around = (float(x) + .5f) / float(p.width) * glm::two_pi<float>() - glm::pi<float>(), down = (float(y) + .5f) / float(p.height) * glm::pi<float>();
            const vec3 way(std::sin(down) * std::cos(around), std::cos(down), std::sin(down) * std::sin(around)); // The middle is +x. See docs/sky.md.
            const float up = std::max(way.y, 0.f), near = std::max(glm::dot(way, sun), 0.f);
            vec3 sky = glm::mix(vec3(.80f, .86f, .92f), vec3(.13f, .30f, .66f), std::pow(up, .48f));
            if (way.y > .02f) { // On a flat layer, so they gather towards the horizon.
                const float cover = glm::smoothstep(.46f, .78f, noise(vec2(way.x, way.z) / (way.y + .12f) * 1.3f + 40.f)) * glm::smoothstep(.02f, .22f, way.y);
                sky = glm::mix(sky, vec3(1.f, .985f, .96f) * (1.02f + .35f * std::pow(near, 6.f)), .8f * cover);
            }
            sky += vec3(1, .84f, .6f) * (.5f * std::pow(near, 60.f) + .16f * std::pow(near, 6.f));
            p.pixels.push_back(way.y < 0 ? glm::mix(sky, vec3(.19f, .19f, .195f), glm::smoothstep(0.f, .03f, -way.y)) : sky);
        }
    return p;
}

// ---- Cuts ----
struct Cell {
    std::vector<vec2> outline; // To the left.
    vec2 middle{0};
};
// A plate of this size with its centre at 0, cut into Voronoi cells: each piece is the area nearest to its seed.
inline std::vector<Cell> cut(vec2 size, unsigned columns, unsigned rows, std::uint32_t seed, float wild = .8f) {
    Chance chance{seed};
    std::vector<vec2> seeds;
    for (unsigned y = 0; y < rows; ++y)
        for (unsigned x = 0; x < columns; ++x)
            seeds.push_back((vec2(x, y) + .5f + wild * (vec2(chance(), chance()) - .5f)) / vec2(columns, rows) * size - size / 2.f);
    std::vector<Cell> out;
    for (const auto seed_ : seeds) {
        std::vector<vec2> area{{-size.x / 2, -size.y / 2}, {size.x / 2, -size.y / 2}, {size.x / 2, size.y / 2}, {-size.x / 2, size.y / 2}};
        for (const auto other : seeds) {
            if (other == seed_)
                continue;
            const vec2 way = other - seed_, middle = (other + seed_) / 2.f;
            std::vector<vec2> kept;
            for (std::size_t i = 0; i < area.size(); ++i) {
                const vec2 a = area[i], b = area[(i + 1) % area.size()];
                const float da = glm::dot(a - middle, way), db = glm::dot(b - middle, way);
                if (da <= 0)
                    kept.push_back(a);
                if ((da < 0) != (db < 0) && da != db)
                    kept.push_back(a + (b - a) * (da / (da - db)));
            }
            area = std::move(kept);
        }
        // Corners that lie on each other would make faces without a size.
        std::vector<vec2> clean;
        for (const auto p : area)
            if (clean.empty() || (glm::distance(p, clean.back()) > 1e-3f && glm::distance(p, clean.front()) > 1e-3f))
                clean.push_back(p);
        if (clean.size() < 3)
            continue;
        Cell cell{std::move(clean)};
        for (const auto p : cell.outline)
            cell.middle += p / float(cell.outline.size());
        out.push_back(std::move(cell));
    }
    return out;
}

// ---- Models ----
class Models {
    std::array<render::Material, std::size_t(Look::count)> looks;
    render::Texture clouds, grit;

    // Clouds or grains that repeat after two metres, with all smaller levels.
    static render::Texture noise(unsigned coarsest, float strength, float speckle) {
        constexpr unsigned side = 256;
        std::vector<float> value(side * side, 0);
        Chance chance{77};
        float weight = .5f;
        for (unsigned cells = coarsest; cells <= 128; cells *= 2, weight *= .62f) {
            std::vector<float> lattice(cells * cells);
            for (auto& v : lattice)
                v = chance() * 2 - 1;
            for (unsigned y = 0; y < side; ++y)
                for (unsigned x = 0; x < side; ++x) {
                    const float u = float(x) / side * float(cells), w = float(y) / side * float(cells);
                    const unsigned i = unsigned(u), j = unsigned(w);
                    const float a = glm::smoothstep(0.f, 1.f, u - float(i)), b = glm::smoothstep(0.f, 1.f, w - float(j));
                    const auto at = [&](unsigned p, unsigned q) { return lattice[(q % cells) * cells + p % cells]; };
                    value[y * side + x] += weight * glm::mix(glm::mix(at(i, j), at(i + 1, j), a), glm::mix(at(i, j + 1), at(i + 1, j + 1), a), b);
                }
        }
        render::Texture t{.name = "Grain", .width = side, .height = side, .levels = 0, .format = render::Format::srgb8, .bytes = {}};
        std::vector<float> level(side * side);
        for (std::size_t i = 0; i < value.size(); ++i)
            level[i] = std::clamp(.8f + strength * value[i] + speckle * (chance() - .5f), 0.f, 1.f);
        for (unsigned size = side;; size /= 2) {
            for (const float v : level) {
                const auto byte = std::uint8_t(std::lround(v * 255));
                t.bytes.insert(t.bytes.end(), {byte, byte, byte, 255});
            }
            ++t.levels;
            if (size == 1)
                return t;
            std::vector<float> smaller(size / 2 * (size / 2));
            for (unsigned y = 0; y < size / 2; ++y)
                for (unsigned x = 0; x < size / 2; ++x)
                    smaller[y * (size / 2) + x] = (level[2 * y * size + 2 * x] + level[2 * y * size + 2 * x + 1] + level[(2 * y + 1) * size + 2 * x] + level[(2 * y + 1) * size + 2 * x + 1]) / 4;
            level = std::move(smaller);
        }
    }

  public:
    Models() : clouds(noise(4, .2f, .05f)), grit(noise(32, .16f, .3f)) {
        const auto set = [&](Look look, const char* name, vec3 base, float roughness, float metallic = 0) -> render::Material& {
            auto& m = looks[std::size_t(look)];
            m.name = name, m.base = vec4(base, 1), m.roughness = roughness, m.metallic = metallic;
            return m;
        };
        set(Look::asphalt, "Asphalt", {.115f, .118f, .125f}, .92f);
        set(Look::concrete, "Concrete", {.47f, .46f, .44f}, .85f);
        set(Look::inside, "Broken concrete", {.36f, .34f, .31f}, .95f);
        set(Look::paint, "Road paint", {.78f, .77f, .72f}, .7f);
        set(Look::steel, "Steel", {.42f, .44f, .47f}, .38f, 1);
        set(Look::dark, "Dark parts", {.035f, .037f, .042f}, .5f);
        set(Look::wood, "Crate", {.46f, .29f, .14f}, .75f);
        set(Look::plank, "Crate frame", {.32f, .19f, .09f}, .8f);
        set(Look::orange, "Orange paint", {.86f, .23f, .035f}, .32f);
        set(Look::black, "Black paint", {.02f, .02f, .022f}, .4f);
        set(Look::tyre, "Tyre", {.022f, .022f, .024f}, .88f);
        set(Look::lamp, "Headlight", {.9f, .9f, .85f}, .2f).emissive = {5, 4.7f, 4};
        set(Look::tail, "Tail light", {.6f, .02f, .02f}, .3f).emissive = {2.4f, .05f, .03f};
        auto& glass = set(Look::glass, "Glass", {.62f, .80f, .80f}, .06f);
        glass.base.a = .34f, glass.blend = true;
        auto& water = set(Look::water, "Water", {.015f, .075f, .085f}, .07f);
        water.base.a = .78f, water.blend = true;
    }

    // Collects parts of one model.
    class Kit {
        const Models& models;
        render::MeshBuilder b;
        std::array<std::optional<render::MeshBuilder::MaterialId>, std::size_t(Look::count)> made;
        std::optional<render::MeshBuilder::TextureId> clouds, grit;

      public:
        explicit Kit(const Models& models) : models(models) {}
        render::MeshBuilder::MaterialId look(Look look) {
            auto& id = made[std::size_t(look)];
            if (!id) {
                std::optional<render::MeshBuilder::TextureId> map;
                if (look == Look::asphalt)
                    map = grit ? grit : grit = b.texture(models.grit);
                else if (look == Look::concrete || look == Look::inside || look == Look::wood || look == Look::plank)
                    map = clouds ? clouds : clouds = b.texture(models.clouds);
                id = b.material(models.looks[std::size_t(look)], {.albedo = map});
            }
            return *id;
        }
        Kit& add(render::Geometry shape, Look finish, const mat4& at = mat4(1)) {
            (void)b.mesh(std::move(shape), look(finish), at);
            return *this;
        }
        Kit& box(vec3 at, vec3 size, Look finish, float edge = .02f, const quat& turn = quat(1, 0, 0, 0)) {
            return add(rounded(size, edge), finish, glm::translate(mat4(1), at) * glm::mat4_cast(turn));
        }
        Kit& tube(vec3 from, vec3 to, float radius, Look finish) { return add(render::capsule(radius, glm::distance(from, to), 12, 4), finish, between(from, to)); }
        render::Scene finish() { return b.finish(); }
    };

    [[nodiscard]] render::Scene ground() const {
        Kit kit(*this);
        for (const auto& s : slabs())
            kit.box(s.at, s.size, s.look, s.look == Look::asphalt ? .03f : .015f, turnOf(s));
        const auto stripe = [&](vec3 at, vec2 size) { kit.box(at + vec3(0, .004f, 0), {size.x, .012f, size.y}, Look::paint, .003f); };
        for (int i = 0; i < 9; ++i) // A lane for the car.
            stripe({2.2f, 0, 8 - 3.f * float(i)}, {.14f, 1.5f});
        stripe({0, 0, 10}, {5.2f, .14f});
        for (const float x : {-2.6f, 2.6f})
            stripe({x, 0, 12.5f}, {.14f, 5});
        for (int i = 0; i < 14; ++i) // The edge of the water.
            stripe({pondLow.x - .35f, 0, pondLow.z + .5f + float(i)}, {.22f, .5f});
        return kit.finish();
    }
    [[nodiscard]] render::Scene water() const {
        Kit kit(*this);
        const vec3 size = pondHigh - pondLow;
        kit.add(render::plane(size.x, size.z), Look::water, glm::rotate(mat4(1), -glm::half_pi<float>(), vec3(1, 0, 0)));
        return kit.finish();
    }
    // One metre a side, with a frame.
    [[nodiscard]] render::Scene crate() const {
        Kit kit(*this);
        kit.box({}, vec3(.94f), Look::wood, .01f);
        for (int a = 0; a < 3; ++a)
            for (const float x : {-1.f, 1.f})
                for (const float y : {-1.f, 1.f}) {
                    vec3 at, size(.12f);
                    at[a] = 0, at[(a + 1) % 3] = x * .44f, at[(a + 2) % 3] = y * .44f;
                    size[a] = 1;
                    kit.box(at, size, Look::plank, .012f);
                }
        return kit.finish();
    }
    [[nodiscard]] render::Scene barrel() const { // .9 metres high.
        Kit kit(*this);
        kit.add(render::cylinder(.29f, .29f, .88f, 32), Look::orange);
        for (const float y : {-.43f, -.15f, .15f, .43f})
            kit.add(render::torus(.29f, .017f, 32, 8), Look::dark, glm::translate(mat4(1), vec3(0, y, 0)) * glm::rotate(mat4(1), glm::half_pi<float>(), vec3(1, 0, 0)));
        return kit.finish();
    }
    [[nodiscard]] render::Scene ball(float radius) const {
        Kit kit(*this);
        return kit.add(render::sphere(radius, 32, 16), Look::steel).finish();
    }
    [[nodiscard]] render::Scene lift() const {
        Kit kit(*this);
        kit.box({}, {1.9f, .12f, 1.9f}, Look::steel, .02f);
        for (const float s : {-1.f, 1.f})
            kit.box({s * .9f, .065f, 0}, {.1f, .02f, 1.9f}, Look::orange, .005f), kit.box({0, .065f, s * .9f}, {1.9f, .02f, .1f}, Look::orange, .005f);
        return kit.finish();
    }
    [[nodiscard]] render::Scene sweeper(float length) const {
        Kit kit(*this);
        const int parts = 8;
        for (int i = 0; i < parts; ++i)
            kit.box({(float(i) + .5f - parts / 2.f) * length / parts, 0, 0}, {length / parts, .2f, .2f}, i % 2 ? Look::black : Look::orange, .02f);
        kit.add(render::cylinder(.17f, .17f, .26f, 24), Look::steel);
        return kit.finish();
    }
    // A piece of a plate that lies in x and y and is `deep` thick. The texture runs on over the cuts.
    [[nodiscard]] render::Scene piece(const Cell& cell, float deep, Look face, Look inside) const {
        render::Geometry faces, edges;
        const auto count = std::uint32_t(cell.outline.size());
        for (const float side : {1.f, -1.f}) {
            const auto first = std::uint32_t(faces.vertices.size());
            for (const auto p : cell.outline)
                faces.vertices.push_back({vec3(p - cell.middle, side * deep / 2), {0, 0, side}, p / 2.f, {1, 0, 0, -1}, vec4(1)});
            for (std::uint32_t i = 1; i + 1 < count; ++i)
                faces.indices.insert(faces.indices.end(), {first, first + (side > 0 ? i : i + 1), first + (side > 0 ? i + 1 : i)});
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            const vec2 a = cell.outline[i] - cell.middle, b = cell.outline[(i + 1) % count] - cell.middle, along = glm::normalize(b - a);
            const vec3 n(along.y, -along.x, 0);
            const auto first = std::uint32_t(edges.vertices.size());
            for (const auto& [p, z] : {std::pair{a, -1.f}, {b, -1.f}, {b, 1.f}, {a, 1.f}})
                edges.vertices.push_back({vec3(p, z * deep / 2), n, vec2(glm::dot(p, along), z * deep / 2) / 2.f, vec4(along, 0, -1), vec4(1)});
            edges.indices.insert(edges.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
        }
        Kit kit(*this);
        return kit.add(std::move(faces), face).add(std::move(edges), inside).finish();
    }
    [[nodiscard]] render::Scene block(vec3 size) const {
        Kit kit(*this);
        return kit.box({}, size, Look::concrete, .012f).finish();
    }

    // The car looks along +z. Its origin is between the wheels, at the height of their axles.
    [[nodiscard]] render::Scene car() const {
        Kit kit(*this);
        const auto tilt = [](float degrees) { return glm::angleAxis(glm::radians(degrees), vec3(1, 0, 0)); };
        kit.box({0, -.06f, 0}, {1.2f, .12f, 2.9f}, Look::dark, .04f);
        kit.box({0, .16f, 1.28f}, {.98f, .3f, .86f}, Look::orange, .1f, tilt(7)); // The nose.
        kit.box({0, .02f, 1.74f}, {1.34f, .14f, .16f}, Look::dark, .05f);
        kit.box({0, .3f, -1.18f}, {.9f, .42f, .66f}, Look::dark, .06f); // The engine.
        kit.box({0, .55f, -1.2f}, {.74f, .08f, .5f}, Look::steel, .03f);
        for (const float s : {-1.f, 1.f}) {
            kit.box({s * .63f, .12f, -.05f}, {.24f, .28f, 1.3f}, Look::orange, .07f); // The sides.
            kit.box({s * .82f, .42f, 1.2f}, {.3f, .05f, .74f}, Look::orange, .024f, tilt(3)), kit.box({s * .82f, .45f, -1.15f}, {.34f, .05f, .82f}, Look::orange, .024f, tilt(-3));
            kit.box({s * .3f, .1f, -.3f}, {.44f, .14f, .48f}, Look::black, .05f), kit.box({s * .3f, .42f, -.6f}, {.44f, .66f, .12f}, Look::black, .05f, tilt(-14)); // Seats.
            kit.add(render::sphere(.085f, 20, 10), Look::lamp, glm::translate(mat4(1), vec3(s * .33f, .24f, 1.66f)) * glm::scale(mat4(1), vec3(1, 1, .45f)));
            kit.box({s * .4f, .3f, -1.53f}, {.2f, .06f, .03f}, Look::tail, .012f);
            // The cage.
            const vec3 foot(s * .56f, .24f, .72f), front(s * .52f, 1.18f, .22f), back(s * .52f, 1.2f, -.68f), end(s * .5f, .5f, -1.4f);
            kit.tube(foot, front, .026f, Look::dark).tube(front, back, .026f, Look::dark).tube(back, end, .026f, Look::dark).tube(back, {s * .56f, .2f, -.72f}, .026f, Look::dark);
        }
        for (const auto& [y, z] : {std::pair{1.18f, .22f}, {1.2f, -.68f}, {.5f, -1.4f}, {.24f, .72f}})
            kit.tube({-.52f, y, z}, {.52f, y, z}, .026f, Look::dark);
        kit.box({0, .42f, .62f}, {1.0f, .16f, .14f}, Look::black, .05f);
        kit.add(render::torus(.15f, .016f, 28, 10), Look::black, glm::translate(mat4(1), vec3(.3f, .52f, .34f)) * glm::mat4_cast(tilt(-24)));
        kit.tube({.3f, .5f, .36f}, {.3f, .42f, .56f}, .016f, Look::dark);
        return kit.finish();
    }
    // With its axle along x. Both sides look the same.
    [[nodiscard]] render::Scene wheel(float radius, float width) const {
        Kit kit(*this);
        const mat4 side = glm::rotate(mat4(1), glm::half_pi<float>(), vec3(0, 0, 1));
        kit.add(render::cylinder(radius, radius, width * .72f, 40), Look::tyre, side);
        for (const float s : {-1.f, 1.f})
            kit.add(render::torus(radius - .06f, .06f, 40, 12), Look::tyre, glm::translate(mat4(1), vec3(s * (width / 2 - .06f), 0, 0)) * glm::rotate(mat4(1), glm::half_pi<float>(), vec3(0, 1, 0)));
        kit.add(render::cylinder(radius * .6f, radius * .6f, width * .8f, 28), Look::steel, side);
        kit.add(render::cylinder(.06f, .06f, width * 1.02f, 16), Look::orange, side);
        for (int i = 0; i < 20; ++i) // The profile.
            kit.add(rounded({width * .86f, .035f, .045f}, .01f), Look::tyre, glm::rotate(mat4(1), float(i) / 20 * glm::two_pi<float>(), vec3(1, 0, 0)) * glm::translate(mat4(1), vec3(0, radius, 0)));
        for (int i = 0; i < 5; ++i)
            kit.add(rounded({width * .86f, radius * .5f, .05f}, .012f), Look::dark, glm::rotate(mat4(1), float(i) / 5 * glm::two_pi<float>(), vec3(1, 0, 0)) * glm::translate(mat4(1), vec3(0, radius * .32f, 0)));
        return kit.finish();
    }
};
constexpr float wheelRadius = .37f, wheelWidth = .26f;
inline physics::Shape carShape() {
    return physics::compound({{physics::box({1.4f, .5f, 3.1f}), {{0, .13f, 0}}}, {physics::box({1.3f, .34f, .34f}), {{0, -.02f, 1.7f}}}, {physics::box({1.05f, .75f, .95f}), {{0, .8f, -.25f}}}});
}
inline physics::VehicleSettings carSettings() {
    physics::VehicleSettings s;
    s.axle({.at = {.82f, 0, 1.18f}, .radius = wheelRadius, .width = wheelWidth, .steer = .55f});
    s.axle({.at = {.82f, 0, -1.14f}, .radius = wheelRadius, .width = wheelWidth, .drive = 1, .hold = 1});
    s.roads = {On::ground, On::house, On::thing, On::rubble}; // Not the dummies.
    return s;
}
constexpr vec3 seat{.3f, .3f, -.34f}; // Of the hips of the driver.
} // namespace yard
