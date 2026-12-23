// SPDX-License-Identifier: MIT
#pragma once
// The shape of an eye's cornea for MaterialLobes::corneaShape, read from the mesh. Runs on the CPU in
// well under a millisecond. See docs/eyes.md#fit-the-eye-to-your-mesh.
#include "scene.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <span>
#include <stdexcept>
#include <vector>

namespace engine::render {
// Fits the part of the mesh whose texture coordinates lie in the iris (iris and irisCentre of `eye`)
// with a round dome. Returns how far it falls below its top at r radii: x r^2 + y r^4 + z r^6, in radii.
// Two eyes may share the material and the texture: the one with more vertices counts.
// Throws std::invalid_argument where that part is no round dome, or the texture does not show it from
// the front: the iris would then not stay in place behind the cornea.
[[nodiscard]] inline glm::vec3 corneaShape(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices,
                                           const MaterialLobes& eye) {
    if (indices.size() % 3)
        throw std::invalid_argument("corneaShape: expected three indices for each triangle");
    if (!(eye.iris > 0))
        throw std::invalid_argument("corneaShape: set MaterialLobes::iris to the radius of the iris in the texture");
    // Points in the iris that triangles join, wherever a mesh splits its vertices.
    std::map<std::array<float, 3>, std::size_t> places;
    std::vector<const Vertex*> points;
    std::vector<std::size_t> joined;
    const auto root = [&](std::size_t i) {
        while (joined[i] != i)
            i = joined[i] = joined[joined[i]];
        return i;
    };
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        std::array<std::size_t, 3> corner{};
        std::size_t found = 0;
        for (std::size_t k = 0; k < 3; ++k) {
            if (indices[i + k] >= vertices.size())
                throw std::invalid_argument("corneaShape: an index lies outside the vertices");
            const auto& v = vertices[indices[i + k]];
            if (!(glm::distance(v.uv, eye.irisCentre) <= eye.iris))
                continue;
            const auto [place, added] = places.try_emplace({v.position.x, v.position.y, v.position.z}, points.size());
            if (added) {
                joined.push_back(points.size());
                points.push_back(&v);
            }
            corner[found++] = place->second;
        }
        for (std::size_t k = 1; k < found; ++k)
            joined[root(corner[k])] = root(corner[0]);
    }
    std::vector<std::size_t> count(points.size());
    for (std::size_t i = 0; i < points.size(); ++i)
        ++count[root(i)];
    const auto largest = std::size_t(std::max_element(count.begin(), count.end()) - count.begin());
    std::vector<const Vertex*> inside;
    for (std::size_t i = 0; i < points.size(); ++i)
        if (root(i) == largest)
            inside.push_back(points[i]);
    if (inside.size() < 12)
        throw std::invalid_argument("corneaShape: the mesh has fewer than 12 vertices in the iris. Check iris and irisCentre");
    glm::dvec3 middle(0);
    for (const auto* v : inside)
        middle += glm::dvec3(v->position) / double(inside.size());
    // Position = a + b x + c y + d r^2 + e r^4 + f r^6 by least squares. The first three span the plane
    // of the iris and the rest is the dome above it. Fewer terms where the mesh cannot hold them all.
    for (std::size_t terms = 6; terms >= 4; --terms) {
        const auto basis = [&](const Vertex& v) {
            const auto p = (glm::dvec2(v.uv) - glm::dvec2(eye.irisCentre)) / double(eye.iris);
            const double r = glm::dot(p, p);
            return std::array<double, 6>{1, p.x, p.y, r, r * r, r * r * r};
        };
        std::array<std::array<double, 9>, 6> m{};
        for (const auto* v : inside) {
            const auto b = basis(*v);
            const auto at = glm::dvec3(v->position) - middle;
            for (std::size_t i = 0; i < terms; ++i) {
                for (std::size_t j = 0; j < terms; ++j)
                    m[i][j] += b[i] * b[j];
                for (int c = 0; c < 3; ++c)
                    m[i][6 + std::size_t(c)] += b[i] * at[c];
            }
        }
        bool solved = true;
        for (std::size_t i = 0; i < terms; ++i) { // Gauss and Jordan, on a symmetric matrix.
            const double pivot = m[i][i];
            solved = solved && pivot > 1e-9 * double(inside.size());
            if (!solved)
                break;
            for (auto& x : m[i])
                x /= pivot;
            for (std::size_t k = 0; k < terms; ++k)
                if (const double by = m[k][i]; k != i && by != 0)
                    for (std::size_t j = 0; j < 9; ++j)
                        m[k][j] -= by * m[i][j];
        }
        if (!solved)
            continue;
        const auto term = [&](std::size_t i) { return i < terms ? glm::dvec3(m[i][6], m[i][7], m[i][8]) : glm::dvec3(0); };
        const auto x = term(1), y = term(2);
        const double radius = .5 * (glm::length(x) + glm::length(y));
        auto out = glm::cross(x, y);
        // A stretched or a slanted texture shows an ellipse.
        if (!(radius > 0) || std::abs(glm::dot(x, y)) > .1 * radius * radius || std::abs(glm::length(x) - glm::length(y)) > .1 * radius)
            throw std::invalid_argument("corneaShape: the iris is not round in the texture. Check irisCentre and show the eye from the front");
        out = glm::normalize(out);
        if (glm::dot(out, term(3) + term(4) + term(5)) > 0)
            out = -out;
        const glm::dvec3 shape(-glm::dot(out, term(3)) / radius, -glm::dot(out, term(4)) / radius, -glm::dot(out, term(5)) / radius);
        if (terms > 4 && !(shape.x >= 0 && shape.x <= 1 && std::abs(shape.y) <= 1 && std::abs(shape.z) <= 1))
            continue;
        double off = 0;
        for (const auto* v : inside) {
            const auto b = basis(*v);
            auto d = middle - glm::dvec3(v->position);
            for (std::size_t i = 0; i < terms; ++i) // The dome that comes back rises straight up from the plane.
                d += b[i] * (i < 3 ? term(i) : out * glm::dot(out, term(i)));
            off += glm::dot(d, d);
        }
        if (std::sqrt(off / double(inside.size())) > .04 * radius || !(shape.x >= 0 && shape.x <= 1))
            break;
        return glm::vec3(shape);
    }
    throw std::invalid_argument("corneaShape: the mesh is not a round dome over the iris. Check iris and irisCentre");
}
} // namespace engine::render
