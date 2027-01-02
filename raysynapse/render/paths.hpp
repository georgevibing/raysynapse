#pragma once

#include "primitives.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <numeric>
#include <span>
#include <stdexcept>

namespace raysynapse::render {
namespace path_detail {
constexpr std::uint32_t limit = 1u << 20;
constexpr double tau = 2 * std::numbers::pi;

inline void require(bool valid, const char* message) {
    if (!valid)
        throw std::invalid_argument(message);
}
inline bool positive(float value) {
    return value >= 1e-6f && value <= 1e6f;
}
inline void check(glm::vec3 p) {
    require(glm::all(glm::lessThanEqual(glm::abs(p), glm::vec3(1e12f))), "Path coordinate out of range");
}
inline glm::vec3 unit(glm::vec3 v) {
    const auto length = glm::length(v);
    require(length > 1e-18f && std::isfinite(length), "Degenerate path or surface. Check spacing and scale");
    return v / length;
}
inline glm::vec3 perpendicular(glm::vec3 v) {
    return unit(glm::cross(std::abs(v.y) < .8f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0), v));
}
inline Geometry grid(std::size_t rows, std::size_t columns) {
    require(columns >= 2 && rows >= 2 && rows <= limit / columns, "Invalid path grid dimensions");
    Geometry g;
    g.vertices.reserve(rows * columns);
    g.indices.reserve((rows - 1) * (columns - 1) * 6);
    return g;
}
inline void vertex(Geometry& g, glm::vec3 p, glm::vec3 n, glm::vec2 uv, glm::vec3 t) {
    check(p);
    g.vertices.push_back({p, n, uv, {t, 1}, glm::vec4(1)});
}
inline void triangle(Geometry& g, std::uint32_t a, std::uint32_t b, std::uint32_t c) {
    const auto& v = g.vertices;
    const auto n = glm::cross(v[b].position - v[a].position, v[c].position - v[a].position);
    const auto s = v[b].uv - v[a].uv, t = v[c].uv - v[a].uv;
    require(glm::dot(n, v[a].normal + v[b].normal + v[c].normal) > 0 &&
                (s.x * t.y - s.y * t.x) * v[a].tangent.w > 0,
            "Collapsed or folded mesh. Reduce radius, recenter the input or refine the path");
    g.indices.push_back(a);
    g.indices.push_back(b);
    g.indices.push_back(c);
}
inline void connect(Geometry& g, std::uint32_t columns) {
    const auto start = static_cast<std::uint32_t>(g.vertices.size()) - 2 * columns;
    for (auto k = start; k < start + columns - 1; ++k) {
        triangle(g, k, k + 1, k + columns);
        triangle(g, k + 1, k + columns + 1, k + columns);
    }
}
inline glm::vec2 circleAt(double a) {
    return {static_cast<float>(std::cos(a)), static_cast<float>(std::sin(a))};
}
} // namespace path_detail

// Sample a regular surface once per grid point. Central differences in the
// interior and one-sided differences on the boundary define the tangent frame.
template <class Surface>
[[nodiscard]] Geometry parametric(Surface&& sample, std::uint32_t uSegments, std::uint32_t vSegments) {
    using namespace path_detail;
    require(uSegments < limit && vSegments < limit, "Excessive surface resolution");
    const auto columns = uSegments + 1;
    auto g = grid(vSegments + 1, columns);
    for (std::uint32_t j = 0; j <= vSegments; ++j) {
        for (std::uint32_t i = 0; i <= uSegments; ++i) {
            glm::vec2 uv{float(i) / float(uSegments), float(j) / float(vSegments)};
            vertex(g, sample(uv.x, uv.y), {}, uv, {});
        }
    }
    const auto& v = g.vertices;
    for (std::uint32_t k = 0; k < v.size(); ++k) {
        const auto i = k % columns, j = k / columns;
        const auto t = unit(v[k + (i < uSegments)].position - v[k - (i > 0)].position);
        const auto b =
            unit(v[k + (j < vSegments ? columns : 0)].position - v[k - (j > 0 ? columns : 0)].position);
        g.vertices[k].normal = unit(glm::cross(t, b));
        g.vertices[k].tangent = {t, 1};
    }
    for (std::uint32_t j = 0; j < vSegments; ++j) {
        for (std::uint32_t k = j * columns; k < j * columns + uSegments; ++k) {
            triangle(g, k, k + 1, k + columns);
            triangle(g, k + 1, k + columns + 1, k + columns);
        }
    }
    return g;
}

// Share sphere and cone seam and tip rules. The profile runs from bottom to
// top in (radius, height). Emit the top row first to keep V increasing down.
[[nodiscard]] inline Geometry lathe(std::span<const glm::vec2> profile, std::uint32_t segments = 32,
                                    float start = 0, float sweep = primitive::turn) {
    using namespace path_detail;
    primitive::Arc arc(segments, start, sweep);
    auto g = grid(profile.size(), segments + 1);
    auto rows = static_cast<unsigned>(profile.size() - 1);
    primitive::revolve(g, arc, rows, [&](unsigned row) -> primitive::Section {
        const auto j = rows - row;
        const auto p = profile[j];
        check({p, 0});
        require(p.x > 0 || (p.x == 0 && (j == 0 || j == rows) && profile[j == 0 ? 1 : j - 1].x > 0),
                "Lathe radius must be positive except at the two tips");
        glm::vec3 slope(0);
        if (j > 0)
            slope += unit(glm::vec3(p - profile[j - 1], 0));
        if (j < rows)
            slope += unit(glm::vec3(profile[j + 1] - p, 0));
        slope = unit(slope);
        return {p.x, p.y, slope.y, -slope.x, float(row) / float(rows)};
    });
    return g;
}
namespace path_detail {
// Rotate x through the shortest arc from a to b via the tangent bisector.
inline glm::vec3 transport(glm::vec3 x, glm::vec3 a, glm::vec3 b) {
    require(glm::dot(a, b) > -.99999f, "Tube direction reverses. Split the path at the cusp");
    const auto h = unit(a + b);
    const auto y = x - 2 * glm::dot(x, h) * h;
    return unit(y - glm::dot(y, b) * b);
}

struct PathFrame {
    glm::vec3 direction, x;
    double distance;
    glm::vec3 offset(glm::vec3 p) const { return x * p.x + glm::cross(direction, x) * p.y; }
};
inline std::vector<PathFrame> pathFrames(std::span<const glm::vec3> path, bool closed) {
    const auto count = path.size();
    std::vector<PathFrame> frames(count + closed);
    double length = 0;
    for (std::size_t j = 0; j < count; ++j) {
        check(path[j]);
        const auto incoming = j || closed ? unit(path[j] - path[j ? j - 1 : count - 1]) : glm::vec3(0);
        const auto outgoing = j + 1 < count || closed ? unit(path[(j + 1) % count] - path[j]) : glm::vec3(0);
        require(glm::dot(incoming, outgoing) > -.99999f, "Split a reversing tube at its cusp");
        auto d = unit(incoming + outgoing);
        frames[j] = {d, j ? transport(frames[j - 1].x, frames[j - 1].direction, d) : perpendicular(d),
                     length};
        if (j + 1 < count || closed)
            length += glm::length(glm::dvec3(path[(j + 1) % count]) - glm::dvec3(path[j]));
    }
    // Distribute residual twist by distance, even on unevenly sampled curves.
    double twist = 0;
    if (closed) {
        const auto& first = frames.front();
        auto end = transport(frames[count - 1].x, frames[count - 1].direction, first.direction);
        twist = std::atan2(glm::dot(glm::cross(end, first.x), first.direction), glm::dot(end, first.x));
    }
    for (std::size_t j = 0; j < count; ++j) {
        auto& f = frames[j];
        f.distance /= length;
        if (twist != 0) {
            const auto cs = circleAt(twist * f.distance);
            f.x = f.offset({cs, 0});
        }
    }
    if (closed) {
        frames.back() = frames.front();
        frames.back().distance = 1;
    }
    return frames;
}
} // namespace path_detail

[[nodiscard]] inline Geometry tube(std::span<const glm::vec3> path, float radius, std::uint32_t sides = 8,
                                   bool closed = false) {
    using namespace path_detail;
    require(positive(radius) && sides >= 3 && sides < limit && path.size() >= (closed ? 3u : 2u) &&
                path.size() < limit,
            "Invalid tube radius, resolution or point count");
    auto g = grid(path.size() + closed, sides + 1);
    const auto frames = pathFrames(path, closed);
    std::vector<glm::vec2> circle(sides + 1);
    for (std::uint32_t i = 0; i < sides; ++i)
        circle[i] = circleAt(tau * i / sides);
    circle.back() = circle.front();
    for (std::size_t j = 0; j < frames.size(); ++j) {
        const auto& f = frames[j];
        for (std::uint32_t i = 0; i <= sides; ++i) {
            const auto normal = f.offset({circle[i], 0});
            vertex(g, path[j % path.size()] + normal * radius, normal,
                   {float(i) / float(sides), float(f.distance)}, glm::cross(f.direction, normal));
        }
        if (j)
            connect(g, sides + 1);
    }
    return g;
}

[[nodiscard]] inline Geometry torusKnot(float radius = 1, float tubeRadius = .25f,
                                        std::uint32_t segments = 128, std::uint32_t sides = 12,
                                        std::uint32_t p = 2, std::uint32_t q = 3) {
    using namespace path_detail;
    require(positive(radius) && positive(tubeRadius) && sides >= 3 && sides < limit &&
                segments < limit / (sides + 1) && p && q && p <= segments / 3 && q <= segments / 3 &&
                std::gcd(p, q) == 1,
            "Use coprime knot windings, positive radii and at least three samples per winding");
    std::vector<glm::vec3> path(segments);
    for (std::uint32_t j = 0; j < segments; ++j) {
        const auto t = tau * j / segments;
        const auto section = circleAt(q * t) * (.5f * radius);
        path[j] = {circleAt(p * t) * (radius + section.x), section.y};
    }
    return tube(path, tubeRadius, sides, true);
}

using Contour = std::span<const glm::vec2>;

namespace path_detail {
inline double orient(glm::dvec2 a, glm::dvec2 b, glm::dvec2 c) {
    const auto u = b - a, v = c - a;
    return u.x * v.y - u.y * v.x;
}
inline bool crosses(glm::vec2 a, glm::vec2 b, glm::vec2 c, glm::vec2 d) {
    if (glm::any(glm::greaterThan(glm::min(a, b), glm::max(c, d))) ||
        glm::any(glm::greaterThan(glm::min(c, d), glm::max(a, b))))
        return false;
    return orient(a, b, c) * orient(a, b, d) <= 0 && orient(c, d, a) * orient(c, d, b) <= 0;
}
inline bool contains(Contour loop, glm::vec2 p) {
    bool inside = false;
    auto a = loop.back();
    for (auto b : loop) {
        if ((a.y > p.y) != (b.y > p.y) && (orient(a, b, p) > 0) == (b.y > a.y))
            inside = !inside;
        a = b;
    }
    return inside;
}

struct Loop {
    std::uint32_t start, count;
};
// Loop vertices are contiguous with the rightmost corner first. Holes run
// clockwise. No touching, nesting, repeated points or consecutive straight edges.
inline Loop appendLoop(Geometry& g, Contour loop, bool hole) {
    const auto start = static_cast<std::uint32_t>(g.vertices.size());
    require(loop.size() >= 3 && loop.size() <= 4096 - start,
            "Use at least three corners per loop and 4096 total at most");
    const auto n = static_cast<std::uint32_t>(loop.size());
    std::uint32_t right = 0;
    for (std::uint32_t i = 0; i < n; ++i) {
        const auto p = loop[i];
        check({p, 0});
        if (p.x > loop[right].x || (p.x == loop[right].x && p.y > loop[right].y))
            right = i;
        require(orient(loop[(i + n - 1) % n], p, loop[(i + 1) % n]) != 0,
                "Remove duplicate or collinear polygon corners");
        for (std::uint32_t j = 0; j + 1 < i; ++j)
            if (i + 1 != n || j != 0)
                require(!crosses(loop[j], loop[j + 1], p, loop[(i + 1) % n]), "Polygon edges cross or touch");
    }
    const bool reverse = (orient(loop[(right + n - 1) % n], loop[right], loop[(right + 1) % n]) < 0) != hole;
    for (std::uint32_t i = 0; i < n; ++i) {
        auto p = loop[(right + (reverse ? n - i : i)) % n];
        vertex(g, {p, 0}, {0, 0, 1}, {}, {1, 0, 0});
    }
    return {start, n};
}
inline void disjoint(Contour a, Contour b) {
    auto p = a.back();
    for (auto q : a) {
        auto x = b.back();
        for (auto y : b) {
            require(!crosses(p, q, x, y), "Polygon loops cross or touch");
            x = y;
        }
        p = q;
    }
}

// Join holes from right to left. Only consider corners to the right of each
// hole and test the proposed bridge against the entire boundary, including
// prior bridges. At a shared corner choose the sector that faces the hole.
inline void bridge(const Geometry& g, std::vector<std::uint32_t>& order, Loop hole) {
    const auto n = order.size();
    auto at = [&](std::size_t i) { return glm::vec2(g.vertices[order[i % n]].position); };
    const auto p = glm::vec2(g.vertices[hole.start].position);
    std::vector<std::size_t> candidates;
    for (std::size_t i = 0; i < n; ++i)
        if (at(i).x > p.x)
            candidates.push_back(i);
    std::sort(candidates.begin(), candidates.end(), [&](auto a, auto b) {
        const auto x = at(a) - p, y = at(b) - p;
        const auto dx = glm::dot(x, x), dy = glm::dot(y, y);
        return dx == dy ? a < b : dx < dy;
    });
    for (auto i : candidates) {
        const auto a = at(i + n - 1), q = at(i), b = at(i + 1);
        const bool left = orient(a, q, p) > 0, right = orient(q, b, p) > 0;
        if (orient(a, q, b) > 0 ? !(left && right) : !(left || right))
            continue;
        bool clear = true;
        for (std::size_t j = 0; j < n && clear; ++j) {
            const auto v = at(j), w = at(j + 1);
            if (v == q || w == q) {
                const auto other = v == q ? w : v;
                clear = orient(q, p, other) != 0 || glm::dot(other - q, p - q) < 0;
            } else
                clear = !crosses(p, q, v, w);
        }
        if (!clear)
            continue;
        std::vector<std::uint32_t> detour(hole.count + 2);
        std::iota(detour.begin(), detour.begin() + hole.count, hole.start);
        detour[hole.count] = hole.start;
        detour.back() = order[i];
        order.insert(order.begin() + static_cast<std::ptrdiff_t>(i + 1), detour.begin(), detour.end());
        return;
    }
    throw std::invalid_argument("No visible corner for polygon hole. Simplify the contours");
}

// Maintain adjacent ear candidates after each cut to bound clipping to O(n^2).
inline void triangulate(Geometry& g, const std::vector<std::uint32_t>& order) {
    const auto n = static_cast<std::uint32_t>(order.size());
    g.indices.reserve((n - 2) * 3);
    struct Corner {
        std::uint32_t prev, next;
        bool ear;
    };
    std::vector<Corner> ring(n);
    for (std::uint32_t i = 0; i < n; ++i)
        ring[i] = {(i + n - 1) % n, (i + 1) % n, false};
    auto at = [&](std::uint32_t i) { return glm::dvec2(g.vertices[order[i]].position); };
    auto isEar = [&](std::uint32_t i) {
        const auto a = at(ring[i].prev), b = at(i), c = at(ring[i].next);
        if (orient(a, b, c) <= 0)
            return false;
        for (auto j = ring[ring[i].next].next; j != ring[i].prev; j = ring[j].next) {
            const auto p = at(j);
            if (p != a && p != b && p != c && orient(a, b, p) >= 0 && orient(b, c, p) >= 0 &&
                orient(c, a, p) >= 0)
                return false;
        }
        return true;
    };
    for (std::uint32_t i = 0; i < n; ++i)
        ring[i].ear = isEar(i);
    std::uint32_t cursor = 0;
    for (auto count = n; count > 3; --count) {
        for (auto remaining = count; !ring[cursor].ear; --remaining) {
            require(remaining > 0, "Polygon cannot be triangulated at this scale");
            cursor = ring[cursor].next;
        }
        const auto a = ring[cursor].prev, b = ring[cursor].next;
        triangle(g, order[a], order[cursor], order[b]);
        ring[a].next = b;
        ring[b].prev = a;
        ring[a].ear = isEar(a);
        ring[b].ear = isEar(b);
        cursor = b;
    }
    triangle(g, order[ring[cursor].prev], order[cursor], order[ring[cursor].next]);
}
} // namespace path_detail

[[nodiscard]] inline Geometry shape(Contour contour, std::span<const Contour> holes = {}) {
    using namespace path_detail;
    require(holes.size() <= 32, "Split shapes with over 32 holes");
    Geometry g;
    const auto outer = appendLoop(g, contour, false);
    std::vector<Loop> cuts;
    for (std::size_t i = 0; i < holes.size(); ++i) {
        auto loop = holes[i];
        cuts.push_back(appendLoop(g, loop, true));
        disjoint(contour, loop);
        require(contains(contour, loop[0]), "Polygon hole outside outer boundary");
        for (auto other : holes.first(i)) {
            disjoint(other, loop);
            require(!contains(other, loop[0]) && !contains(loop, other[0]),
                    "Nested holes need separate shapes");
        }
    }
    std::sort(cuts.begin(), cuts.end(), [&](Loop a, Loop b) {
        auto x = g.vertices[a.start].position.x, y = g.vertices[b.start].position.x;
        return x == y ? a.start < b.start : x > y;
    });
    std::vector<std::uint32_t> order(outer.count);
    std::iota(order.begin(), order.end(), 0u);
    for (auto hole : cuts)
        bridge(g, order, hole);

    auto lo = contour[0], hi = lo;
    for (auto p : contour) {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    for (auto& v : g.vertices) {
        const auto uv = (glm::vec2(v.position) - lo) / (hi - lo);
        v.uv = {uv.x, 1 - uv.y};
        v.tangent.w = -1;
    }
    triangulate(g, order);
    return g;
}

// Sweep a flat XY profile through a sequence of parallel-transported frames.
// Walls keep sharp corners at each original edge and share rows along the path.
[[nodiscard]] inline Geometry sweep(Contour contour, std::span<const glm::vec3> path,
                                    std::span<const Contour> holes = {}, bool closed = false) {
    using namespace path_detail;
    const auto section = shape(contour, holes);
    const auto n = static_cast<std::uint32_t>(section.vertices.size());
    require(path.size() >= (closed ? 3u : 2u) && path.size() < limit / (2 * n), "Invalid sweep size");
    const auto rows = path.size() + closed;
    const auto frames = pathFrames(path, closed);
    Geometry g;
    g.vertices.reserve(2 * n * (rows + !closed));
    g.indices.reserve((closed ? 0 : 2 * section.indices.size()) + 6 * n * (rows - 1));
    if (!closed) {
        for (auto j : {rows - 1, std::size_t(0)}) {
            const auto& f = frames[j];
            for (const auto& v : section.vertices) {
                vertex(g, path[j] + f.offset(v.position), j ? f.direction : -f.direction, v.uv, f.x);
                g.vertices.back().tangent.w = j ? -1.f : 1.f;
            }
        }
        const auto& idx = section.indices;
        for (std::size_t i = 0; i < idx.size(); i += 3)
            triangle(g, idx[i], idx[i + 1], idx[i + 2]);
        for (std::size_t i = 0; i < idx.size(); i += 3)
            triangle(g, n + idx[i], n + idx[i + 2], n + idx[i + 1]);
    }
    std::uint32_t start = 0;
    auto sides = [&](Contour loop) {
        const auto end = start + static_cast<std::uint32_t>(loop.size());
        for (auto i = start; i < end; ++i) {
            const auto a = section.vertices[i].position,
                       b = section.vertices[i + 1 == end ? start : i + 1].position;
            const auto t = unit(b - a);
            for (std::size_t j = 0; j < rows; ++j) {
                const auto& f = frames[j];
                const auto centre = path[j % path.size()];
                const auto tangent = f.offset(t), normal = glm::cross(tangent, f.direction);
                vertex(g, centre + f.offset(a), normal, {0, float(f.distance)}, tangent);
                vertex(g, centre + f.offset(b), normal, {1, float(f.distance)}, tangent);
                if (j)
                    connect(g, 2);
            }
        }
        start = end;
    };
    sides(contour);
    for (auto hole : holes)
        sides(hole);
    return g;
}

[[nodiscard]] inline Geometry extrude(Contour contour, float depth, std::span<const Contour> holes = {}) {
    primitive::length(depth);
    const glm::vec3 path[] = {{0, 0, 0}, {0, 0, depth}};
    return sweep(contour, path, holes);
}

[[nodiscard]] inline Geometry line(std::span<const glm::vec3> path, float width, bool closed = false) {
    primitive::length(width);
    return tube(path, width * .5f, 6, closed);
}

namespace path_detail {
// Each unconnected stroke is an uncapped four-sided tube. Write directly
// into the caller's batch to avoid one pair of allocations per segment.
inline void segment(Geometry& g, glm::vec3 a, glm::vec3 b, float radius) {
    check(a);
    check(b);
    const auto z = unit(b - a), x = perpendicular(z), y = glm::cross(z, x);
    const std::array<glm::vec3, 5> normals{x, y, -x, -y, x};
    for (std::uint32_t i = 0; i < 2; ++i)
        for (std::uint32_t j = 0; j < normals.size(); ++j) {
            auto n = normals[j];
            vertex(g, (i ? b : a) + n * radius, n, {float(j) * .25f, float(i)}, glm::cross(z, n));
        }
    connect(g, 5);
}
} // namespace path_detail

[[nodiscard]] inline Geometry lineSegments(std::span<const glm::vec3> pairs, float width) {
    using namespace path_detail;
    require(positive(width) && pairs.size() % 2 == 0 && pairs.size() <= limit / 5,
            "Invalid segment width or endpoint count");
    Geometry g;
    g.vertices.reserve(pairs.size() * 5);
    g.indices.reserve(pairs.size() * 12);
    for (std::size_t i = 0; i < pairs.size(); i += 2)
        segment(g, pairs[i], pairs[i + 1], width * .5f);
    return g;
}

// World-space octahedral markers. One vertex at each pole per triangular face
// keeps the UV seam and tangent frame local to the face.
[[nodiscard]] inline Geometry points(std::span<const glm::vec3> positions, float diameter) {
    using namespace path_detail;
    require(positive(diameter) && positions.size() <= limit / 13, "Invalid marker diameter or point count");
    Geometry g;
    g.vertices.reserve(positions.size() * 13);
    g.indices.reserve(positions.size() * 24);
    constexpr std::array<glm::vec3, 5> normals{{{1, 0, 0}, {0, 0, -1}, {-1, 0, 0}, {0, 0, 1}, {1, 0, 0}}};
    for (auto p : positions) {
        check(p);
        const auto first = static_cast<std::uint32_t>(g.vertices.size());
        for (std::uint32_t i = 0; i < 5; ++i) {
            auto n = normals[i];
            vertex(g, p + n * (.5f * diameter), n, {float(i) * .25f, .5f}, glm::cross(glm::vec3(0, 1, 0), n));
        }
        for (std::uint32_t i = 0; i < 4; ++i) {
            const auto t = unit(normals[i + 1] - normals[i]);
            const float u = (float(i) + .5f) * .25f;
            for (float sign : {-1.f, 1.f}) {
                glm::vec3 n(0, sign, 0);
                vertex(g, p + n * (.5f * diameter), n, {u, .5f + .5f * sign}, t);
            }
            triangle(g, first + i + 1, first + i, first + 5 + 2 * i);
            triangle(g, first + i, first + i + 1, first + 6 + 2 * i);
        }
    }
    return g;
}

namespace path_detail {
// Compare positions so splits for flat shading and UV seams share an edge.
// Sorting gives a deterministic order and avoids adversarial hash collisions.
inline Geometry strokes(const Geometry& mesh, float width, float threshold) {
    const auto indexCount = mesh.indices.empty() ? mesh.vertices.size() : mesh.indices.size();
    require(positive(width) && indexCount <= limit && indexCount % 3 == 0,
            "Invalid edge width or triangle count");
    using Point = std::array<float, 3>;
    struct Edge {
        Point a, b;
        glm::dvec3 face;
    };
    auto key = [](glm::vec3 p) { return Point{p.x, p.y, p.z}; };
    auto position = [&](std::size_t i) {
        const auto id = mesh.indices.empty() ? i : mesh.indices[i];
        require(id < mesh.vertices.size(), "Invalid mesh vertex index");
        auto p = mesh.vertices[id].position;
        check(p);
        return p;
    };
    std::vector<Edge> records;
    records.reserve(indexCount);
    for (std::size_t i = 0; i < indexCount; i += 3) {
        auto a = position(i), b = position(i + 1), c = position(i + 2);
        auto normal = glm::cross(glm::dvec3(b) - glm::dvec3(a), glm::dvec3(c) - glm::dvec3(a));
        require(glm::length(normal) > 0, "Degenerate triangle in edge mesh");
        normal = glm::normalize(normal);
        for (int j = 0; j < 3; ++j) {
            const auto x = key(a), y = key(b);
            records.push_back({std::min(x, y), std::max(x, y), normal});
            const auto t = a;
            a = b;
            b = c;
            c = t;
        }
    }
    std::sort(records.begin(), records.end(),
              [](const Edge& a, const Edge& b) { return a.a == b.a ? a.b < b.b : a.a < b.a; });
    const auto cosine = std::cos(double(threshold));
    std::size_t count = 0;
    for (std::size_t i = 0; i < records.size();) {
        const auto& e = records[i];
        auto j = i + 1;
        while (j < records.size() && records[j].a == e.a && records[j].b == e.b)
            ++j;
        if (j - i != 2 || threshold == 0 || glm::dot(e.face, records[i + 1].face) <= cosine)
            records[count++] = e;
        i = j;
    }
    require(count <= limit / 10, "Too many visible edges. Split the source mesh");
    Geometry g;
    g.vertices.reserve(count * 10);
    g.indices.reserve(count * 24);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& e = records[i];
        segment(g, {e.a[0], e.a[1], e.a[2]}, {e.b[0], e.b[1], e.b[2]}, width * .5f);
    }
    return g;
}
} // namespace path_detail

[[nodiscard]] inline Geometry wireframe(const Geometry& mesh, float width) {
    return path_detail::strokes(mesh, width, 0);
}

[[nodiscard]] inline Geometry edges(const Geometry& mesh, float width,
                                    float thresholdRadians = std::numbers::pi_v<float> / 180) {
    path_detail::require(thresholdRadians >= 0 && thresholdRadians <= std::numbers::pi_v<float>,
                         "Edge angle must be in [0, pi] radians");
    return path_detail::strokes(mesh, width, thresholdRadians);
}
} // namespace raysynapse::render
