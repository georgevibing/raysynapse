// SPDX-License-Identifier: MIT
// The scene of Tidal Relay. Places the models of lagoon.pack, gives them their materials and
// lays out the pools that the rules fill. CPU only, so the tests can build the same scene
// without a GPU.
#pragma once

#include "manta.hpp"
#include "models.hpp"
#include "rules.hpp"
#include "wake.hpp"
#include "water.hpp"

#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>

#include <glm/ext/matrix_transform.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace tidal::art {
using namespace raysynapse::render;
using glm::mat4;
using glm::vec3;
using glm::vec4;

// The lighthouse stands on a ledge of its rock. Same numbers as author/lagoon.py.
inline constexpr float ledge = .42f, tower = 1.14f, lensHeight = ledge + tower * 2.905f;
inline constexpr float seabed = -.62f; // The ledge of the reefs where anemones open.
inline constexpr std::size_t moteCount = 420, fishCount = 40, steamCount = 48, guestCount = maxTow,
                             collarCount = maxBuoys + ventSites.size() + 1;
// Quality::shaders in the order that Material::shader uses.
enum Shader : int { lagoon, sheet, surge, puff, rope, collar, wake };
inline const std::vector<std::string> shaders{"lagoon", "water", "surge", "puff", "rope", "collar", "wake"};

// sRGB hex to the linear colours used by materials, vertices and tints.
inline vec3 rgb(std::uint32_t hex) {
    const auto channel = [&](unsigned shift) {
        const float v = float((hex >> shift) & 255u) / 255.f;
        return v <= .04045f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f);
    };
    return {channel(16), channel(8), channel(0)};
}
struct Palette {
    vec3 coral = rgb(0xFF6650), orange = rgb(0xFF9A36), cream = rgb(0xFFF0D2), turquoise = rgb(0x1FC9BD),
         deep = rgb(0x0B5866), pink = rgb(0xFF8DA6), yellow = rgb(0xFFD25A), violet = rgb(0x9A3CFF), amber = rgb(0xFF9A2A),
         foam = rgb(0xEAF6F4);
};
inline const Palette& palette() {
    static const Palette p;
    return p;
}

struct Dice {
    std::uint32_t state;
    float operator()(float low, float high) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return low + (high - low) * (float(state >> 8) * (1.f / 16777216.f));
    }
};

// Area-weighted normals shared by coincident positions, so displaced shapes
// stay smooth across UV seams and poles. Collapsed pole faces add nothing.
inline void smooth(Geometry& g) {
    using Key = std::tuple<int, int, int>;
    const auto key = [](vec3 p) {
        return Key{int(std::lround(p.x * 4096)), int(std::lround(p.y * 4096)), int(std::lround(p.z * 4096))};
    };
    std::map<Key, vec3> sums;
    for (std::size_t i = 0; i + 2 < g.indices.size(); i += 3) {
        const vec3 a = g.vertices[g.indices[i]].position, b = g.vertices[g.indices[i + 1]].position,
                   c = g.vertices[g.indices[i + 2]].position;
        const auto n = glm::cross(b - a, c - a) * 1000.f;
        for (const auto& p : {a, b, c})
            sums.try_emplace(key(p), vec3(0)).first->second += n;
    }
    for (auto& v : g.vertices) {
        const auto found = sums.find(key(v.position));
        const auto n = found == sums.end() ? vec3(0) : found->second;
        const float size = glm::length(n);
        v.normal = size > 1e-9f ? n / size : vec3(0, 1, 0);
    }
}
// Restores an orthonormal tangent after any normal edit.
inline void orthogonal(Geometry& g) {
    for (auto& v : g.vertices) {
        auto t = vec3(v.tangent) - v.normal * glm::dot(vec3(v.tangent), v.normal);
        if (!(glm::dot(t, t) > 1e-4f)) {
            const auto axis = std::abs(v.normal.x) < .8f ? vec3(1, 0, 0) : vec3(0, 0, 1);
            t = axis - v.normal * glm::dot(axis, v.normal);
        }
        v.tangent = vec4(glm::normalize(t), v.tangent.w < 0 ? -1.f : 1.f);
    }
}

inline mat4 at(vec3 p) {
    return glm::translate(mat4(1), p);
}
inline mat4 at(vec3 p, vec3 scale) {
    return glm::scale(at(p), scale);
}
inline mat4 turned(vec3 p, float angle, vec3 axis) {
    return glm::rotate(at(p), angle, axis);
}

// Profile points are (radius, height) from the top down on the outside. Walk
// up the inside first for an open cup.
template <class Tint>
Geometry lathe(const std::vector<glm::vec2>& profile, unsigned segments, Tint&& tint) {
    Geometry g;
    const auto rows = profile.size();
    for (std::size_t j = 0; j < rows; ++j)
        for (unsigned i = 0; i <= segments; ++i) {
            const float u = float(i) / float(segments), angle = 2 * pi * float(i % segments) / float(segments);
            const vec3 radial(std::cos(angle), 0, -std::sin(angle));
            g.vertices.push_back({radial * profile[j].x + vec3(0, profile[j].y, 0), vec3(0, 1, 0),
                                  {u, float(j) / float(rows - 1)},
                                  vec4(-std::sin(angle), 0, -std::cos(angle), -1),
                                  vec4(tint(profile[j].y), 1)});
        }
    const auto width = std::uint32_t(segments + 1);
    for (std::uint32_t j = 0; j + 1 < rows; ++j)
        for (std::uint32_t i = 0; i < segments; ++i) {
            const auto a = j * width + i, b = a + width;
            g.indices.insert(g.indices.end(), {a, b, b + 1, a, b + 1, a + 1});
        }
    smooth(g);
    orthogonal(g);
    return g;
}
// Appends a box-filtered mip chain to the RGBA8 base level.
inline void mipmap(Texture& t, bool normals = false) {
    std::size_t from = 0;
    auto w = t.width, h = t.height;
    while (w > 1 || h > 1) {
        const auto nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
        const auto next = t.bytes.size();
        t.bytes.resize(next + std::size_t(nw) * nh * 4);
        for (std::uint32_t y = 0; y < nh; ++y)
            for (std::uint32_t x = 0; x < nw; ++x) {
                vec4 sum(0);
                for (std::uint32_t k = 0; k < 4; ++k) {
                    const auto sx = std::min(w - 1, 2 * x + (k & 1)), sy = std::min(h - 1, 2 * y + (k >> 1));
                    const auto* p = &t.bytes[from + (std::size_t(sy) * w + sx) * 4];
                    sum += vec4(p[0], p[1], p[2], p[3]) * .25f;
                }
                if (normals) {
                    const auto n = glm::normalize(vec3(sum) / 127.5f - 1.f + vec3(0, 0, 1e-4f));
                    sum = vec4((n + 1.f) * 127.5f, sum.w);
                }
                auto* out = &t.bytes[next + (std::size_t(y) * nw + x) * 4];
                for (int c = 0; c < 4; ++c)
                    out[c] = std::uint8_t(std::clamp(sum[c] + .5f, 0.f, 255.f));
            }
        from = next;
        w = nw;
        h = nh;
        ++t.levels;
    }
}
template <class F> Texture paint(std::string name, unsigned size, Format format, F&& pixel, bool normals = false) {
    Texture t{std::move(name), size, size, 1, format, {}};
    t.bytes.resize(std::size_t(size) * size * 4);
    for (unsigned y = 0; y < size; ++y)
        for (unsigned x = 0; x < size; ++x) {
            const vec4 c = glm::clamp(pixel((float(x) + .5f) / float(size), (float(y) + .5f) / float(size)), 0.f, 1.f);
            for (int k = 0; k < 4; ++k)
                t.bytes[(std::size_t(y) * size + x) * 4 + std::size_t(k)] = std::uint8_t(c[k] * 255 + .5f);
        }
    mipmap(t, normals);
    return t;
}
// Distance to the shore and depth of the water, seen from above. The surface shader draws foam
// along the rock with it and the wave simulation takes its walls from it.
class Shore {
    static constexpr int width = 1200, height = 900;
    std::vector<float> ground = std::vector<float>(std::size_t(width) * height, -3.f);
    std::vector<float> away;

  public:
    static constexpr float reach = 1.6f;
    static constexpr vec2 extent{48, 36}; // Holds every shore rock. Same as in water.slang.
    void add(const Geometry& g, const mat4& m) {
        const vec2 scale = vec2(width, height) / extent;
        for (std::size_t i = 0; i + 2 < g.indices.size(); i += 3) {
            std::array<vec3, 3> p;
            for (std::size_t k = 0; k < 3; ++k) {
                const auto q = vec3(m * vec4(g.vertices[g.indices[i + k]].position, 1));
                p[k] = {(q.x + extent.x * .5f) * scale.x - .5f, (q.z + extent.y * .5f) * scale.y - .5f, q.y};
            }
            const float area = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (p[1].y - p[0].y);
            if (std::abs(area) < 1e-6f)
                continue;
            const int x0 = std::max(0, int(std::ceil(std::min({p[0].x, p[1].x, p[2].x})))),
                      x1 = std::min(width - 1, int(std::floor(std::max({p[0].x, p[1].x, p[2].x})))),
                      y0 = std::max(0, int(std::ceil(std::min({p[0].y, p[1].y, p[2].y})))),
                      y1 = std::min(height - 1, int(std::floor(std::max({p[0].y, p[1].y, p[2].y}))));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    const vec2 q{float(x), float(y)};
                    const float b = ((q.x - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (q.y - p[0].y)) / area,
                                c = ((p[1].x - p[0].x) * (q.y - p[0].y) - (q.x - p[0].x) * (p[1].y - p[0].y)) / area;
                    if (b < -1e-3f || c < -1e-3f || b + c > 1.002f)
                        continue;
                    auto& top = ground[std::size_t(y) * width + std::size_t(x)];
                    top = std::max(top, p[0].z + b * (p[1].z - p[0].z) + c * (p[2].z - p[0].z));
                }
        }
    }
    // Two sweeps carry the offset to the nearest rock through the grid.
    void finish() {
        const auto count = std::size_t(width) * height;
        std::vector<glm::ivec2> near(count, glm::ivec2(4000));
        for (std::size_t i = 0; i < count; ++i)
            if (ground[i] >= 0)
                near[i] = {0, 0};
        const auto look = [&](int x, int y, int dx, int dy) {
            const int a = x + dx, b = y + dy;
            if (a < 0 || b < 0 || a >= width || b >= height)
                return;
            const auto q = near[std::size_t(b) * width + std::size_t(a)] + glm::ivec2(dx, dy);
            auto& p = near[std::size_t(y) * width + std::size_t(x)];
            if (q.x * q.x + q.y * q.y < p.x * p.x + p.y * p.y)
                p = q;
        };
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x)
                for (const auto d : {glm::ivec2(-1, 0), glm::ivec2(-1, -1), glm::ivec2(0, -1), glm::ivec2(1, -1)})
                    look(x, y, d.x, d.y);
            for (int x = width - 1; x >= 0; --x)
                look(x, y, 1, 0);
        }
        for (int y = height - 1; y >= 0; --y) {
            for (int x = width - 1; x >= 0; --x)
                for (const auto d : {glm::ivec2(1, 0), glm::ivec2(1, 1), glm::ivec2(0, 1), glm::ivec2(-1, 1)})
                    look(x, y, d.x, d.y);
            for (int x = 0; x < width; ++x)
                look(x, y, -1, 0);
        }
        away.resize(count);
        for (std::size_t i = 0; i < count; ++i)
            away[i] = glm::length(vec2(near[i])) * extent.x / float(width);
    }
    [[nodiscard]] bool rock(vec2 p) const {
        const auto q = glm::ivec2((p / extent + .5f) * vec2(width, height));
        if (q.x < 0 || q.y < 0 || q.x >= width || q.y >= height)
            return false;
        return ground[std::size_t(q.y) * width + std::size_t(q.x)] >= 0;
    }
    // Height of the ground at p.
    [[nodiscard]] float floor(vec2 p) const {
        const auto q = glm::clamp(glm::ivec2((p / extent + .5f) * vec2(width, height)), glm::ivec2(0), glm::ivec2(width - 1, height - 1));
        return ground[std::size_t(q.y) * width + std::size_t(q.x)];
    }
    [[nodiscard]] Texture map() const {
        Texture t{"Shore", std::uint32_t(width), std::uint32_t(height), 1, Format::srgb8, {}};
        t.bytes.resize(ground.size() * 4);
        // The surface samples this map as colour, so store what decodes to the linear value.
        const auto code = [](float v) {
            v = std::clamp(v, 0.f, 1.f);
            return std::uint8_t((v <= .0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - .055f) * 255 + .5f);
        };
        for (std::size_t i = 0; i < ground.size(); ++i) {
            t.bytes[4 * i] = code(away[i] / reach);
            t.bytes[4 * i + 1] = code(-ground[i] / 3.f);
            t.bytes[4 * i + 2] = 0;
            t.bytes[4 * i + 3] = 255;
        }
        mipmap(t);
        return t;
    }
};

// One alpha stencil for both marks. The first square is a tapered, bowed
// brushstroke, the second is a slightly pinched teardrop and two satellites.
// The unpainted wing samples a solid white strip. Transparent gutters keep
// it out of both ends of the stencils under wrapping and minification.
// Integrate four samples per texel before the mip chain. Colour is on the mesh.
inline Texture mantaStencil() {
    return paint("Manta markings", 128, Format::srgb8, [](float u, float v) {
        if (v >= .5f)
            return vec4(1, 1, 1, std::abs(v - .75f) < .125f ? 1.f : 0.f);
        auto coverage = [&](float x, float y) {
            if (u < .5f) {
                const float along = x / .91f;
                const float across = (y - .18f + .56f * along * along) / (.53f - .22f * along);
                return along * along + across * across < 1;
            }
            const float across = (y - .08f * x) / (.62f - .19f * x);
            return x * x + across * across < .55f ||
                   glm::length(glm::vec2(x - .74f, y + .42f)) < .12f ||
                   glm::length(glm::vec2(x - .44f, y + .68f)) < .085f;
        };
        float alpha = 0;
        for (const float dx : {-.0078125f, .0078125f})
            for (const float dy : {-.0078125f, .0078125f})
                if (coverage(4 * u - (u < .5f ? 1.f : 3.f) + dx, 4 * v - 1 + dy))
                    alpha += .25f;
        return vec4(1, 1, 1, alpha);
    });
}

inline Geometry mantaWing(float side) {
    return models().model(side > 0 ? "Manta wing right" : "Manta wing left").shape;
}
inline MantaWings flexWings() {
    const auto& c = palette();
    return MantaWings(mantaWing(-1), mantaWing(1), c.cream, c.orange);
}

// Where the game finds things in the finished scene. A pool lists slot roots.
// Children follow their root directly in the order given beside each pool.
struct Scenery {
    Scene scene;
    unsigned lens = 0, dock = 0; // Nodes
    unsigned lensMaterial = 0, dockMaterial = 0, waterMaterial = 0, wakeMaterial = 0, puffMaterial = 0;
    unsigned floorDraw = 0;
    std::vector<unsigned> timed; // Materials whose parameters.x is the clock.
    std::array<unsigned, ventSites.size()> mines{}, mineEyes{}; // Group node and material of each mine
    std::vector<std::uint32_t> tug;            // body, key, lamp
    std::vector<std::uint32_t> buoys, guests;  // body, lamp
    std::vector<std::uint32_t> mantas;         // body, left wing, right wing, eyes
    std::vector<std::uint32_t> pulses, ropes, motes, fish, steam, collars;
    std::optional<MantaWings> wings;
    std::optional<Water> water;
    Wake trail;
    std::uint32_t firstDraw{}, firstVertex{};
};

inline Scenery build(bool flex = false) {
    const auto& c = palette();
    const auto& source = models();
    Scenery out;
    MeshBuilder b;
    b.reserve(2048, 2048);

    std::map<std::string, MeshBuilder::TextureId> held;
    const auto map = [&](const char* name) {
        const auto found = held.find(name);
        return found != held.end() ? found->second : held.emplace(name, b.texture(source.texture(name))).first->second;
    };
    const auto look = [&](Material m, MeshBuilder::Maps maps = {}, float light = 0, float sway = 0, float wet = 0) {
        m.shader = lagoon;
        m.parameters = {0, light, sway, wet};
        m.displacement = .1f + sway;
        const auto id = b.material(std::move(m), maps);
        out.timed.push_back(id.index());
        return id;
    };
    const auto lit = [&](std::string name, vec3 tint, float power) {
        return look({.name = std::move(name), .base = vec4(tint * .5f, 1), .emissive = tint * power, .roughness = .25f});
    };
    std::map<std::string, MeshBuilder::MaterialId> finish;
    const auto add = [&](const char* name, MeshBuilder::MaterialId id) { finish.emplace(name, id); };
    add("Paint", look({.name = "Paint", .coat = .35f},
                      {.albedo = map("paint"), .normal = map("paint_normal"), .orm = map("paint_data")}));
    add("Brass", look({.name = "Brass", .roughness = .62f, .metallic = 1, .normalScale = .5f}, {.normal = map("paint_normal")}));
    add("Rubber", look({.name = "Rubber", .roughness = .62f, .normalScale = .5f}, {.normal = map("paint_normal")}));
    add("Deck", look({.name = "Deck", .roughness = .68f}, {.albedo = map("deck"), .normal = map("deck_normal")}));
    add("Rope", look({.name = "Rope", .roughness = .92f}, {.albedo = map("rope"), .normal = map("rope_normal")}));
    add("Gloss", look({.name = "Glass", .roughness = .08f}));
    add("Rock", look({.name = "Limestone", .normalScale = 1.25f},
                     {.albedo = map("rock"), .normal = map("rock_normal"), .orm = map("rock_data")}, 1, 0, 1));
    add("Coral", look({.name = "Coral", .roughness = .55f}, {.albedo = map("coral"), .normal = map("coral_normal")}));
    add("Leaf", look({.name = "Sea grass", .roughness = .5f, .doubleSided = true}, {}, 0, .05f));
    add("Skin", look({.name = "Skin", .roughness = .34f, .doubleSided = true}));
    add("Sand", look({.name = "Sand", .normalScale = .8f},
                     {.albedo = map("sand"), .normal = map("sand_normal"), .orm = map("sand_data")}, 1));
    add("Buoy lamp", lit("Buoy lamp", vec3(1, .50f, .10f), 3.4f));
    const auto lensGlass = lit("Relay lens", c.yellow, 1.7f);
    out.lensMaterial = lensGlass.index();

    struct Part {
        MeshBuilder::GeometryId shape;
        std::vector<MeshBuilder::MaterialId> looks;
    };
    const auto part = [&](Model m, std::optional<MeshBuilder::MaterialId> lamp = {}) {
        std::vector<MeshBuilder::MaterialId> looks;
        for (const auto& name : m.finishes)
            looks.push_back(name == "Lamp" && lamp ? *lamp : finish.at(name == "Lamp" ? "Buoy lamp" : name));
        return Part{b.geometry(std::move(m.shape), m.sections), std::move(looks)};
    };
    const auto put = [&](const Part& p, const mat4& m, std::optional<MeshBuilder::NodeId> parent = {}, std::string name = {}) {
        return b.mesh(p.shape, p.looks, m, parent, std::move(name));
    };

    // Rock that stands in the water also shapes the shore.
    Shore shore;
    const auto stand = [&](const Model& m, const mat4& place) { shore.add(m.shape, place); };
    {
        auto sand = source.model("Seabed");
        stand(sand, mat4(1));
        put(part(std::move(sand)), mat4(1), {}, "Seabed");
    }
    for (std::size_t i = 0; i < reefs.size(); ++i) {
        const auto name = "Island " + std::to_string(i);
        auto m = source.model(name);
        const auto place = at({reefs[i].at.x, 0, reefs[i].at.y});
        stand(m, place);
        put(part(std::move(m)), place, {}, name);
    }
    // A rocky shore outside the playable rectangle. Every rock keeps its foot off the arena, but
    // sizes, heights and gaps differ, so the line breaks and water runs in between.
    std::vector<Model> rocks;
    std::vector<Part> cliffs;
    for (int i = 0; i < 4; ++i) {
        rocks.push_back(source.model("Shore " + std::to_string(i)));
        cliffs.push_back(part(rocks.back()));
    }
    constexpr std::array girth{1.55f, 2.05f, 2.35f, 1.75f}, rise{.62f, 1.25f, .85f, 1.6f};
    Dice dice{4242};
    std::size_t last = 0;
    // p lies on the rim of the arena, out points away from it. Returns how much rim the rock takes.
    const auto frame = [&](vec2 p, vec2 out2, bool small) {
        // Keep the seed reproducible across C++ argument evaluation orders.
        const auto step = std::size_t(dice(1, 3.99f));
        const float scale = small ? dice(.34f, .55f) : dice(.78f, 1.22f), angle = dice(0, 2 * pi);
        const float back = small ? dice(.1f, 1.5f) : dice(-.1f, 1.f), sink = dice(-.22f, .03f);
        last = (last + step) % 4;
        const float foot = girth[last] * scale;
        // Rock below the camera hides water behind it, so tall ones stand further out.
        const auto q = p + out2 * (foot * 1.06f + back + (out2.y > 0 ? .55f * rise[last] * scale : 0.f));
        const auto m = glm::scale(turned({q.x, sink, q.y}, angle, {0, 1, 0}), vec3(scale));
        stand(rocks[last], m);
        put(cliffs[last], m, {}, "Shore rock");
        return foot;
    };
    const auto side = [&](vec2 from, vec2 along, vec2 out2, float length) {
        for (float x = 0; x < length;) {
            const bool inlet = dice(0, 1) < .30f;
            if (inlet) {
                const float gap = dice(1.1f, 2.1f), at2 = dice(.3f, .7f);
                frame(from + along * (x + gap * at2), out2, true);
                x += gap;
            } else {
                const float lead = 1.45f;
                const float foot = frame(from + along * (x + lead), out2, false);
                x += foot * dice(1.6f, 2.05f);
            }
        }
    };
    side({-19.5f, -arena.y}, {1, 0}, {0, -1}, 39);
    side({-19.5f, arena.y}, {1, 0}, {0, 1}, 39);
    side({-arena.x, -7.5f}, {0, 1}, {-1, 0}, 14.5f);
    side({arena.x, -7.5f}, {0, 1}, {1, 0}, 14.5f);
    {
        const std::array stones{part(source.model("Boulder 0")), part(source.model("Boulder 1"))};
        for (std::size_t i = 0; i < 46; ++i) {
            const float x = dice(-17, 17), z = dice(-9.5f, 9.5f), size = dice(.5f, 1.7f), turn = dice(0, 2 * pi);
            const auto& r = reefs[i % reefs.size()];
            const float angle = dice(0, 2 * pi), away = r.radius * dice(1.25f, 1.9f);
            const vec2 p = i % 2 ? vec2(x, z) : r.at + vec2(std::cos(angle), std::sin(angle)) * away;
            put(stones[i / 2 % 2], glm::scale(turned({p.x, std::min(shore.floor(p) + .12f * size, -.45f * size), p.y}, turn, {0, 1, 0}), vec3(size)), {}, "Boulder");
        }
    }

    put(part(source.model("Lighthouse")), at({0, ledge, 0}, vec3(tower)), {}, "Lighthouse");
    out.lens = put(part(source.model("Lens"), lensGlass), at({0, lensHeight, 0}, vec3(tower)), {}, "Relay lens").index();

    const auto pattern = MeshBuilder::Maps{.orm = map("water_data")};
    const auto band = [&](const char* name, vec3 tint, float alpha, vec3 glow, vec4 parameters) {
        const auto id = b.material({.name = name, .base = vec4(tint, alpha), .emissive = glow, .blend = true, .doubleSided = true,
                                    .shader = surge, .parameters = parameters, .displacement = 1},
                                   pattern);
        out.timed.push_back(id.index());
        return id;
    };
    Geometry flat; // A band of radius 1 that the shader widens.
    constexpr unsigned around = 128, across = 8;
    for (unsigned j = 0; j <= across; ++j)
        for (unsigned i = 0; i <= around; ++i) {
            const float a = 2 * pi * float(i % around) / float(around);
            flat.vertices.push_back({{std::cos(a), 0, std::sin(a)}, {0, 1, 0}, {float(i) / around * 24, float(j) / across}, {1, 0, 0, -1}, vec4(1)});
        }
    for (unsigned j = 0; j < across; ++j)
        for (unsigned i = 0; i < around; ++i) {
            const auto p = j * (around + 1) + i, q = p + around + 1;
            flat.indices.insert(flat.indices.end(), {p, q, q + 1, p, q + 1, p + 1});
        }
    const auto ring = b.geometry(std::move(flat));
    const auto harbour = band("Harbour light", c.yellow, .5f, vec3(1, .80f, .42f), {0, .5f, 0, 0});
    out.dockMaterial = harbour.index();
    out.dock = b.mesh(ring, harbour, at({0, .03f, 0}, vec3(dockRadius)), {}, "Harbour").index();

    const auto mineBody = part(source.model("Mine"));
    for (std::size_t i = 0; i < ventSites.size(); ++i) {
        const auto root = b.group(at({ventSites[i].x, 0, ventSites[i].y}), {}, "Mine " + std::to_string(i));
        out.mines[i] = root.index();
        put(mineBody, mat4(1), root, "Mine body");
        const auto eye = lit("Mine eye " + std::to_string(i), c.violet, 1);
        out.mineEyes[i] = eye.index();
        put(part(source.model("Mine eye"), eye), at({0, .56f, 0}), root, "Mine eye");
    }

    const auto headlight = lit("Tug lamp", c.yellow, 3.5f);
    auto root = b.group(mat4(1), {}, "Tug");
    out.tug.push_back(root.index());
    put(part(source.model("Tug"), headlight), mat4(1), root, "Tug body");
    put(part(source.model("Tug key")), mat4(1), root, "Tug key");

    const auto buoyBody = part(source.model("Buoy")), buoyLamp = part(source.model("Buoy lamp"));
    const auto buoy = [&](std::vector<std::uint32_t>& pool, const char* name) {
        root = b.group(mat4(1), {}, name);
        pool.push_back(root.index());
        put(buoyBody, mat4(1), root);
        put(buoyLamp, mat4(1), root);
    };
    for (std::size_t i = 0; i < maxBuoys; ++i)
        buoy(out.buoys, "Buoy");
    for (std::size_t i = 0; i < guestCount; ++i)
        buoy(out.guests, "Delivered buoy");

    const auto mantaBody = part(source.model("Manta body"));
    const auto eyes = part(source.model("Manta eyes"), lit("Manta eyes", c.yellow, 2.f));
    if (flex) {
        try {
            out.wings.emplace(flexWings());
        } catch (const std::invalid_argument&) {
            // A replacement wing can miss the projection. Keep the original
            // rigid geometry and expose the effective mode through the game.
        }
    }
    std::optional<Part> left, right;
    const auto skin = finish.at("Skin");
    auto patterned = skin;
    if (out.wings) {
        patterned = look({.name = "Skin with markings", .roughness = .34f, .cutoff = .45f}, {.albedo = b.texture(mantaStencil())});
    } else {
        left = part(source.model("Manta wing left"));
        right = part(source.model("Manta wing right"));
    }
    for (std::size_t i = 0; i < maxMantas; ++i) {
        root = b.group(mat4(1), {}, "Manta");
        out.mantas.push_back(root.index());
        put(mantaBody, mat4(1), root);
        if (out.wings) {
            // Preserve the node slots. The two wing draws go into the
            // deformation range after the remaining static art.
            b.group(mat4(1), root);
            b.group(mat4(1), root);
        } else {
            put(*left, mat4(1), root);
            put(*right, mat4(1), root);
        }
        put(eyes, mat4(1), root);
    }
    const auto wave = band("Shock wave", c.violet, .95f, c.violet * .9f, {0, .5f, .1f, 1});
    for (std::size_t i = 0; i < maxPulses; ++i)
        out.pulses.push_back(b.mesh(ring, wave, mat4(1), {}, "Pulse").index());

    Geometry cord; // Unit length along X. The shader lets it hang.
    constexpr unsigned links = 14, sides = 8;
    for (unsigned j = 0; j <= links; ++j)
        for (unsigned i = 0; i <= sides; ++i) {
            const float a = 2 * pi * float(i % sides) / float(sides);
            const vec3 n(0, std::cos(a), std::sin(a));
            cord.vertices.push_back({n * .052f + vec3(float(j) / links - .5f, 0, 0), n, {float(i) / sides, float(j) / links * 2.4f},
                                     {0, -std::sin(a), std::cos(a), 1}, vec4(rgb(0xC98A44), 1)});
        }
    for (unsigned j = 0; j < links; ++j)
        for (unsigned i = 0; i < sides; ++i) {
            const auto p = j * (sides + 1) + i, q = p + sides + 1;
            cord.indices.insert(cord.indices.end(), {p, p + 1, q + 1, p, q + 1, q});
        }
    const auto line = b.material({.name = "Tow rope", .roughness = .95f, .shader = rope, .displacement = 1},
                                 {.albedo = map("rope"), .normal = map("rope_normal")});
    const auto cable = b.geometry(std::move(cord));
    for (std::size_t i = 0; i < maxTow; ++i)
        out.ropes.push_back(b.mesh(cable, line, mat4(1), {}, "Tow rope").index());
    const auto fish = part(source.model("Fish"));
    for (std::size_t i = 0; i < fishCount; ++i)
        out.fish.push_back(put(fish, mat4(1), {}, "Fish").index());
    const auto drop = b.material({.name = "Drop", .base = vec4(1), .unlit = true});
    const auto speck = b.geometry(sphere(1, 8, 5));
    for (std::size_t i = 0; i < moteCount; ++i)
        out.motes.push_back(b.mesh(speck, drop, mat4(1), {}, "Drop").index());
    const auto cloud = b.material({.name = "Steam", .base = vec4(.96f, .97f, .97f, 1), .blend = true, .shader = puff}, pattern);
    out.puffMaterial = cloud.index();
    const auto bubble = b.geometry(sphere(1, 16, 10));
    for (std::size_t i = 0; i < steamCount; ++i)
        out.steam.push_back(b.mesh(bubble, cloud, mat4(1), {}, "Steam").index());

    // Shade, foam and ripples round everything that floats.
    Geometry square;
    for (const auto p : {vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, 1)})
        square.vertices.push_back({{p.x, 0, p.y}, {0, 1, 0}, p * .5f + .5f, {1, 0, 0, -1}, vec4(1)});
    square.indices = {0, 2, 1, 0, 3, 2};
    const auto lap = b.material({.name = "Waterline", .base = vec4(1), .blend = true, .doubleSided = true, .shader = collar,
                                 .parameters = {0, .5f, 1, 0}},
                                pattern);
    const auto patch = b.geometry(std::move(square));
    for (std::size_t i = 0; i < collarCount; ++i)
        out.collars.push_back(b.mesh(patch, lap, mat4(1), {}, "Waterline").index());

    shore.finish();
    out.water.emplace([&](vec2 p) { return shore.rock(p); });
    const auto surface = b.material({.name = "Water", .base = vec4(1), .roughness = .2f, .normalScale = 0, .blend = true,
                                     .doubleSided = true, .shader = sheet, .parameters = {0, 1, 1, 0}},
                                    {.albedo = b.texture(shore.map()), .normal = map("water_normal"), .orm = map("water_data")});
    out.waterMaterial = surface.index();
    const auto track = b.material({.name = "Wake", .base = vec4(1), .blend = true, .doubleSided = true, .shader = wake}, pattern);
    out.wakeMaterial = track.index();
    out.timed.push_back(track.index());
    out.timed.push_back(surface.index());

    out.scene = b.finish();
    while (out.scene.nodes[std::size_t(out.scene.draws.at(out.floorDraw).node)].name != "Seabed")
        ++out.floorDraw;
    if (out.wings) {
        out.firstDraw = static_cast<std::uint32_t>(out.scene.draws.size());
        out.firstVertex = static_cast<std::uint32_t>(out.scene.vertices.size());
        out.wings->appendTo(out.scene, out.mantas, skin.index(), patterned.index());
    }
    out.scene.instanceRuns = true; // Pool slots are adjacent copies of one mesh.
    return out;
}

// Appends the moving surface behind the wings, so one published range covers both.
inline void pour(Scenery& s) {
    auto& scene = s.scene;
    if (!s.wings) {
        s.firstDraw = std::uint32_t(scene.draws.size());
        s.firstVertex = std::uint32_t(scene.vertices.size());
    }
    const auto node = std::uint32_t(scene.nodes.size());
    scene.nodes.push_back({"Water", -1, mat4(1), mat4(1), true});
    const auto base = std::uint32_t(scene.vertices.size()), first = std::uint32_t(scene.indices.size());
    const auto sheet = s.water->vertices();
    scene.vertices.insert(scene.vertices.end(), sheet.begin(), sheet.end());
    for (const auto i : s.water->indices())
        scene.indices.push_back(base + i);
    // Transparent draws go from far to near by their bounds. The deep box puts the sheet first,
    // below the foam, the steam and the rings that lie on it.
    scene.draws.push_back({node, s.waterMaterial, first, std::uint32_t(s.water->indices().size()), {-90, -80, -80}, {90, 1, 80}});
    // The wake lies on the sheet and under everything else.
    const auto ribbon = s.trail.vertices();
    const auto after = std::uint32_t(scene.vertices.size()), start = std::uint32_t(scene.indices.size());
    scene.vertices.insert(scene.vertices.end(), ribbon.begin(), ribbon.end());
    for (const auto i : s.trail.indices())
        scene.indices.push_back(after + i);
    scene.draws.push_back({node, s.wakeMaterial, start, std::uint32_t(s.trail.indices().size()), {-90, -60, -80}, {90, 1, 80}});
}
} // namespace tidal::art
