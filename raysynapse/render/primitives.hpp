#pragma once

#include "geometry.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <span>
#include <stdexcept>

namespace raysynapse::render {
namespace primitive {
inline constexpr float pi = std::numbers::pi_v<float>, turn = 2 * pi;

inline void length(float size) {
    if (!(size >= 1e-6f && size <= 1e6f))
        throw std::invalid_argument("Primitive dimensions must be in [1e-6, 1e6]");
}

inline void count(unsigned value, unsigned minimum = 1) {
    if (value < minimum || value > 4096)
        throw std::invalid_argument("Primitive segment count outside supported range");
}

// All axes have already passed count(), so products fit in 32 bits on WebAssembly too.
inline Geometry allocate(std::size_t vertices, std::size_t triangles) {
    if (vertices > 1'048'576 || triangles > 2'097'152)
        throw std::invalid_argument("Primitive too large, reduce subdivisions");
    Geometry g;
    g.vertices.reserve(vertices);
    g.indices.reserve(3 * triangles);
    return g;
}

inline void vertex(Geometry& g, glm::vec3 p, glm::vec3 n, glm::vec2 uv, glm::vec3 t) {
    g.vertices.push_back({p, n, uv, {t, -1}, glm::vec4(1)});
}

inline void triangle(Geometry& g, unsigned a, unsigned b, unsigned c) {
    // Extreme aspect ratios can round different points or UVs to the same
    // float. Check the actual buffer values before emitting an indexed face.
    const auto& p = g.vertices[a];
    const auto& q = g.vertices[b];
    const auto& r = g.vertices[c];
    const auto normal = glm::cross(q.position - p.position, r.position - p.position);
    auto u = q.uv - p.uv, v = r.uv - p.uv;
    if (!(glm::dot(normal, p.normal + q.normal + r.normal) > 0 && u.x * v.y < u.y * v.x))
        throw std::invalid_argument(
            "Collapsed or inverted primitive face. Reduce subdivisions or adjust proportions");
    g.indices.push_back(a);
    g.indices.push_back(b);
    g.indices.push_back(c);
}

inline void grid(Geometry& g, unsigned start, unsigned width, unsigned height) {
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            unsigned a = start + y * (width + 1) + x, b = a + width + 1;
            triangle(g, a, b, b + 1);
            triangle(g, a, b + 1, a + 1);
        }
    }
}

inline void face(Geometry& g, glm::vec3 centre, glm::vec3 normal, glm::vec3 right, float width, float height,
                 unsigned nx, unsigned ny) {
    glm::vec3 up = glm::cross(normal, right);
    unsigned first = static_cast<unsigned>(g.vertices.size());
    for (unsigned y = 0; y <= ny; ++y) {
        // Compute symmetric coordinates so opposite face orientations meet exactly.
        float v = (.5f * float(ny) - float(y)) / float(ny);
        for (unsigned x = 0; x <= nx; ++x) {
            float u = (float(x) - .5f * float(nx)) / float(nx);
            vertex(g, centre + (width * u) * right + (height * v) * up, normal,
                   {float(x) / float(nx), float(y) / float(ny)}, right);
        }
    }
    grid(g, first, nx, ny);
}

// The endpoint of a complete turn has exactly the same position as its start.
// Compute sine and cosine once per column rather than once per vertex.
struct Arc {
    unsigned segments;
    bool closed;
    double start, step;
    std::vector<glm::vec2> directions;

    Arc(unsigned n, float from, float sweep) : segments(n), closed(sweep == turn) {
        count(n, 3);
        if (!std::isfinite(from) || !(sweep >= 1e-6f * float(n) && sweep <= turn))
            throw std::invalid_argument("Invalid primitive start angle or angular sweep");
        start = std::remainder(double(from), 2 * std::numbers::pi);
        step = (closed ? 2 * std::numbers::pi : double(sweep)) / n;
        directions.reserve(n + 1);
        for (unsigned i = 0; i < n; ++i)
            directions.push_back(at(i));
        directions.push_back(closed ? directions.front() : at(n));
    }
    glm::vec2 at(double column) const {
        auto angle = start + step * column;
        return {float(std::cos(angle)), float(std::sin(angle))};
    }
};

struct Section {
    float radius, y, radialNormal, verticalNormal, v;
};

// A zero-radius row gets one vertex per wedge at its centre in U. This keeps
// tip tangents defined and emits a single triangle instead of a collapsed quad.
inline void revolve(Geometry& g, const Arc& arc, unsigned rows, auto section) {
    unsigned previous = 0;
    bool lastTip = false;
    for (unsigned j = 0; j <= rows; ++j) {
        auto [r, y, nr, ny, v] = section(j);
        unsigned first = static_cast<unsigned>(g.vertices.size());
        const bool tip = r == 0;
        if (tip && lastTip)
            throw std::invalid_argument("Two adjacent zero-radius sections have no surface");
        for (unsigned i = 0; i < arc.segments + unsigned(!tip); ++i) {
            auto d = tip ? arc.at(i + .5) : arc.directions[i];
            glm::vec3 radial(d.x, 0, -d.y);
            vertex(g, r * radial + glm::vec3(0, y, 0), nr * radial + glm::vec3(0, ny, 0),
                   {(float(i) + (tip ? .5f : 0.f)) / float(arc.segments), v}, {-d.y, 0, -d.x});
        }
        if (j > 0)
            for (unsigned i = 0; i < arc.segments; ++i) {
                unsigned a = previous + i, b = first + i;
                if (!tip)
                    triangle(g, a, b, b + 1);
                if (!lastTip)
                    triangle(g, a, b + unsigned(!tip), a + 1);
            }
        previous = first;
        lastTip = tip;
    }
}

inline void disc(Geometry& g, const Arc& arc, float inner, float outer, unsigned rings, glm::vec3 centre,
                 glm::vec3 normal, glm::vec3 up) {
    unsigned first = static_cast<unsigned>(g.vertices.size());
    unsigned width = arc.segments + unsigned(!arc.closed);
    if (inner == 0)
        vertex(g, centre, normal, {.5f, .5f}, {1, 0, 0});
    for (unsigned row = unsigned(inner == 0); row <= rings; ++row) {
        float r = std::lerp(inner, outer, float(row) / float(rings));
        auto base = static_cast<unsigned>(g.vertices.size());
        for (unsigned i = 0; i < width; ++i) {
            auto d = arc.directions[i];
            glm::vec2 uv = glm::vec2(.5f) + (.5f * r / outer) * glm::vec2(d.x, -d.y);
            vertex(g, centre + glm::vec3(r * d.x, 0, 0) + (r * d.y) * up, normal, uv, {1, 0, 0});
        }
        if (row == 0)
            continue;
        for (unsigned i = 0; i < arc.segments; ++i) {
            unsigned next = (i + 1) % width;
            if (row == 1 && inner == 0)
                triangle(g, first, base + i, base + next);
            else {
                triangle(g, base + i - width, base + i, base + next);
                triangle(g, base + i - width, base + next, base + next - width);
            }
        }
    }
}
} // namespace primitive

inline Geometry plane(float width = 1, float height = 1, unsigned nx = 1, unsigned ny = 1) {
    primitive::length(width);
    primitive::length(height);
    primitive::count(nx);
    primitive::count(ny);
    auto g = primitive::allocate((nx + 1) * (ny + 1), 2 * nx * ny);
    primitive::face(g, {0, 0, 0}, {0, 0, 1}, {1, 0, 0}, width, height, nx, ny);
    return g;
}

inline Geometry box(float width = 1, float height = 1, float depth = 1, unsigned nx = 1, unsigned ny = 1,
                    unsigned nz = 1) {
    for (auto size : {width, height, depth})
        primitive::length(size);
    for (auto n : {nx, ny, nz})
        primitive::count(n);
    auto g = primitive::allocate(2 * ((nx + 1) * (ny + 1) + (ny + 1) * (nz + 1) + (nx + 1) * (nz + 1)),
                                 4 * (nx * ny + ny * nz + nx * nz));
    for (float s : {1.f, -1.f}) {
        primitive::face(g, {s * width / 2, 0, 0}, {s, 0, 0}, {0, 0, -s}, depth, height, nz, ny);
        primitive::face(g, {0, s * height / 2, 0}, {0, s, 0}, {1, 0, 0}, width, depth, nx, nz);
        primitive::face(g, {0, 0, s * depth / 2}, {0, 0, s}, {s, 0, 0}, width, height, nx, ny);
    }
    return g;
}

inline Geometry sphere(float radius = 1, unsigned segments = 32, unsigned rings = 16, float start = 0,
                       float sweep = primitive::turn, float polarStart = 0,
                       float polarSweep = primitive::pi) {
    primitive::length(radius);
    primitive::count(rings, 2);
    primitive::Arc arc(segments, start, sweep);
    const auto end = polarStart + polarSweep;
    if (!(polarStart >= 0 && polarSweep >= 1e-6f * float(rings) && end <= primitive::pi))
        throw std::invalid_argument("Sphere polar interval must lie within [0, pi]");
    const unsigned poles = unsigned(polarStart == 0) + unsigned(end == primitive::pi);
    auto g = primitive::allocate((segments + 1) * (rings + 1) - poles, segments * (2 * rings - poles));
    primitive::revolve(g, arc, rings, [&](unsigned j) -> primitive::Section {
        if (j == 0 && polarStart == 0)
            return {0, radius, 0, 1, 0};
        if (j == rings && end == primitive::pi)
            return {0, -radius, 0, -1, 1};
        float v = float(j) / float(rings);
        auto theta = std::lerp(polarStart, end, v);
        auto s = std::sin(theta), c = std::cos(theta);
        return {radius * s, radius * c, s, c, v};
    });
    return g;
}

inline Geometry cylinder(float top = 1, float bottom = 1, float height = 1, unsigned segments = 32,
                         unsigned rows = 1, bool openEnded = false, float start = 0,
                         float sweep = primitive::turn) {
    primitive::length(height);
    primitive::count(rows);
    if (top != 0 || bottom == 0)
        primitive::length(top);
    if (bottom != 0)
        primitive::length(bottom);
    primitive::Arc arc(segments, start, sweep);
    const unsigned tips = unsigned(top == 0 || bottom == 0);
    const unsigned caps = openEnded ? 0 : 2 - tips;
    auto g =
        primitive::allocate((segments + 1) * (rows + 1) - tips + caps * (segments + 2 - unsigned(arc.closed)),
                            segments * (2 * rows - tips + caps));
    auto n = glm::normalize(glm::vec2(height, bottom - top));
    primitive::revolve(g, arc, rows, [&](unsigned j) -> primitive::Section {
        float v = float(j) / float(rows);
        return {std::lerp(top, bottom, v), height * (.5f - v), n.x, n.y, v};
    });
    if (!openEnded && top > 0)
        primitive::disc(g, arc, 0, top, 1, {0, height / 2, 0}, {0, 1, 0}, {0, 0, -1});
    if (!openEnded && bottom > 0) {
        // Reflect the lower cap's orientation without changing its angular interval.
        for (auto& d : arc.directions)
            d.y = -d.y;
        std::reverse(arc.directions.begin(), arc.directions.end());
        primitive::disc(g, arc, 0, bottom, 1, {0, -height / 2, 0}, {0, -1, 0}, {0, 0, 1});
    }
    return g;
}

inline Geometry cone(float radius = 1, float height = 1, unsigned segments = 32, unsigned rows = 1,
                     bool openEnded = false, float start = 0, float sweep = primitive::turn) {
    return cylinder(0, radius, height, segments, rows, openEnded, start, sweep);
}

inline Geometry capsule(float radius = .5f, float length = 1, unsigned segments = 32, unsigned capRings = 8,
                        unsigned rows = 1) {
    primitive::length(radius);
    primitive::count(rows);
    primitive::count(capRings);
    if (length == 0)
        return sphere(radius, segments, 2 * capRings);
    primitive::length(length);
    primitive::Arc arc(segments, 0, primitive::turn);
    unsigned total = 2 * capRings + rows;
    auto g = primitive::allocate((segments + 1) * (total + 1) - 2, segments * (2 * total - 2));
    float arcLength = primitive::pi * radius;
    float full = arcLength + length;
    primitive::revolve(g, arc, total, [&](unsigned j) -> primitive::Section {
        if (j >= capRings && j <= capRings + rows) {
            float v = float(j - capRings) / float(rows);
            return {radius, length * (.5f - v), 1, 0, (arcLength * .5f + length * v) / full};
        }
        bool upper = j < capRings;
        float sign = upper ? 1.f : -1.f;
        float fraction = float(upper ? j : total - j) / float(capRings);
        float angle = fraction * primitive::pi * .5f;
        float s = std::sin(angle), c = std::cos(angle);
        float v = .5f * fraction * arcLength / full;
        return {radius * s, sign * (length / 2 + radius * c), s, sign * c, upper ? v : 1 - v};
    });
    return g;
}

inline Geometry ring(float inner = .5f, float outer = 1, unsigned segments = 32, unsigned rings = 1,
                     float start = 0, float sweep = primitive::turn) {
    primitive::length(outer);
    if (inner != 0)
        primitive::length(inner);
    primitive::count(rings);
    if (outer - inner < 1e-6f * float(rings) * outer)
        throw std::invalid_argument("Ring needs an outer radius larger than its inner radius");
    primitive::Arc arc(segments, start, sweep);
    unsigned centre = unsigned(inner == 0);
    auto g = primitive::allocate((segments + unsigned(!arc.closed)) * (rings + 1 - centre) + centre,
                                 segments * (2 * rings - centre));
    primitive::disc(g, arc, inner, outer, rings, {0, 0, 0}, {0, 0, 1}, {0, 1, 0});
    return g;
}

inline Geometry circle(float radius = 1, unsigned segments = 32, float start = 0,
                       float sweep = primitive::turn) {
    return ring(0, radius, segments, 1, start, sweep);
}

inline Geometry torus(float radius = 1, float tube = .25f, unsigned segments = 48, unsigned sides = 16,
                      float sweep = primitive::turn, float start = 0) {
    primitive::length(radius);
    primitive::length(tube);
    primitive::Arc major(segments, start, sweep), minor(sides, 0, primitive::turn);
    if (!(tube < radius && tube >= 1e-6f * float(sides) * radius))
        throw std::invalid_argument("Torus needs a smaller, distinct tube radius");
    auto g = primitive::allocate((segments + 1) * (sides + 1), 2 * segments * sides);
    for (unsigned j = 0; j <= sides; ++j) {
        auto d = minor.directions[j];
        for (unsigned i = 0; i <= segments; ++i) {
            auto xy = major.directions[i];
            glm::vec3 radial(xy, 0), normal(xy * d.x, -d.y);
            primitive::vertex(g, (radius + tube * d.x) * radial + glm::vec3(0, 0, -tube * d.y), normal,
                              {float(i) / float(segments), float(j) / float(sides)}, {-xy.y, xy.x, 0});
        }
    }
    primitive::grid(g, 0, segments, sides);
    return g;
}

// Project each subdivided face from the origin. Integer barycentric weights
// give adjacent triangles identical edge samples in both traversal orders.
inline Geometry polyhedron(std::span<const glm::vec3> positions, std::span<const std::uint32_t> indices,
                           float radius = 1, unsigned detail = 0) {
    primitive::length(radius);
    primitive::count(detail + 1);
    const unsigned steps = detail + 1;
    const auto faces = indices.size() / 3;
    const unsigned stride = (steps + 1) * (steps + 2) / 2;
    if (indices.empty() || indices.size() % 3 || positions.size() > 1'048'576 || faces > 1'048'576 / stride)
        throw std::invalid_argument("Invalid polyhedron data or excessive subdivision");
    auto g = primitive::allocate(faces * stride, faces * steps * steps);
    const auto direction = [&](std::uint32_t i) {
        if (i >= positions.size())
            throw std::invalid_argument("Polyhedron index outside position array");
        glm::dvec3 p(positions[i]);
        auto r = glm::length(p);
        if (!std::isfinite(r) || r == 0)
            throw std::invalid_argument("Polyhedron directions must be nonzero and finite");
        return p / r;
    };
    for (std::size_t k = 0; k < indices.size(); k += 3) {
        auto a = direction(indices[k]), b = direction(indices[k + 1]), c = direction(indices[k + 2]);
        auto cross = glm::cross(b - a, c - a);
        if (!(glm::dot(a, cross) > 1e-6))
            throw std::invalid_argument("Polyhedron needs outward, nondegenerate faces around the origin");
        auto normal = glm::normalize(cross);
        auto axis = std::abs(normal.y) < .99 ? glm::dvec3(0, 1, 0) : glm::dvec3(1, 0, 0);
        auto right = glm::normalize(glm::cross(axis, normal));
        auto down = glm::cross(right, normal);
        for (unsigned j = 0; j <= steps; ++j) {
            unsigned base = static_cast<unsigned>(g.vertices.size());
            unsigned width = steps - j + 1;
            for (unsigned i = 0; i < width; ++i) {
                auto p = (a * double(steps - j - i) + b * double(i) + c * double(j)) / double(steps);
                auto unit = glm::normalize(p);
                auto tangent = detail ? glm::normalize(right - unit * glm::dot(right, unit)) : right;
                glm::dvec2 uv(glm::dot(p, right), glm::dot(p, down));
                primitive::vertex(g, radius * glm::vec3(unit), glm::vec3(detail ? unit : normal),
                                  glm::vec2(.5 + .5 * uv), glm::vec3(tangent));
                if (j > 0) {
                    unsigned here = base + i, previous = here - width - 1;
                    primitive::triangle(g, previous, previous + 1, here);
                    if (i > 0)
                        primitive::triangle(g, previous, here, here - 1);
                }
            }
        }
    }
    return g;
}

inline Geometry tetrahedron(float radius = 1, unsigned detail = 0) {
    constexpr glm::vec3 vertices[] = {{1, 1, 1}, {1, -1, -1}, {-1, 1, -1}, {-1, -1, 1}};
    constexpr std::uint32_t faces[] = {0, 1, 2, 0, 2, 3, 0, 3, 1, 1, 3, 2};
    return polyhedron(vertices, faces, radius, detail);
}

inline Geometry octahedron(float radius = 1, unsigned detail = 0) {
    constexpr glm::vec3 vertices[] = {{1, 0, 0}, {0, 1, 0}, {-1, 0, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    constexpr std::uint32_t faces[] = {0, 1, 4, 1, 2, 4, 2, 3, 4, 3, 0, 4,
                                       1, 0, 5, 2, 1, 5, 3, 2, 5, 0, 3, 5};
    return polyhedron(vertices, faces, radius, detail);
}

namespace primitive {
// The icosahedron has a north and a south pole between two offset pentagons.
struct Icosahedron {
    std::array<glm::vec3, 12> vertices{};
    std::array<std::uint32_t, 60> faces{};
    Icosahedron() {
        vertices[10] = {0, 1, 0};
        vertices[11] = {0, -1, 0};
        for (unsigned i = 0; i < 5; ++i) {
            double angle = 2 * std::numbers::pi * i / 5;
            auto point = [](double t, double y) {
                return glm::vec3(glm::dvec3(2 * std::cos(t), y, -2 * std::sin(t)) / std::sqrt(5.));
            };
            vertices[i] = point(angle, 1);
            vertices[i + 5] = point(angle + std::numbers::pi / 5, -1);
            unsigned j = (i + 1) % 5;
            std::uint32_t strip[] = {10, i, j, i, i + 5, j, j, i + 5, j + 5, 11, j + 5, i + 5};
            std::copy_n(strip, 12, faces.begin() + 12 * i);
        }
    }
};
} // namespace primitive

inline Geometry icosahedron(float radius = 1, unsigned detail = 0) {
    primitive::Icosahedron ico;
    return polyhedron(ico.vertices, ico.faces, radius, detail);
}

inline Geometry dodecahedron(float radius = 1, unsigned detail = 0) {
    // Dual of the icosahedron. Walk the five neighbours around each vertex.
    primitive::Icosahedron ico;
    std::array<glm::vec3, 20> points{};
    std::array<std::uint32_t, 108> faces{};
    for (unsigned i = 0; i < 20; ++i) {
        auto v = ico.faces.data() + 3 * i;
        points[i] = ico.vertices[v[0]] + ico.vertices[v[1]] + ico.vertices[v[2]];
    }
    for (unsigned centre = 0; centre < 12; ++centre) {
        std::array<unsigned, 12> next{}, face{};
        unsigned start = 0;
        for (unsigned i = 0; i < 20; ++i) {
            auto v = ico.faces.data() + 3 * i;
            for (unsigned j = 0; j < 3; ++j)
                if (v[j] == centre) {
                    start = v[(j + 1) % 3];
                    next[start] = v[(j + 2) % 3];
                    face[start] = i;
                }
        }
        auto edge = next[start];
        for (unsigned j = 0; j < 3; ++j) {
            auto k = 9 * centre + 3 * j;
            faces[k] = face[start];
            faces[k + 1] = face[edge];
            edge = next[edge];
            faces[k + 2] = face[edge];
        }
    }
    return polyhedron(points, faces, radius, detail);
}
} // namespace raysynapse::render
