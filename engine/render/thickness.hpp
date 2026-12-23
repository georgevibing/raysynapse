// SPDX-License-Identifier: MIT
#pragma once
// How thick a body is below each point of its surface, for MaterialLobes::scatterMap: an ear glows
// when a lamp stands behind it and the cheek beside it does not. Runs on the CPU, needs texture
// coordinates that do not overlap, and takes about a second for a head at 256 texels a side. Bake
// while a level loads, or once in a tool. See docs/skin.md#let-light-through-the-ears.
#include "scene.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

namespace engine::render {
namespace thickness_detail {
// Triangles of one mesh, split at the middle of the longest side until few are left in a box.
class Tree {
  public:
    Tree(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices) {
        triangles.reserve(indices.size() / 3);
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
            const glm::vec3 a = vertices[indices[i]].position, b = vertices[indices[i + 1]].position, c = vertices[indices[i + 2]].position;
            if (glm::cross(b - a, c - a) != glm::vec3(0))
                triangles.push_back({a, b - a, c - a});
        }
        if (!triangles.empty())
            split(0, std::uint32_t(triangles.size()), 0);
    }
    // Distance to where the ray leaves a body, or `limit`. Faces that it enters do not count.
    [[nodiscard]] float leaves(glm::vec3 from, glm::vec3 way, float limit) const {
        if (nodes.empty())
            return limit;
        const glm::vec3 inverse = 1.f / glm::mix(way, glm::vec3(1e-20f), glm::lessThan(glm::abs(way), glm::vec3(1e-20f)));
        std::array<std::uint32_t, 64> stack;
        std::size_t left = 0;
        for (stack[left++] = 0; left;) {
            const auto& node = nodes[stack[--left]];
            const auto a = (node.lo - from) * inverse, b = (node.hi - from) * inverse;
            const auto in = glm::min(a, b), out = glm::max(a, b);
            if (std::max({in.x, in.y, in.z, 0.f}) > std::min({out.x, out.y, out.z, limit}))
                continue;
            if (!node.count) {
                stack[left++] = node.first;
                stack[left++] = node.first + 1;
                continue;
            }
            for (auto i = node.first; i < node.first + node.count; ++i) {
                const auto& t = triangles[i];
                const auto p = glm::cross(way, t.v);
                const float facing = glm::dot(t.u, p); // Below zero: the ray leaves through its back.
                if (!(facing < 0))
                    continue;
                const auto s = from - t.a;
                const float x = glm::dot(s, p) / facing;
                const auto q = glm::cross(s, t.u);
                const float y = glm::dot(way, q) / facing, distance = glm::dot(t.v, q) / facing;
                if (x >= 0 && y >= 0 && x + y <= 1 && distance >= 0 && distance < limit)
                    limit = distance;
            }
        }
        return limit;
    }

  private:
    struct Triangle {
        glm::vec3 a, u, v;
    };
    struct Node {
        glm::vec3 lo, hi;
        std::uint32_t first = 0, count = 0; // Triangles, or the first of two children when count is zero.
    };
    std::vector<Triangle> triangles;
    std::vector<Node> nodes = std::vector<Node>(1);

    void split(std::uint32_t first, std::uint32_t last, std::uint32_t at) {
        glm::vec3 lo(std::numeric_limits<float>::infinity()), hi(-lo);
        for (auto i = first; i < last; ++i)
            for (const auto& p : {triangles[i].a, triangles[i].a + triangles[i].u, triangles[i].a + triangles[i].v})
                lo = glm::min(lo, p), hi = glm::max(hi, p);
        nodes[at] = {lo, hi, first, last - first};
        if (last - first <= 4)
            return;
        const auto size = hi - lo;
        const int axis = size.x >= size.y && size.x >= size.z ? 0 : size.y >= size.z ? 1 : 2;
        const auto middle = first + (last - first) / 2;
        const auto centre = [&](const Triangle& t) { return t.a[axis] * 3 + t.u[axis] + t.v[axis]; };
        std::nth_element(triangles.begin() + first, triangles.begin() + middle, triangles.begin() + last,
                         [&](const auto& a, const auto& b) { return centre(a) < centre(b); });
        const auto child = std::uint32_t(nodes.size());
        nodes.resize(nodes.size() + 2);
        nodes[at].first = child;
        nodes[at].count = 0;
        split(first, middle, child);
        split(middle, last, child + 1);
    }
};
} // namespace thickness_detail

namespace thickness_detail {
// `scale` is how many units of the vertices one unit of a triangle's own mesh is, by index over three.
// Empty: all are one. The map holds what the shader scales again: thickness in the units of each mesh.
[[nodiscard]] inline Texture bake(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices,
                                  std::span<const float> scale, float most, unsigned size) {
    const auto check = [](bool good, const char* why) {
        if (!good)
            throw std::invalid_argument(why);
    };
    // Zero and infinity fail too.
    check(most > 0 && most <= 1000, "thicknessMap: `most` must be a length above 0, at most 1000 mesh units");
    check(size >= 4 && size <= 4096, "thicknessMap: `size` must be 4 to 4096 texels");
    check(!indices.empty() && indices.size() % 3 == 0 && std::ranges::all_of(indices, [&](auto i) { return i < vertices.size(); }),
          "thicknessMap: the triangles do not fit the vertices");
    const Tree body(vertices, indices);
    // Straight down, and two rings around it. Each counts how far below the surface it leaves.
    std::array<glm::vec3, 12> fan{glm::vec3(0, 0, 1)};
    for (std::size_t i = 1; i < fan.size(); ++i) {
        const bool inner = i <= 5;
        const float around = 6.2831853f * (inner ? float(i) / 5 : float(i) / 6 + .1f), lean = inner ? .35f : .7f;
        fan[i] = {std::sin(lean) * std::cos(around), std::sin(lean) * std::sin(around), std::cos(lean)};
    }
    const auto below = [&](glm::vec3 p, glm::vec3 n, float deep) {
        const auto side = glm::normalize(glm::cross(n, std::abs(n.x) < .7f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0)));
        const auto up = glm::cross(n, side);
        // Light leaves by the short ways, so they count for more: the harmonic mean.
        float sum = 0;
        for (const auto& d : fan)
            sum += 1 / std::clamp(body.leaves(p - n * (deep * 1e-3f), side * d.x + up * d.y - n * d.z, deep / d.z) * d.z, deep * 1e-3f, deep);
        return float(fan.size()) / sum;
    };
    std::vector<float> metres(std::size_t(size) * size, -1);
    for (std::size_t i = 0; i < indices.size(); i += 3) {
        const auto &a = vertices[indices[i]], &b = vertices[indices[i + 1]], &c = vertices[indices[i + 2]];
        // Near zero, where a texel is exact however far out the map repeats.
        const auto tile = glm::floor(glm::min(a.uv, glm::min(b.uv, c.uv)));
        const auto texels = [&](const Vertex& v) { return (v.uv - tile) * float(size) - .5f; };
        const glm::vec2 p = texels(a), q = texels(b), r = texels(c);
        const auto edge = [](glm::vec2 u, glm::vec2 v) { return u.x * v.y - u.y * v.x; };
        const float area = edge(q - p, r - p);
        const auto lo = glm::ceil(glm::min(p, glm::min(q, r))), hi = glm::floor(glm::max(p, glm::max(q, r)));
        const auto face = glm::cross(b.position - a.position, c.position - a.position);
        if (!(std::abs(area) > 1e-8f) || !(hi.x - lo.x <= float(size)) || !(hi.y - lo.y <= float(size)) || face == glm::vec3(0))
            continue; // No texel sees it, it repeats over the whole map, or it has no finite coordinates.
        const float unit = scale.empty() ? 1 : scale[i / 3];
        for (float y = lo.y; y <= hi.y; ++y)
            for (float x = lo.x; x <= hi.x; ++x) {
                const glm::vec2 at(x, y);
                const glm::vec3 w = glm::vec3(edge(q - at, r - at), edge(r - at, p - at), edge(p - at, q - at)) / area;
                if (std::min({w.x, w.y, w.z}) < -1e-5f)
                    continue;
                const auto wrap = [&](float v) { return std::size_t(v - std::floor(v / float(size)) * float(size)) % size; };
                auto& texel = metres[wrap(y) * size + wrap(x)];
                if (texel >= 0)
                    continue;
                auto n = a.normal * w.x + b.normal * w.y + c.normal * w.z;
                if (!(glm::dot(n, n) > 1e-12f) || glm::dot(n, face) <= 0)
                    n = face;
                texel = below(a.position * w.x + b.position * w.y + c.position * w.z, glm::normalize(n), most * unit) / unit;
            }
    }
    // Carry the values over the borders of the charts, where filtering reads them.
    for (int ring = 0; ring < 8; ++ring) {
        auto next = metres;
        for (unsigned y = 0; y < size; ++y)
            for (unsigned x = 0; x < size; ++x) {
                if (metres[std::size_t(y) * size + x] >= 0)
                    continue;
                float sum = 0, count = 0;
                for (int v = -1; v <= 1; ++v)
                    for (int u = -1; u <= 1; ++u) {
                        const float m = metres[std::size_t((y + size + unsigned(v)) % size) * size + (x + size + unsigned(u)) % size];
                        if (m >= 0)
                            sum += m, ++count;
                    }
                if (count > 0)
                    next[std::size_t(y) * size + x] = sum / count;
            }
        metres = std::move(next);
    }
    Texture out{"Thickness", size, size, 1, Format::rgba8, {}};
    out.bytes.reserve(metres.size() * 4);
    for (const float m : metres) {
        // Zero would mean that no light gets through at all.
        const auto green = m < 0 ? 255 : std::clamp(int(std::lround(m / most * 255)), 1, 255);
        for (const int byte : {255, green, 0, 255})
            out.bytes.push_back(std::uint8_t(byte));
    }
    return out;
}
} // namespace thickness_detail

// A linear texture for MaterialLobes::scatterMap. Red is white, so all of the surface scatters. Green is
// the thickness over `most`, in mesh units: set MaterialLobes::thickness to the same `most`. Twenty times
// the widest scatterDistance is a good one, since no light that shows gets through more. Triangles face
// outward, counterclockwise. Throws std::invalid_argument when the mesh or a number is unusable.
[[nodiscard]] inline Texture thicknessMap(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices, float most,
                                          unsigned size = 256) {
    return thickness_detail::bake(vertices, indices, {}, most, size);
}
// The same for one draw of a scene, in the units of its mesh.
[[nodiscard]] inline Texture thicknessMap(const Scene& scene, std::size_t draw, float most, unsigned size = 256) {
    const auto& d = scene.draws.at(draw);
    if (d.firstIndex > scene.indices.size() || d.indexCount > scene.indices.size() - d.firstIndex)
        throw std::invalid_argument("thicknessMap: the draw does not fit the scene");
    return thicknessMap(scene.vertices, std::span(scene.indices).subspan(d.firstIndex, d.indexCount), most, size);
}
} // namespace engine::render
