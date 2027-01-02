// SPDX-License-Identifier: MIT
// Rain, snow and wet ground in a street, on both players (docs/rain-and-snow.md). A shot is a line of settings, such as
// `rain | rain=10 wind=3 wet=1 frames=24`, and weather.mjs holds those that it measures.
//   kit-check-weather <new folder> <file of shots> [--debug] [--software]
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/lightning.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/render/weather-sky.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace {
using namespace raysynapse;
namespace fs = std::filesystem;
using glm::vec2, glm::vec3, glm::vec4;

struct Settings {
    std::map<std::string, float> values;
    explicit Settings(const std::string& line = {}) {
        std::istringstream in(line);
        for (std::string word; in >> word;) {
            const auto at = word.find('=');
            float value = 1;
            if (at != std::string::npos)
                value = std::stof(word.substr(at + 1));
            values[word.substr(0, at)] = value;
        }
    }
    [[nodiscard]] float operator()(const char* name, float otherwise = 0) const {
        const auto at = values.find(name);
        return at == values.end() ? otherwise : at->second;
    }
    [[nodiscard]] bool has(const char* name) const { return values.contains(name); }
};

// What the pipeline is built with. Everything else changes from frame to frame.
constexpr std::array reserved{"width", "height", "samples", "scale", "fog", "mirrors", "cascades", "noweather", "nosky", "lobes", "ao", "own"};

// ---------------------------------------------------------------------------
// Pictures of materials, worked out here so that nothing has to be loaded.

float hash(int x, int y, unsigned seed) {
    unsigned h = unsigned(x) * 374761393u + unsigned(y) * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xffffff) / 16777216.f;
}
// Noise that repeats after `cells`.
float noise(float x, float y, int cells, unsigned seed) {
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    const auto smooth = [](float t) { return t * t * (3 - 2 * t); };
    const float fx = smooth(x - float(ix)), fy = smooth(y - float(iy));
    const auto at = [&](int a, int b) { return hash(((a % cells) + cells) % cells, ((b % cells) + cells) % cells, seed); };
    return glm::mix(glm::mix(at(ix, iy), at(ix + 1, iy), fx), glm::mix(at(ix, iy + 1), at(ix + 1, iy + 1), fx), fy);
}
struct Texel {
    vec3 color{.5f};
    float height = 0, rough = 1, occlusion = 1;
};
struct Look {
    render::Texture albedo, normal, orm;
};
// `metres` is what the picture covers, for the slopes of its heights in metres.
Look picture(const std::string& name, unsigned size, float metres, const std::function<Texel(float, float)>& texel) {
    std::vector<Texel> texels(std::size_t(size) * size);
    for (unsigned y = 0; y < size; ++y)
        for (unsigned x = 0; x < size; ++x)
            texels[std::size_t(y) * size + x] = texel((float(x) + .5f) / float(size), (float(y) + .5f) / float(size));
    std::vector<vec3> colors, slopes, surfaces;
    const float step = metres / float(size);
    for (unsigned y = 0; y < size; ++y)
        for (unsigned x = 0; x < size; ++x) {
            const auto h = [&](unsigned a, unsigned b) { return texels[std::size_t(b % size) * size + a % size].height; };
            const auto& t = texels[std::size_t(y) * size + x];
            const vec3 n = glm::normalize(vec3((h(x + size - 1, y) - h(x + 1, y)) / (2 * step), (h(x, y + 1) - h(x, y + size - 1)) / (2 * step), 1));
            colors.push_back(t.color);
            slopes.push_back(n);
            surfaces.push_back({t.occlusion, t.rough, 0});
        }
    unsigned levels = 1;
    while (size >> levels)
        ++levels;
    const auto store = [&](std::vector<vec3> from, render::Format format, const char* kind, bool encode, bool direction) {
        render::Texture out{name + kind, size, size, levels, format, {}};
        for (unsigned side = size;; side /= 2) {
            for (const auto& v : from) {
                const auto c = direction ? glm::normalize(v) * .5f + .5f : v;
                for (int k = 0; k < 3; ++k) {
                    const float u = glm::clamp(c[k], 0.f, 1.f);
                    out.bytes.push_back(std::uint8_t(255 * (encode ? (u <= .0031308f ? 12.92f * u : 1.055f * std::pow(u, 1 / 2.4f) - .055f) : u) + .5f));
                }
                out.bytes.push_back(255);
            }
            if (side == 1)
                break;
            std::vector<vec3> next;
            for (unsigned y = 0; y < side; y += 2)
                for (unsigned x = 0; x < side; x += 2)
                    next.push_back((from[y * side + x] + from[y * side + x + 1] + from[(y + 1) * side + x] + from[(y + 1) * side + x + 1]) * .25f);
            from = std::move(next);
        }
        return out;
    };
    return {store(colors, render::Format::srgb8, " colour", true, false), store(slopes, render::Format::rgba8, " normal", false, true),
            store(surfaces, render::Format::rgba8, " surface", false, false)};
}
Texel asphalt(float u, float v) {
    // Stones of half a centimetre to three in dark binder, over four metres. The large ones lie on the small ones.
    const auto stones = [&](int across, int seed, float share) {
        float best = 9, other = 9, tone = 0, high = 0;
        const float x = u * float(across), y = v * float(across);
        for (int j = -2; j <= 2; ++j)
            for (int i = -2; i <= 2; ++i) {
                const int cx = int(std::floor(x)) + i, cy = int(std::floor(y)) + j, ax = (cx + across) % across, ay = (cy + across) % across;
                if (hash(ax, ay, seed + 4) > share)
                    continue;
                const float size = .7f + .6f * hash(ax, ay, seed + 3);
                const float d = std::hypot(x - float(cx) - hash(ax, ay, seed), y - float(cy) - hash(ax, ay, seed + 1)) / size;
                if (d < best)
                    other = best, best = d, tone = hash(ax, ay, seed + 2), high = hash(ax, ay, seed + 5);
                else
                    other = std::min(other, d);
            }
        return vec3(glm::smoothstep(.02f, .3f, other - best) * (1 - glm::smoothstep(.45f, .75f, best)), tone, high);
    };
    const vec3 large = stones(200, 1, .55f), small = stones(420, 11, .85f);
    const float stone = std::max(large.x, .7f * small.x), tone = glm::mix(small.y, large.y, large.x);
    const float patches = noise(u * 6, v * 6, 6, 5) * .6f + noise(u * 19, v * 19, 19, 6) * .4f;
    const vec3 rock = glm::mix(vec3(.07f, .068f, .066f), vec3(.2f, .19f, .175f), tone * tone * tone);
    return {glm::mix(vec3(.035f), rock, stone) * (.75f + .5f * patches), std::max((.0014f + .0014f * large.z) * large.x, .0009f * small.x), .86f + .1f * (1 - stone), .75f + .25f * stone};
}
Texel flags(float u, float v) {
    // Concrete slabs of half a metre, over two metres.
    const float x = u * 4, y = v * 4, fx = x - std::floor(x), fy = y - std::floor(y);
    const float edge = std::min(std::min(fx, 1 - fx), std::min(fy, 1 - fy)) * .5f, slab = glm::smoothstep(.002f, .007f, edge);
    const float tone = hash(int(x), int(y), 11), grain = noise(u * 230, v * 230, 230, 12), patches = noise(u * 9, v * 9, 9, 13);
    return {vec3(.33f, .32f, .3f) * (.72f + .22f * tone + .12f * grain + .16f * patches) * (.35f + .65f * slab), .004f * slab + .0006f * grain, .82f, .5f + .5f * slab};
}
Texel bricks(float u, float v) {
    // Two metres by two.
    const float row = v * 28, y = row - std::floor(row), x0 = u * 9 + (int(row) % 2 ? .5f : 0.f), x = x0 - std::floor(x0);
    const float dx = std::min(x, 1 - x) * .222f, dy = std::min(y, 1 - y) * .0714f, brick = glm::smoothstep(.003f, .007f, std::min(dx, dy));
    const float tone = hash(int(x0) % 9, int(row), 21), grain = noise(u * 180, v * 180, 180, 22);
    const vec3 clay = glm::mix(vec3(.2f, .075f, .045f), vec3(.36f, .15f, .09f), tone) * (.7f + .5f * grain);
    return {glm::mix(vec3(.34f, .32f, .29f) * (.8f + .3f * grain), clay, brick), .008f * brick + .001f * grain, .9f, .6f + .4f * brick};
}
Texel planks(float u, float v) {
    // One metre by one, boards of an eighth.
    const float x = u * 8, f = x - std::floor(x), gap = glm::smoothstep(.0f, .05f, std::min(f, 1 - f)), tone = hash(int(x), 0, 31);
    const float grain = noise(u * 160, v * 6 + 7 * tone, 160, 32) * .6f + noise(u * 60, v * 3, 60, 33) * .4f;
    return {glm::mix(vec3(.16f, .09f, .05f), vec3(.36f, .22f, .12f), grain) * (.75f + .4f * tone) * (.25f + .75f * gap), .004f * gap + .0012f * grain, .75f, .4f + .6f * gap};
}
Texel soil(float u, float v) {
    // Short grass on earth, over two metres.
    const float blades = noise(u * 190, v * 40, 190, 41) * noise(u * 70, v * 210, 210, 42), patches = noise(u * 7, v * 7, 7, 43), fine = noise(u * 256, v * 256, 256, 44);
    return {glm::mix(vec3(.05f, .085f, .02f), vec3(.13f, .17f, .05f), glm::clamp(1.6f * blades + .3f * patches, 0.f, 1.f)) * (.6f + .7f * fine), .03f * blades, .95f, .5f + .8f * blades};
}

struct Check {
    fs::path shaders;
    bool debug = false, software = false;
    render::Scene scene;
    std::vector<render::lights::Light> lamps;
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::string made, said;
    unsigned width = 1280, height = 720;
    unsigned lift = 0; // The draw of a platform that moves.
    unsigned card = 0; // That of a white card which stays dry.
    unsigned railing = 0; // That of a railing across the road, shown with `railing=1`.
    std::vector<render::Wetting> wettings; // Those of the materials. `unstated=1` draws without them.

    explicit Check(fs::path programs, bool debugLayer = false, bool processor = false) : shaders(std::move(programs)), debug(debugLayer), software(processor) { build(); }

    void build() {
        render::MeshBuilder b;
        const auto look = [&](const char* name, unsigned size, float metres, Texel (*texel)(float, float), render::Material m = {}) {
            const auto p = picture(name, size, metres, texel);
            m.name = name, m.roughness = 1;
            return b.material(m, {.albedo = b.texture(p.albedo), .normal = b.texture(p.normal), .orm = b.texture(p.orm)});
        };
        const auto road = look("Asphalt", 1024, 4, asphalt), pavement = look("Slabs", 512, 2, flags), brick = look("Brick", 512, 2, bricks),
                   wood = look("Planks", 512, 1, planks), grass = look("Grass", 512, 2, soil, {.wetting = render::Wetting::foliage});
        const auto plaster = b.material({.name = "Plaster", .base = {.62f, .57f, .47f, 1}, .roughness = .9f});
        const auto stone = b.material({.name = "Kerb", .base = {.34f, .33f, .31f, 1}, .roughness = .8f});
        const auto tiles = b.material({.name = "Roof", .base = {.24f, .09f, .06f, 1}, .roughness = .7f});
        const auto cloth = b.material({.name = "Awning", .base = {.42f, .05f, .05f, 1}, .roughness = .95f, .doubleSided = true});
        const auto steel = b.material({.name = "Steel", .base = {.42f, .43f, .45f, 1}, .roughness = .35f, .metallic = 1});
        const auto dark = b.material({.name = "Iron", .base = {.03f, .035f, .035f, 1}, .roughness = .5f});
        const auto paint = b.material({.name = "Paint", .base = {.03f, .09f, .22f, 1}, .roughness = .28f, .coat = 1});
        const auto glass = b.material({.name = "Panes", .base = {.02f, .025f, .03f, 1}, .roughness = .05f});
        const auto lit = b.material({.name = "Lit panes", .base = {.05f, .04f, .03f, 1}, .emissive = {.55f, .32f, .13f}, .roughness = .05f});
        const auto glow = b.material({.name = "Lamp", .base = {.5f, .5f, .5f, 1}, .emissive = {6, 4.2f, 2.4f}, .roughness = .3f});
        const auto leaves = b.material({.name = "Leaves", .base = {.05f, .09f, .025f, 1}, .roughness = .8f, .wetting = render::Wetting::foliage});
        const auto rubber = b.material({.name = "Rubber", .base = {.02f, .02f, .02f, 1}, .roughness = .9f, .wetting = render::Wetting::sealed});
        const auto white = b.material({.name = "Marking", .base = {.62f, .62f, .58f, 1}, .roughness = .75f});

        const auto at = [](vec3 p, vec3 s = vec3(1)) { return glm::scale(glm::translate(glm::mat4(1), p), s); };
        // A rectangle from a corner with its picture in metres. The front is to the side of cross(u, v).
        const auto sheet = [&](const auto& finish, vec3 p, vec3 u, vec3 v, float metres) {
            const std::array<vec3, 4> corners{p, p + u, p + u + v, p + v};
            const float a = glm::length(u) / metres, c = glm::length(v) / metres;
            const std::array<vec2, 4> uv{vec2(0), {a, 0}, {a, c}, {0, c}};
            constexpr std::array<std::uint32_t, 6> order{0, 1, 2, 0, 2, 3};
            return b.mesh(render::triangles(corners, order, uv), finish);
        };
        const auto cube = b.geometry(render::box(1, 1, 1));
        const auto ball = b.geometry(render::sphere(1, 48, 24));
        const auto block = [&](const auto& finish, vec3 middle, vec3 size) { return b.mesh(cube, finish, at(middle, size)); };
        // A surface over a grid of places.
        const auto land = [&](const auto& finish, vec2 from, vec2 to, int n, float metres, const std::function<float(float, float)>& h) {
            std::vector<vec3> places;
            std::vector<vec2> uv;
            std::vector<std::uint32_t> order;
            for (int j = 0; j <= n; ++j)
                for (int i = 0; i <= n; ++i) {
                    const vec2 p = glm::mix(from, to, vec2(i, j) / float(n));
                    places.push_back({p.x, h(p.x, p.y), p.y});
                    uv.push_back(p / metres);
                    if (i < n && j < n) {
                        const unsigned k = unsigned(j * (n + 1) + i), m = unsigned(n + 1);
                        for (const auto id : {k, k + m, k + 1, k + 1, k + m, k + m + 1})
                            order.push_back(id);
                    }
                }
            (void)b.mesh(render::triangles(places, order, uv), finish);
        };
        // The road falls a little from its middle to the kerbs, like real ones.
        land(road, {-4, -80}, {4, 30}, 64, 4, [](float x, float z) { return -.02f * std::abs(x) - .012f * std::sin(z * .23f) * std::cos(x * .6f); });
        for (int i = 0; i < 9; ++i)
            (void)sheet(white, {-.07f, .016f, 6 - 9.f * float(i)}, {.14f, 0, 0}, {0, 0, -3}, 1);
        for (const float side : {-1.f, 1.f}) {
            (void)block(stone, {side * 4.09f, -.03f, -25}, {.18f, .32f, 110});
            const float inner = side < 0 ? -7.5f : 4.18f;
            (void)sheet(pavement, {inner, .125f, 30}, {3.32f, 0, 0}, {0, 0, -110}, 2);
        }
        // Houses.
        const auto house = [&](float x, float z, float wide, float tall, const auto& wall, bool left, unsigned seed) {
            const float face = left ? -7.5f : 7.5f, deep = 8, back = left ? face - deep : face + deep, out = left ? 1.f : -1.f;
            const vec3 along(0, 0, left ? -wide : wide), foot(face, 0, left ? z + wide : z);
            (void)x;
            (void)sheet(wall, foot, along, {0, tall, 0}, 2);
            (void)sheet(wall, {left ? back : face, 0, z + wide}, {deep, 0, 0}, {0, tall, 0}, 2);
            (void)sheet(wall, {left ? face : back, 0, z}, {-deep, 0, 0}, {0, tall, 0}, 2);
            // The walls are sheets with one side. This keeps the sun from shining through the house.
            (void)block(wall, {.5f * (face + back), .5f * tall - .05f, z + .5f * wide}, {deep - .1f, tall - .1f, wide - .1f});
            // A roof with a ridge along the street that stands out over the walls.
            const float low = tall - .1f, ridge = tall + 2.6f, mid = .5f * (face + back), over = .55f;
            (void)sheet(tiles, {left ? mid : mid, ridge, z - over}, {left ? (face - mid) + over : (back - mid) + over, low - ridge, 0}, {0, 0, wide + 2 * over}, 1);
            (void)sheet(tiles, {left ? mid : mid, ridge, z + wide + over}, {left ? (back - mid) - over : (face - mid) - over, low - ridge, 0}, {0, 0, -wide - 2 * over}, 1);
            (void)block(dark, {face + out * .5f, low - .06f, z + .5f * wide}, {.12f, .1f, wide + 2 * over});
            for (int floor = 0; floor * 3 + 3.f < tall; ++floor)
                for (int i = 0; float(i) * 2.2f + 2 < wide; ++i) {
                    const float wz = z + 1.3f + 2.2f * float(i), wy = 1.75f + 3 * float(floor);
                    (void)block(hash(i, floor, seed) > .62f ? lit : glass, {face + out * .005f, wy, wz}, {.03f, 1.35f, 1});
                    (void)block(stone, {face + out * .06f, wy - .74f, wz}, {.2f, .08f, 1.2f});
                    (void)block(plaster, {face + out * .03f, wy + .76f, wz}, {.1f, .14f, 1.2f});
                }
        };
        house(0, 2, 12, 6.6f, brick, true, 1);
        house(0, -10, 11, 9.4f, plaster, true, 2);
        house(0, -23, 12, 6.8f, brick, true, 3);
        house(0, -38, 13, 9.2f, plaster, true, 4);
        house(0, -4, 12, 9.2f, plaster, false, 5);
        house(0, -17, 12, 6.7f, brick, false, 6);
        house(0, -31, 12, 9.6f, brick, false, 7);
        house(0, -47, 14, 6.6f, plaster, false, 8);
        // An awning over a shop, with a bench and crates under it and beside it.
        (void)sheet(cloth, {-7.48f, 3.05f, 1}, {2.4f, -.55f, 0}, {0, 0, -5.5f}, 1);
        (void)sheet(cloth, {-5.08f, 2.5f, 1}, {0, -.25f, 0}, {0, 0, -5.5f}, 1);
        for (const float z : {1.f, -4.5f})
            (void)sheet(cloth, {-7.48f, 3.05f, z}, {2.4f, -.55f, 0}, {0, -.25f, 0}, 1);
        for (const float z : {.9f, -4.4f})
            (void)block(steel, {-5.1f, 1.3f, z}, {.05f, 2.4f, .05f});
        for (const float z : {-.6f, -7.6f}) {
            (void)block(wood, {-6.9f, .58f, z}, {.5f, .06f, 1.7f});
            (void)block(wood, {-7.12f, .85f, z}, {.05f, .4f, 1.7f});
            for (const float s : {-.7f, .7f})
                (void)block(dark, {-6.9f, .34f, z + s}, {.42f, .44f, .06f});
        }
        (void)block(wood, {-5.6f, .4f, -3.4f}, {.6f, .55f, .8f});
        (void)block(wood, {-4.7f, .4f, 3.1f}, {.6f, .55f, .8f});
        // Lamps along both sides.
        for (int i = 0; i < 4; ++i)
            for (const float side : {-1.f, 1.f}) {
                const float z = 1.5f - 16 * float(i) - (side > 0 ? 8.f : 0.f);
                (void)block(dark, {side * 4.6f, 2.3f, z}, {.1f, 4.4f, .1f});
                (void)block(dark, {side * 4.25f, 4.5f, z}, {.8f, .07f, .07f});
                (void)block(glow, {side * 3.95f, 4.44f, z}, {.32f, .05f, .16f});
                lamps.push_back({.position = {side * 3.95f, 4.36f, z}, .range = 22, .intensity = vec3(26, 17.5f, 9), .radius = .08f,
                                 .direction = {0, -1, 0}, .outer = 1.35f, .inner = .7f});
            }
        // A parked car, roughly.
        const vec3 car(2.7f, 0, -5);
        (void)block(paint, car + vec3(0, .55f, 0), {1.75f, .55f, 4.2f});
        (void)block(glass, car + vec3(0, 1.08f, .15f), {1.5f, .5f, 2.1f});
        (void)block(paint, car + vec3(0, 1.35f, .15f), {1.52f, .06f, 2});
        for (const float x : {-.8f, .8f})
            for (const float z : {-1.35f, 1.35f})
                (void)b.mesh(ball, rubber, at(car + vec3(x, .32f, z), {.12f, .33f, .33f}));
        (void)b.mesh(ball, steel, at({5.6f, .5f, 1.2f}, vec3(.38f)));
        (void)b.mesh(ball, plaster, at({5.9f, .42f, -.2f}, vec3(.3f)));
        (void)block(steel, {4.9f, .62f, -2.6f}, {.5f, 1, .5f});
        // Land below and around it all, a hand lower.
        land(grass, {-400, -500}, {400, 300}, 40, 2, [](float, float) { return -.35f; });
        // A park with slopes and a hollow behind the last houses, and trees.
        land(grass, {-60, -150}, {60, -80}, 48, 2, [](float x, float z) { return .1f + 2.5f * glm::smoothstep(-85.f, -120.f, z) * (1 + std::sin(x * .13f)) * .8f; });
        for (int i = 0; i < 14; ++i) {
            const vec3 p(-40 + 6.2f * float(i) + 3 * hash(i, 0, 60), 1.5f, -96 - 18 * hash(i, 1, 60));
            const float s = 2 + 1.6f * hash(i, 2, 60);
            (void)block(dark, p + vec3(0, .8f, 0), {.35f, 4, .35f});
            (void)b.mesh(ball, leaves, at(p + vec3(0, 2.6f + s, 0), {s, 1.25f * s, s}));
        }
        // Away from the street: road that lies level, and road that falls by 10 degrees, where no puddle stays.
        (void)sheet(road, {24, .5f, 20}, {6, 0, 0}, {0, 0, -6}, 4);
        (void)sheet(road, {32, .5f, 20}, {5.909f, 1.042f, 0}, {0, 0, -6}, 4);
        // A dry polished floor and a duller one, with something bright to mirror. No weather may change them.
        for (const float x : {52.f, 55.f})
            (void)sheet(b.material({.name = "Polished", .base = {.12f, .12f, .13f, 1}, .roughness = x < 54 ? .06f : .25f}), {x, .5f, 20}, {3, 0, 0}, {0, 0, -8}, 4);
        for (int i = 0; i < 6; ++i)
            (void)block(i % 2 ? lit : brick, {52.7f + .92f * float(i), 1.25f, 12.6f}, {.5f, 1.5f, .3f});
        // Ground whose right half blends, with nothing to see through. Both get as wet and as white.
        for (const bool blend : {false, true})
            (void)sheet(b.material({.name = blend ? "Pane" : "Plate", .base = {.8f, .8f, .8f, 1}, .roughness = 1, .blend = blend}), {blend ? 62.f : 60.f, .5f, 20}, {2, 0, 0}, {0, 0, -4}, 4);
        // Green ground of one colour and roughness that takes water in the four ways of Material::wetting, in their order.
        for (const auto wetting : {render::Wetting::automatic, render::Wetting::sealed, render::Wetting::porous, render::Wetting::foliage})
            (void)sheet(b.material({.name = "Green ground", .base = {.25f, .4f, .12f, 1}, .roughness = .7f, .wetting = wetting}), {68 + 2 * float(wetting), .5f, 20}, {2, 0, 0}, {0, 0, -4}, 4);
        // Bars 2 cm wide and 12 cm apart between two rails. From the start of the street they are less than a pixel wide.
        render::Geometry bars;
        const auto bar = [&](vec3 middle, vec3 size) {
            auto shape = render::box(size.x, size.y, size.z);
            const auto first = std::uint32_t(bars.vertices.size());
            for (auto& vertex : shape.vertices)
                vertex.position += middle, bars.vertices.push_back(vertex);
            for (const auto index : shape.indices)
                bars.indices.push_back(first + index);
        };
        for (int i = -32; i <= 32; ++i)
            bar({.12f * float(i), .5f, -15}, {.02f, .9f, .02f});
        for (const float y : {.07f, .97f})
            bar({0, y, -15}, {7.8f, .04f, .04f});
        railing = unsigned(b.mesh(bars, dark).index());
        // A white card and the same as ground that takes the weather, to measure the light and what falls on it.
        for (const char* name : {"Card", "White ground"})
            (void)sheet(b.material({.name = name, .base = {.8f, .8f, .8f, 1}, .roughness = 1}), {name[0] == 'C' ? 40.f : 44.f, .5f, 20}, {4, 0, 0}, {0, 0, -4}, 4);
        (void)block(wood, {40, 3.2f, -3}, {3, .12f, 3});
        scene = b.finish();
        for (const auto& material : scene.materials)
            wettings.push_back(material.wetting);
        card = unsigned(scene.draws.size() - 3);
        lift = unsigned(scene.draws.size() - 1);
    }

    void prepare(const Settings& s) {
        std::string wanted;
        for (const auto* name : reserved)
            wanted += s.has(name) ? std::string(name) + "=" + std::to_string(s(name)) + " " : "";
        if (pipeline && wanted == made)
            return;
        pipeline.reset(); // One pipeline per window.
        width = unsigned(s("width", 1280)), height = unsigned(s("height", 720));
        gpu::Quality q{.photometric = true, .openSky = !s("nosky"), .weather = !s("noweather")};
        q.sceneSamples = unsigned(s("samples", 1));
        q.lobes = s("lobes") != 0;
        if (s("scale", 100))
            q.temporalScale = s("scale", 100) < 60 ? gpu::TemporalScale::percent50 : s("scale", 100) < 100 ? gpu::TemporalScale::percent67 : gpu::TemporalScale::native;
        q.fogTile = s("fog") ? 16 : 0;
        q.ambientOcclusion = s("ao", 1);
        q.screenReflections = s("mirrors", 1);
        q.outputPass = q.bloomPyramid = true;
        if (s("cascades", 3))
            q.sunCascades = unsigned(s("cascades", 3)), q.sunDistance = 90, q.pageSize = 1024;
        // The whole street with a surface shader of the game that changes nothing. It must look the same.
        for (auto& material : scene.materials)
            material.shader = s("own") ? 0 : -1;
        if (s("own"))
            q.shaders = {"plain"};
        pipeline = std::make_unique<gpu::Pipeline>(scene, gpu::Config{.width = width, .height = height, .shaderDirectory = shaders, .canvas = "#view", .debug = debug, .softwareAdapter = software, .repeatable = true}, q);
        made = wanted;
    }

    static vec3 toward(float height, float azimuth) {
        const float up = glm::radians(height), around = glm::radians(azimuth);
        return {std::cos(up) * std::sin(around), std::sin(up), -std::cos(up) * std::cos(around)};
    }

    // One frame. `k` counts those of the shot. Settings with `-step` move by that much each frame.
    void draw(const Settings& s, int k) {
        prepare(s);
        for (std::size_t i = 0; i < wettings.size(); ++i)
            scene.materials[i].wetting = s("unstated") ? render::Wetting::automatic : wettings[i];
        const auto now = [&](const char* name, float otherwise = 0) { return s(name, otherwise) + float(k) * s((std::string(name) + "-step").c_str()); };
        const float step = s("step", 1 / 60.f);
        gpu::Lighting l;
        l.ambient = vec3(s("ambient"));
        l.clear = {0, 0, 0, 1};
        l.exposure = std::exp2(now("ev", -1.5f));
        l.direction = toward(40, 30);
        l.radiance = vec3(s("nosky") ? s("sunlight", 4) : 0);
        gpu::Effects e;
        e.indirect = e.bounceRadius = 0;
        e.extent = 60;
        e.continuousLighting = true;
        auto& sky = e.openSky;
        if (!s("nosky")) {
            sky.tier = render::SkyTier(int(s("tier", 2)));
            sky.sun = toward(now("sun", 35), now("azimuth", 40));
            sky.moon = toward(now("moon", -30), now("moon-azimuth", 200));
            sky.sunlight = s("sunlight", 4);
            sky.air.visibility = now("clear", sky.air.visibility);
            sky.clouds.cover = s("clouds");
        }
        e.environmentScale = s("env", 1);
        e.weather = {.temperature = s("temperature", 12), .humidity = .9f, .visibility = now("visibility"), .fog = now("mist"), .fogTop = s("mist-top", 3),
                     .fogFalloff = s("mist-falloff", 1), .dust = now("dust"), .precipitation = now("rain"), .snowFraction = s("snow", -1),
                     .wind = vec2(s("wind"), s("wind-z")), .gustiness = s("gusts", .17f), .seconds = double(s("time", 20)) + double(k) * step};
        e.groundWater = {.wetness = now("wet"), .puddles = now("puddles"), .snowWater = now("cover"), .dustCover = now("dusty")};
        if (s("closed", 1) != 0 && s("nosky") == 0)
            sky = render::weatherSky(sky, e.weather, e.groundWater);
        auto& deck = sky.clouds;
        deck.thickness = s("cloud-depth", deck.thickness), deck.density = s("cloud-density", deck.density), deck.height = s("cloud-base", deck.height);
        deck.heaps = s("heaps", deck.heaps), deck.rain = s("cloud-rain", deck.rain), deck.snow = s("cloud-snow", deck.snow), deck.ragged = s("ragged", deck.ragged);
        if (s("storm")) { // `flash=.06 flash-number=2` stops the time so many seconds after that lightning began.
            sky.clouds.storms[0] = {.x = s("storm-x"), .z = s("storm-z"), .radius = s("storm"), .rain = s("storm-rain", 40), .flashes = s("flashes")};
            sky.lightning.bolts = s("bolts", 1), sky.lightning.crawlers = 0, sky.lightning.ground = s("flash-ground", 1), sky.lightning.strength = s("strength", 1);
            if (const auto all = render::flashes(render::skyStorm(sky, 0), 0, 3600); !all.empty())
                sky.time = all[std::min(all.size() - 1, std::size_t(s("flash-number")))].start + double(now("flash"));
        }
        e.weatherLook = {.brightness = s("bright", 1), .veil = s("veil", 2), .shutter = s("shutter", .02f), .detail = s("detail", 1), .splashes = s("splashes", 1) != 0};
        if (s("noweather"))
            e.weather = {}, e.groundWater = {}, e.weatherLook = {};
        if (s("fog"))
            e.fog.extinction = s("fog-density", 0), e.fog.distance = s("fog-distance", 80);
        if (s("ao", 1))
            e.ambientOcclusion.enabled = true;
        if (s("mirrors", 1))
            e.reflections = 1, e.screenReflections.maxThickness = s("thick", gpu::ScreenReflections{}.maxThickness), e.screenReflections.quality = gpu::ReflectionQuality(int(s("mirror-quality", 1)));
        if (s("auto"))
            e.exposure = {.mode = gpu::ExposureMode::automatic, .compensation = s("compensation", render::weather::snowExposure(e.groundWater)), .seconds = step};
        e.finish.bloom = s("bloom", .15f);
        if (s("bloom", .15f) > 0)
            e.finish.bloomFilter = gpu::BloomFilter::pyramid;
        e.finish.debug = int(s("debug"));
        if (s.has("channel")) // The light itself, a number in the bytes of each pixel.
            e.measurement = gpu::Measurement::exposed, e.channel = unsigned(s("channel"));
        const float night = s("lamps");
        auto shining = lamps;
        for (auto& lamp : shining)
            lamp.intensity *= night;
        // The platform can be as tall as a car and drive with two lights in front, toward positive Z.
        const vec3 platform(now("lift-x", 40), now("lift-y", 3.2f), now("lift-z", -3));
        const float tall = s("lift-tall", .12f), beams = s("beams");
        if (beams > 0)
            for (const float side : {-1.f, 1.f})
                shining.push_back({.position = platform + vec3(side * .7f, 0, 1.6f), .range = 40, .intensity = vec3(1, .93f, .82f) * beams, .radius = .08f,
                                   .direction = glm::normalize(vec3(0, -.09f, 1)), .outer = .45f, .inner = .1f});
        pipeline->setLights(night + beams > 0 ? std::span<const render::lights::Light>(shining) : std::span<const render::lights::Light>{});
        const vec3 eye(now("x", -1.2f), now("y", 1.65f), now("z", 8));
        render::Perspective camera{eye, toward(now("pitch", -2), now("yaw")), glm::radians(s("fov", 55)), float(width) / float(height), .1f, s("far", 1e4f)};
        const render::ViewInput view{.camera = camera, .width = width, .height = height, .time = float(k) * step,
                                     .sampling = s("temporal", 1) != 0 ? render::Sampling::temporal : render::Sampling::single, .cut = k == 0};
        // Something that moves on its own, high above the street, so that its shelter would show.
        struct Moves : render::ScenePolicy {
            unsigned id = 0, card = 0, hidden = 0;
            glm::mat4 place{1};
            void configure(unsigned draw, const render::Material&, render::DrawStyle& style) const { style.weathers = draw != card, style.visible = draw != hidden; }
            const glm::mat4& world(const render::Scene& from, unsigned draw) const { return draw == id ? place : render::ScenePolicy::world(from, draw); }
        } moves;
        moves.id = lift, moves.card = card, moves.hidden = s("railing") ? UINT32_MAX : railing;
        moves.place = glm::scale(glm::translate(glm::mat4(1), platform), vec3(3, tall, 3));
        pipeline->draw(view, l, e, moves);
        const auto& state = pipeline->weatherState();
        std::ostringstream text;
        text << R"({"drops":)" << state.drops << R"(,"sheltered":)" << (state.sheltered ? "true" : "false") << R"(,"rain":)" << state.numbers.rain << R"(,"snow":)"
             << state.numbers.snow << R"(,"visibility":)" << state.numbers.visibility << R"(,"bytes":)" << state.bytes << R"(,"reason":")" << state.reason << R"(","sky":")" << pipeline->openSkyState().reason << (pipeline->openSkyState().cloudsComing ? " coming" : "") << "\"}";
        said = text.str();
    }
};
} // namespace

#ifdef __EMSCRIPTEN__
namespace {
std::unique_ptr<Check> check;
} // namespace
extern "C" {
// 1 when the frame was drawn. What went wrong is in weatherSaid().
EMSCRIPTEN_KEEPALIVE int drawWeather(const char* settings, int frame) {
    try {
        if (!check)
            check = std::make_unique<Check>("/shaders", false);
        check->draw(Settings(settings), frame);
        return 1;
    } catch (const std::exception& e) {
        if (check)
            check->said = e.what();
        std::cerr << e.what() << '\n';
        return 0;
    }
}
EMSCRIPTEN_KEEPALIVE const char* weatherSaid() { return check ? check->said.c_str() : ""; }
}
int main() {}
#else
int main(int argc, char** argv) try {
    std::vector<std::string> args(argv + 1, argv + argc);
    const bool debug = std::erase(args, "--debug") > 0, software = std::erase(args, "--software") > 0;
    if (args.size() != 2)
        throw std::runtime_error("Usage: kit-check-weather <new folder> <file of shots> [--debug] [--software]");
    const fs::path out(args[0]);
    if (!fs::create_directories(out))
        throw std::runtime_error("Choose a fresh folder");
    Check check(fs::absolute(argv[0]).parent_path() / "shaders", debug, software);
    std::ifstream file(args[1]);
    std::ofstream states(out / "states.txt");
    for (std::string line; std::getline(file, line);) {
        const auto bar = line.find('|');
        if (bar == std::string::npos)
            continue;
        auto name = line.substr(0, bar);
        name.erase(name.find_last_not_of(' ') + 1);
        const Settings settings(line.substr(bar + 1));
        const int frames = int(settings("frames", 24));
        do // What draws clouds is made in the background.
            check.draw(settings, 0);
        while (check.pipeline->openSkyState().cloudsComing);
        for (int k = 0; k < frames; ++k)
            check.draw(settings, k);
        check.pipeline->capture(out / (name + ".png"));
        states << name << ' ' << check.said << '\n';
    }
    std::cout << "weather " << check.pipeline->adapter() << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
#endif
