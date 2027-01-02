#pragma once
// Levels for the tests, made of boxes: a town with houses of three floors, ramps, narrow diagonals and rubble.
#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace raysynapse::navigation::test {
struct Level {
    std::vector<glm::vec3> points;
    std::vector<std::uint32_t> indices;
};
// The same on every platform, unlike those of the standard library.
inline float sine(float x) {
    constexpr float pi = 3.14159265f;
    x -= std::floor(x / (2 * pi) + .5f) * 2 * pi;
    if (x > pi / 2)
        x = pi - x;
    else if (x < -pi / 2)
        x = -pi - x;
    const float y = x * x;
    return x * (1 + y * (-1.f / 6 + y * (1.f / 120 + y * (-1.f / 5040 + y * (1.f / 362880)))));
}
inline float cosine(float x) { return sine(x + 1.57079633f); }
// Where a thing stands and how it is turned, about the vertical. The pitch comes first, about its own x.
struct Pose {
    glm::vec3 at{0};
    float yaw = 0;
    [[nodiscard]] glm::vec3 operator()(glm::vec3 p) const {
        const float c = cosine(yaw), s = sine(yaw);
        return at + glm::vec3(c * p.x + s * p.z, p.y, c * p.z - s * p.x);
    }
};
inline void box(Level& out, const Pose& pose, glm::vec3 low, glm::vec3 high, float pitch = 0) {
    const auto first = std::uint32_t(out.points.size());
    const auto middle = (low + high) * .5f;
    const float c = cosine(pitch), s = sine(pitch);
    for (unsigned i = 0; i < 8; ++i) {
        const glm::vec3 p{i & 1 ? high.x : low.x, i & 2 ? high.y : low.y, i & 4 ? high.z : low.z};
        const auto d = p - middle;
        out.points.push_back(pose(middle + glm::vec3(d.x, c * d.y - s * d.z, s * d.y + c * d.z)));
    }
    constexpr std::uint32_t faces[36]{2, 6, 7, 2, 7, 3, 0, 1, 5, 0, 5, 4, 0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5};
    for (const auto i : faces)
        out.indices.push_back(first + i);
}
// A ramp from z = 0 up along z. Its top starts at the ground.
inline void ramp(Level& out, const Pose& pose, float width, float length, float height) {
    const auto first = std::uint32_t(out.points.size());
    for (const glm::vec3 p : {glm::vec3(0, 0, 0), {width, 0, 0}, {0, height, length}, {width, height, length}, {0, 0, length}, {width, 0, length}})
        out.points.push_back(pose(p));
    for (const std::uint32_t i : {0, 2, 3, 0, 3, 1, 0, 4, 2, 1, 3, 5, 2, 4, 5, 2, 5, 3, 0, 1, 5, 0, 5, 4})
        out.indices.push_back(first + i);
}
inline void stairs(Level& out, const Pose& pose, float width, unsigned steps, float rise, float run) {
    for (unsigned i = 0; i < steps; ++i)
        box(out, pose, {0, float(i) * rise - .1f, float(i) * run}, {width, float(i + 1) * rise, float(i + 1) * run + .02f});
}
// 12 by 9 metres, three floors of 3.2 metres, a door in front and one at the back, and a wall with a door on each floor.
inline void house(Level& out, const Pose& pose) {
    constexpr float w = 12, d = 9, h = 3.2f, t = .3f;
    const auto wall = [&](glm::vec3 low, glm::vec3 high) { box(out, pose, low, high); };
    for (unsigned floor = 0; floor < 3; ++floor) {
        const float y = float(floor) * h;
        if (floor) { // A slab with a hole for the stairs, which lie along the left wall and change ends.
            const float from = floor == 1 ? 1.4f : 2.3f, to = from + 5.3f;
            wall({0, y - .2f, 0}, {w, y, from}), wall({0, y - .2f, to}, {w, y, d}), wall({1.7f, y - .2f, from}, {w, y, to});
        }
        if (floor < 2) {
            Pose up = pose;
            up.at = pose(floor ? glm::vec3(1.6f, y, 7.5f) : glm::vec3(.35f, y, 1.5f));
            up.yaw = pose.yaw + (floor ? 3.14159265f : 0);
            stairs(out, up, 1.25f, 16, .2f, .32f);
        }
        const bool open = floor == 0;
        wall({0, y, 0}, {t, y + h - .2f, d}), wall({w - t, y, 0}, {w, y + h - .2f, d});
        for (const float z : {0.f, d - t}) {
            const float door = open ? (z > 0 ? 8.5f : 4.f) : w;
            wall({t, y, z}, {door, y + h - .2f, z + t});
            if (open)
                wall({door + 1.2f, y, z}, {w - t, y + h - .2f, z + t}), wall({door, y + 2.2f, z}, {door + 1.2f, y + h - .2f, z + t});
        }
        wall({6, y, t}, {6.2f, y + h - .2f, 3.5f}), wall({6, y, 4.6f}, {6.2f, y + h - .2f, d - t});
        wall({8, y, 2}, {9.5f, y + .75f, 2.9f}); // A table.
    }
    wall({0, 3 * h - .2f, 0}, {w, 3 * h, d});
}
inline Level town(unsigned blocks, unsigned seed = 7) {
    Level out;
    std::mt19937 random(seed);
    const auto in = [&](float low, float high) { return low + (high - low) * float(random() % 10001) * 1e-4f; };
    const float size = 22, whole = size * float(blocks);
    for (unsigned z = 0; z < blocks; ++z) // The ground, with a gentle slope in each tile.
        for (unsigned x = 0; x < blocks; ++x) {
            const auto first = std::uint32_t(out.points.size());
            for (unsigned i = 0; i < 4; ++i) {
                const float px = float(x + (i & 1)) * size, pz = float(z + (i >> 1)) * size;
                out.points.push_back({px, .8f * sine(px * .02f) * cosine(pz * .017f), pz});
            }
            for (const std::uint32_t i : {0, 2, 3, 0, 3, 1})
                out.indices.push_back(first + i);
        }
    for (unsigned z = 0; z < blocks; ++z)
        for (unsigned x = 0; x < blocks; ++x) {
            const glm::vec3 corner{float(x) * size, 0, float(z) * size};
            const auto ground = [&](float px, float pz) { return .8f * sine(px * .02f) * cosine(pz * .017f); };
            switch ((x * 7 + z * 3 + seed) % 5) {
            default: {
                const float px = corner.x + 11, pz = corner.z + 11;
                Pose pose{{0, 0, 0}, in(-.8f, .8f)};
                pose.at = glm::vec3(px, ground(px, pz) + .1f, pz) - pose({6, 0, 4.5f});
                box(out, pose, {-1, -1.5f, -1}, {13, 0, 10}); // What it stands on, one step high.
                house(out, pose);
                break;
            }
            case 1: // Walls that leave narrow diagonals.
                for (unsigned i = 0; i < 9; ++i) {
                    const float px = corner.x + 3 + float(i % 3) * 7, pz = corner.z + 3 + float(i / 3) * 7;
                    box(out, {{px, ground(px, pz), pz}, .785f + in(-.2f, .2f)}, {-3.6f, -1, -.25f}, {3.6f, 2.5f, .25f});
                }
                break;
            case 2: // Rubble, on which one can partly climb.
                for (unsigned i = 0; i < 90; ++i) {
                    const float px = corner.x + in(1, size - 1), pz = corner.z + in(1, size - 1), s = in(.2f, 1.1f);
                    const float yaw = in(0, 3.1f), tall = in(.15f, .9f), lean = in(-.3f, .3f); // In this order with every compiler.
                    box(out, {{px, ground(px, pz) - .1f, pz}, yaw}, {-s, 0, -s * .7f}, {s, tall, s * .7f}, lean);
                }
                break;
            case 3: { // A deck with a ramp and stairs, and room to walk below.
                const float px = corner.x + 4, pz = corner.z + 6;
                const Pose pose{{px, ground(px, pz) - .05f, pz}, in(-.3f, .3f)};
                box(out, pose, {0, 2.6f, 6}, {14, 2.8f, 13});
                for (const float x0 : {.3f, 6.8f, 13.2f})
                    for (const float z0 : {6.4f, 12.2f})
                        box(out, pose, {x0, -1, z0}, {x0 + .5f, 2.6f, z0 + .5f});
                ramp(out, {pose({1, 0, 0}), pose.yaw}, 2, 6, 2.8f);
                stairs(out, {pose({10, 0, 1.5f}), pose.yaw}, 1.6f, 14, .2f, .32f);
                break;
            }
            }
        }
    const float edge = whole; // A wall around the edge.
    for (const Pose& side : {Pose{{0, 0, 0}, 0}, Pose{{edge, 0, edge}, 3.14159265f}, Pose{{0, 0, edge}, 1.57079633f}, Pose{{edge, 0, 0}, -1.57079633f}})
        box(out, side, {0, -2, 0}, {edge, 4, .4f});
    return out;
}
} // namespace raysynapse::navigation::test
