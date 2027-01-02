// SPDX-License-Identifier: MIT
// Mountains around a lake, with meadows and spruces, so that a sky has something to shine on. Made from noise.
#pragma once
#include <raysynapse/render/mesh.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

namespace land {
namespace render = raysynapse::render;
inline float corner(int x, int z) {
    auto h = unsigned(x) * 374761393u + unsigned(z) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xffffff) / float(0xffffff);
}
// From 0 to 1, smooth, one bump for each unit.
inline float noise(glm::vec2 p) {
    const auto c = glm::floor(p), f = p - c, s = f * f * f * (f * (f * 6.f - 15.f) + 10.f);
    const int x = int(c.x), z = int(c.y);
    return glm::mix(glm::mix(corner(x, z), corner(x + 1, z), s.x), glm::mix(corner(x, z + 1), corner(x + 1, z + 1), s.x), s.y);
}
inline float rough(glm::vec2 p, int octaves) {
    float sum = 0, part = .5f;
    for (int i = 0; i < octaves; ++i, part *= .5f, p = glm::vec2(p.x * 1.6f - p.y * 1.2f, p.x * 1.2f + p.y * 1.6f) + 17.3f)
        sum += part * noise(p);
    return sum;
}
// Sharp crests with smooth valleys between them.
inline float crests(glm::vec2 p, int octaves) {
    float sum = 0, part = .5f, before = 1;
    for (int i = 0; i < octaves; ++i, part *= .5f, p = glm::vec2(p.x * 1.6f - p.y * 1.2f, p.x * 1.2f + p.y * 1.6f) + 31.7f) {
        float r = 1 - std::abs(2 * noise(p) - 1);
        r *= r;
        sum += part * r * before;
        before = std::clamp(1.6f * r, 0.f, 1.f);
    }
    return sum;
}
// A direction in the surface, which every vertex needs.
inline glm::vec4 along(glm::vec3 n) { return glm::vec4(glm::normalize(glm::cross(std::abs(n.z) < .9f ? glm::vec3(0, 0, 1) : glm::vec3(1, 0, 0), n)), 1); }
constexpr float lake = -24; // World Y of the water.
// Metres above the place of the camera, which stands on a meadow by the shore and looks along -Z over the lake.
inline float raw(glm::vec2 p) {
    const glm::vec2 middle(200, -3300);
    const float away = glm::length((p - middle) / glm::vec2(1.f, 1.35f)), bay = 420 * (rough(p / 900.f, 4) - .5f);
    const float shore = glm::smoothstep(1500.f, 2500.f, away + bay), rise = glm::smoothstep(2600.f, 9500.f, away + 2 * bay);
    const float hills = 90 * rough(p / 700.f, 6) * glm::smoothstep(1700.f, 3200.f, away + bay);
    return -60 + 62 * shore + hills + rise * (250 + 2900 * crests(p / 6200.f + 3.1f, 9)) + 3.f * rough(p / 24.f, 4) * shore;
}
inline float height(glm::vec2 p) {
    static const float here = raw({0, 9});
    return raw(p) - here;
}
inline render::Vertex vertex(glm::vec2 p, float step) {
    const float h = height(p), e = std::max(.5f, .7f * step);
    const auto n = glm::normalize(glm::vec3(height(p - glm::vec2(e, 0)) - height(p + glm::vec2(e, 0)), 2 * e, height(p - glm::vec2(0, e)) - height(p + glm::vec2(0, e))));
    const float spots = rough(p / 60.f, 5), wide = rough(p / 800.f, 4);
    const glm::vec3 meadow = glm::mix(glm::vec3(.055f, .075f, .022f), glm::vec3(.12f, .115f, .045f), glm::smoothstep(.35f, .65f, spots));
    const glm::vec3 wood(.018f, .028f, .014f), rock = glm::mix(glm::vec3(.13f, .125f, .12f), glm::vec3(.26f, .25f, .235f), spots);
    glm::vec3 c = glm::mix(meadow, wood, glm::smoothstep(.42f, .55f, wide + .3f * (spots - .5f)) * glm::smoothstep(20.f, 60.f, h) * (1 - glm::smoothstep(700.f, 1000.f, h + 400 * (wide - .5f))));
    c = glm::mix(c, rock, std::max(glm::smoothstep(.80f, .62f, n.y), glm::smoothstep(650.f, 1050.f, h + 500 * (spots - .5f))));
    c = glm::mix(c, glm::vec3(.86f, .88f, .9f), glm::smoothstep(900.f, 1300.f, h + 700 * (wide - .5f)) * glm::smoothstep(.5f, .68f, n.y + .15f * (spots - .5f)));
    c = glm::mix(glm::vec3(.09f, .08f, .065f), c, glm::smoothstep(lake + .3f, lake + 2.5f, h)); // Gravel on the shore.
    return {{p.x, h, p.y}, n, {}, along(n), glm::vec4(c, 1)};
}
// A fan of ground around the camera, finer where it is near and where the mountains stand.
inline render::Geometry ground(int across = 1000) {
    std::vector<float> rings;
    for (float r = .6f; r < 90000; r += r < 2200 ? std::max(.25f, .022f * r) : r < 16000 ? 30.f + .004f * (r - 2200) : .03f * r)
        rings.push_back(r);
    render::Geometry g;
    const float open = glm::radians(170.f);
    for (const float r : rings)
        for (int i = 0; i <= across; ++i) {
            const float a = open * (float(i) / float(across) - .5f);
            g.vertices.push_back(vertex(glm::vec2(std::sin(a), -std::cos(a)) * r + glm::vec2(0, 9), r * open / float(across)));
        }
    const auto row = unsigned(across + 1);
    for (unsigned j = 0; j + 1 < rings.size(); ++j)
        for (unsigned i = 0; i < unsigned(across); ++i) {
            const unsigned a = j * row + i, b = a + 1, c = a + row, d = c + 1;
            g.indices.insert(g.indices.end(), {a, b, c, b, d, c});
        }
    return g;
}
// Spruces: three cones on one another, thick on the hills and none on the meadow in front.
inline render::Geometry spruces(int wanted = 5200) {
    render::Geometry g;
    for (int i = 0, set = 0; i < 60000 && set < wanted; ++i) {
        const float r = 40 * std::pow(75.f, corner(i, 1)), a = glm::radians(150.f) * (corner(i, 2) - .5f);
        const glm::vec2 p = glm::vec2(std::sin(a), -std::cos(a)) * r + glm::vec2(0, 9);
        const float h = height(p), wood = rough(p / 260.f, 4), side = std::abs(a);
        if (h < lake + 4 || wood + .4f * side < .60f)
            continue;
        ++set;
        const float tall = 9 + 13 * corner(i, 3), turn = 6.283f * corner(i, 4);
        const glm::vec3 c = glm::vec3(.020f, .032f, .016f) * (.7f + .7f * corner(i, 5));
        for (int k = 0; k < 4; ++k) {
            const float low = tall * (.08f + .21f * float(k)), top = std::min(tall, low + tall * .38f), wide = tall * (.17f - .036f * float(k));
            for (int s = 0; s < 7; ++s) {
                const auto at = [&](int q) { const float t = turn + 6.283f * float(q) / 7 + .4f * float(k); return glm::vec3(std::cos(t), 0, std::sin(t)); };
                const auto u = at(s), v = at(s + 1), n = glm::normalize(u + v + glm::vec3(0, .7f, 0));
                const glm::vec3 foot(p.x, h, p.y);
                for (const auto q : {foot + glm::vec3(0, top, 0), foot + v * wide + glm::vec3(0, low, 0), foot + u * wide + glm::vec3(0, low, 0)})
                    g.vertices.push_back({q, n, {}, along(n), glm::vec4(c, 1)});
            }
        }
    }
    return g;
}
} // namespace land
