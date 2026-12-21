#pragma once

#include "mesh.hpp"
#include "renderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numbers>
#include <numeric>
#include <span>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::render {
inline constexpr std::uint32_t lodLevelLimit = 8;

// Opt-in CPU preprocessing. Every level indexes the original vertices, so
// authored normals, tangents, UVs, colours and CPU deformation stay exact.
struct LodSettings {
    std::uint32_t levels = 4;        // total including the original, [1, 8]
    float ratio = .5f;               // triangle target relative to the previous level, [0.05, 0.95]
    std::uint32_t minTriangles = 64; // stop before a level would need fewer, at least 1
    float maxError = .02f;           // largest vertex deviation relative to the bounding radius, (0, 1]
    float maxFaceTurn = 1.f;         // radians a surviving face may rotate in one collapse, (0, pi)
    bool lockBorders = false;        // keep every open boundary vertex in place
};

// Why generation produced fewer levels than requested. Level 0 always holds
// the untouched input, so a short chain is a safe fallback.
enum class LodStop : std::uint8_t {
    levels,     // all requested levels were produced
    minimum,    // the next level would fall below minTriangles
    errorLimit, // the next level exceeded maxError after tighter retries
    noProgress, // borders, seams or topology blocked both the target and a 10% reduction
    fragile,    // a section would vanish or the index limit was reached
};

struct LodLevel {
    std::uint32_t firstIndex = 0, indexCount = 0, triangles = 0;
    // Upper bound in local units on the distance from any original vertex of a
    // nondegenerate triangle to the level surface, searched outward from its
    // representative. Nondecreasing along the chain.
    float error = 0;
    // Original vertex to the vertex that replaces it in this level. Unused
    // vertices map to themselves.
    std::vector<std::uint32_t> remap;
};

struct LodChain {
    Geometry geometry;                   // original vertices, all levels in one index buffer
    std::vector<std::uint32_t> sections; // index counts, level major, sectionCount per level
    std::vector<LodLevel> levels;        // levels[0] is the input
    std::uint32_t sectionCount = 1;
    glm::vec3 center{0}; // local bounding sphere of the input
    float radius = 0;
    LodStop stop = LodStop::levels;
};

namespace lod_detail {
using mesh_detail::check;
inline constexpr std::uint32_t none = UINT32_MAX;
inline constexpr std::uint8_t unset = 0xff;

struct WordsHash {
    template <std::size_t N>
    std::size_t operator()(const std::array<std::uint32_t, N>& words) const noexcept {
        std::uint64_t h = 1469598103934665603ull;
        for (auto w : words) {
            h ^= w;
            h *= 1099511628211ull;
            h ^= h >> 29;
        }
        return static_cast<std::size_t>(h);
    }
};

// Symmetric plane quadric in double precision. Area keeps costs in squared
// local units regardless of tessellation density.
struct Quadric {
    double xx = 0, xy = 0, xz = 0, yy = 0, yz = 0, zz = 0, x = 0, y = 0, z = 0, c = 0, area = 0;
    void plane(glm::dvec3 n, double d, double weight) {
        xx += weight * n.x * n.x;
        xy += weight * n.x * n.y;
        xz += weight * n.x * n.z;
        yy += weight * n.y * n.y;
        yz += weight * n.y * n.z;
        zz += weight * n.z * n.z;
        x += weight * n.x * d;
        y += weight * n.y * d;
        z += weight * n.z * d;
        c += weight * d * d;
    }
    Quadric& operator+=(const Quadric& o) {
        xx += o.xx;
        xy += o.xy;
        xz += o.xz;
        yy += o.yy;
        yz += o.yz;
        zz += o.zz;
        x += o.x;
        y += o.y;
        z += o.z;
        c += o.c;
        area += o.area;
        return *this;
    }
    [[nodiscard]] double operator()(glm::dvec3 p) const {
        return xx * p.x * p.x + yy * p.y * p.y + zz * p.z * p.z +
               2 * (xy * p.x * p.y + xz * p.x * p.z + yz * p.y * p.z) + 2 * (x * p.x + y * p.y + z * p.z) + c;
    }
};

inline double segment(glm::dvec3 p, glm::dvec3 a, glm::dvec3 b) {
    const auto ab = b - a;
    const double len = glm::dot(ab, ab);
    const double t = len > 0 ? std::clamp(glm::dot(p - a, ab) / len, 0.0, 1.0) : 0.0;
    return glm::length(p - (a + ab * t));
}

// Closest point on a triangle after Ericson, Real-Time Collision Detection 5.1.5.
inline double distance(glm::dvec3 p, glm::dvec3 a, glm::dvec3 b, glm::dvec3 c) {
    const auto ab = b - a, ac = c - a, ap = p - a;
    const double d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0 && d2 <= 0)
        return glm::length(ap);
    const auto bp = p - b;
    const double d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0 && d4 <= d3)
        return glm::length(bp);
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0)
        return glm::length(p - (a + ab * (d1 / (d1 - d3))));
    const auto cp = p - c;
    const double d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0 && d5 <= d6)
        return glm::length(cp);
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0)
        return glm::length(p - (a + ac * (d2 / (d2 - d6))));
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0)
        return glm::length(p - (b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)))));
    const double sum = va + vb + vc;
    if (!(sum > 0) || !std::isfinite(sum)) // Collinear corners
        return (std::min)({segment(p, a, b), segment(p, b, c), segment(p, c, a)});
    return glm::length(p - (a + ab * (vb / sum) + ac * (vc / sum)));
}

struct Edge {
    std::uint32_t a, b, tri;
};
struct Candidate {
    double cost;
    std::uint32_t from, to;
};

// Everything a retry must roll back.
struct State {
    std::vector<std::uint32_t> next, tris, section, perSection;
    std::vector<Quadric> quadric;
    std::size_t alive = 0;
};

// Half-edge collapse on welded positions. A position may hold several
// attribute wedges. A collapse maps every wedge to exactly one wedge of the
// target so seams, hard edges and material borders stay consistent.
struct Work {
    std::span<const Vertex> vertices;
    std::vector<std::uint32_t> pos, wedgeStart, wedge, posVertex, usedPositions;
    std::vector<glm::dvec3> point;
    State state;
    std::size_t minimum = 1;
    double cosTurn = 0;
    bool lockBorders = false, guarded = false;

    std::vector<std::uint32_t> ringStart, ring, fill, mark, seen, killed;
    std::vector<std::uint8_t> locked, constraints, dirty, pinned;
    std::vector<std::uint32_t> strays; // Positions the last measure() found beyond its limit.
    std::vector<std::array<std::uint32_t, 2>> neighbor;
    std::vector<Edge> edges;
    std::vector<Candidate> candidates;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> wedgeMap;
    std::uint32_t stamp = 0;

    [[nodiscard]] std::uint32_t at(std::uint32_t t, std::uint32_t c) const { return state.tris[3 * t + c]; }
    [[nodiscard]] std::uint32_t place(std::uint32_t t, std::uint32_t c) const { return pos[at(t, c)]; }
    [[nodiscard]] std::uint32_t corner(std::uint32_t t, std::uint32_t p) const {
        for (std::uint32_t c = 0; c < 3; ++c)
            if (place(t, c) == p)
                return c;
        return 3;
    }
    [[nodiscard]] std::span<const std::uint32_t> around(std::uint32_t p) const {
        return {ring.data() + ringStart[p], ringStart[p + 1] - ringStart[p]};
    }
    std::uint32_t fresh() {
        if (++stamp == 0) {
            std::ranges::fill(mark, 0u);
            std::ranges::fill(seen, 0u);
            stamp = 1;
        }
        return stamp;
    }
    std::uint32_t find(std::uint32_t v) {
        auto root = v;
        while (state.next[root] != none)
            root = state.next[root];
        while (state.next[v] != none)
            v = std::exchange(state.next[v], root);
        return root;
    }

    void rings() {
        const auto count = point.size(), triangles = state.section.size();
        ringStart.assign(count + 1, 0);
        for (std::size_t t = 0; t < triangles; ++t)
            if (state.section[t] != none)
                for (std::uint32_t c = 0; c < 3; ++c)
                    ++ringStart[pos[state.tris[3 * t + c]] + 1];
        std::partial_sum(ringStart.begin(), ringStart.end(), ringStart.begin());
        ring.resize(ringStart[count]);
        fill.assign(ringStart.begin(), ringStart.end() - 1);
        for (std::uint32_t t = 0; t < triangles; ++t)
            if (state.section[t] != none)
                for (std::uint32_t c = 0; c < 3; ++c)
                    ring[fill[place(t, c)]++] = t;
    }

    void edgePlane(std::uint32_t t, std::uint32_t a, std::uint32_t b) {
        const auto p0 = point[place(t, 0)];
        auto n = glm::cross(point[place(t, 1)] - p0, point[place(t, 2)] - p0);
        const double ln = glm::length(n);
        if (!(ln > 0))
            return;
        n /= ln;
        const auto e = point[b] - point[a];
        auto m = glm::cross(e, n);
        const double lm = glm::length(m);
        if (!(lm > 0))
            return;
        m /= lm;
        const double d = -glm::dot(m, point[a]), weight = 10 * glm::dot(e, e);
        state.quadric[a].plane(m, d, weight);
        state.quadric[b].plane(m, d, weight);
    }

    // Borders, attribute seams and section changes are constraint edges. A
    // position with exactly two may slide along them. Corners, junctions,
    // nonmanifold edges and inconsistent winding stay fixed.
    void topology(bool planes) {
        rings();
        const auto count = point.size();
        const auto triangles = static_cast<std::uint32_t>(state.section.size());
        edges.clear();
        edges.reserve(3 * static_cast<std::size_t>(triangles));
        for (std::uint32_t t = 0; t < triangles; ++t)
            if (state.section[t] != none)
                for (std::uint32_t c = 0; c < 3; ++c) {
                    const auto a = place(t, c), b = place(t, (c + 1) % 3);
                    edges.push_back({(std::min)(a, b), (std::max)(a, b), t});
                }
        std::ranges::sort(edges, [](const Edge& x, const Edge& y) {
            return std::tie(x.a, x.b, x.tri) < std::tie(y.a, y.b, y.tri);
        });
        locked.assign(count, 0);
        constraints.assign(count, 0);
        neighbor.assign(count, {none, none});
        for (std::size_t i = 0, j = 0; i < edges.size(); i = j) {
            for (j = i + 1; j < edges.size() && edges[j].a == edges[i].a && edges[j].b == edges[i].b;)
                ++j;
            const auto a = edges[i].a, b = edges[i].b;
            const auto k = j - i;
            if (k > 2) {
                locked[a] = locked[b] = 1;
                continue;
            }
            bool constraint = k == 1;
            if (k == 2) {
                const auto t1 = edges[i].tri, t2 = edges[i + 1].tri;
                const auto a1 = corner(t1, a), b1 = corner(t1, b), a2 = corner(t2, a), b2 = corner(t2, b);
                if (((a1 + 1) % 3 == b1) == ((a2 + 1) % 3 == b2)) {
                    locked[a] = locked[b] = 1;
                    continue;
                }
                constraint = at(t1, a1) != at(t2, a2) || at(t1, b1) != at(t2, b2) ||
                             state.section[t1] != state.section[t2];
            }
            if (!constraint)
                continue;
            for (auto [x, y] : {std::pair{a, b}, std::pair{b, a}}) {
                if (constraints[x] < 2)
                    neighbor[x][constraints[x]] = y;
                if (constraints[x] < 255)
                    ++constraints[x];
            }
            if (lockBorders && k == 1)
                locked[a] = locked[b] = 1;
            if (planes)
                for (auto e = i; e < j; ++e)
                    edgePlane(edges[e].tri, a, b);
        }
        for (std::size_t p = 0; p < count; ++p)
            if ((constraints[p] != 0 && constraints[p] != 2) || pinned[p])
                locked[p] = 1;
    }

    // Keep the surface around every stray as it is in this state, which was within the limit.
    // Call it on the restored state, so that only the places that failed stop shrinking.
    void pin() {
        rings();
        for (auto x : strays) {
            const auto p = pos[find(posVertex[x])];
            pinned[p] = 1;
            for (auto t : around(p))
                for (std::uint32_t c = 0; c < 3; ++c)
                    pinned[place(t, c)] = 1;
        }
    }

    [[nodiscard]] bool movable(std::uint32_t from, std::uint32_t to) const {
        return !locked[from] &&
               (constraints[from] == 0 || neighbor[from][0] == to || neighbor[from][1] == to);
    }

    [[nodiscard]] std::uint32_t mapped(std::uint32_t w) const {
        for (const auto& [from, to] : wedgeMap)
            if (from == w)
                return to;
        return none;
    }

    bool collapse(std::uint32_t from, std::uint32_t to) {
        const auto star = around(from);
        wedgeMap.clear();
        killed.clear();
        for (auto t : star) {
            const auto w = at(t, corner(t, from));
            auto it = std::ranges::find(wedgeMap, w, &std::pair<std::uint32_t, std::uint32_t>::first);
            if (it == wedgeMap.end()) {
                wedgeMap.emplace_back(w, none);
                it = wedgeMap.end() - 1;
            }
            const auto ct = corner(t, to);
            if (ct == 3)
                continue;
            killed.push_back(t);
            const auto q = at(t, ct);
            if (it->second == none)
                it->second = q;
            else if (it->second != q)
                return false; // One wedge would need two different targets.
        }
        if (killed.empty() || killed.size() == star.size() || state.alive < minimum + killed.size())
            return false;
        for (const auto& entry : wedgeMap)
            if (entry.second == none)
                return false; // This attribute region never touches the target.
        for (auto t : killed) {
            const auto s = state.section[t];
            const auto lost = std::ranges::count_if(killed, [&](auto u) { return state.section[u] == s; });
            if (state.perSection[s] <= static_cast<std::uint32_t>(lost))
                return false;
            // The opposite corner must keep a triangle or its vertices lose their surface.
            for (std::uint32_t c = 0; c < 3; ++c) {
                const auto p = place(t, c);
                if (p != from && p != to && std::ranges::none_of(around(p), [&](auto u) {
                        return state.section[u] != none && corner(u, p) != 3 &&
                               (corner(u, from) == 3 || corner(u, to) == 3);
                    }))
                    return false;
            }
        }
        // Link condition. Shared neighbours must be exactly the opposite corners.
        const auto now = fresh();
        for (auto t : star)
            for (std::uint32_t c = 0; c < 3; ++c)
                if (const auto p = place(t, c); p != from)
                    mark[p] = now;
        std::size_t common = 0;
        for (auto t : around(to))
            for (std::uint32_t c = 0; c < 3; ++c)
                if (const auto p = place(t, c); p != to && mark[p] == now && seen[p] != now) {
                    seen[p] = now;
                    ++common;
                }
        if (common != killed.size())
            return false;
        const auto target = point[to];
        for (auto t : star) {
            if (corner(t, to) != 3)
                continue;
            const auto cf = corner(t, from), c1 = (cf + 1) % 3, c2 = (cf + 2) % 3;
            const auto pb = point[place(t, c1)], pc = point[place(t, c2)];
            const auto before = glm::cross(pb - point[from], pc - point[from]);
            const auto after = glm::cross(pb - target, pc - target);
            const double lb = glm::length(before), la = glm::length(after);
            if (!(la > 0) || la < 1e-6 * lb || (lb > 0 && glm::dot(before, after) < cosTurn * lb * la))
                return false;
            // Float positions on a slanted straight border are not exactly
            // collinear. Never create a needle that is only rounding noise.
            const auto eb = pb - target, ec = pc - target, bc = pc - pb;
            if (la < lb && la < 1e-4 * (std::max)({glm::dot(eb, eb), glm::dot(ec, ec), glm::dot(bc, bc)}))
                return false;
            const auto uv = [&](std::uint32_t v) { return glm::dvec2(vertices[v].uv); };
            const auto ub = uv(at(t, c1)), uc = uv(at(t, c2)), ua = uv(at(t, cf)), uq = uv(mapped(at(t, cf)));
            const auto cross2 = [](glm::dvec2 e, glm::dvec2 f) { return e.x * f.y - e.y * f.x; };
            const double was = cross2(ub - ua, uc - ua), will = cross2(ub - uq, uc - uq);
            // Collinear float UVs leave a tiny area of either sign. Treat areas
            // within rounding error as folded unless they were that small before.
            const auto top = glm::max(glm::abs(uq), glm::max(glm::abs(ub), glm::abs(uc)));
            const double noise = 4.0 * std::numeric_limits<float>::epsilon() * (std::max)(top.x, top.y) *
                                 (glm::length(ub - uq) + glm::length(uc - uq));
            if (std::abs(was) > 1e-12 &&
                ((will > 0) != (was > 0) || std::abs(will) < (std::min)(noise, std::abs(was))))
                return false; // UV fold
            const auto b = place(t, c1), c = place(t, c2);
            for (auto u : around(to))
                if (corner(u, b) != 3 && corner(u, c) != 3)
                    return false; // Duplicate face
        }
        for (auto t : star)
            for (std::uint32_t c = 0; c < 3; ++c)
                dirty[place(t, c)] = 1;
        for (auto t : star) {
            if (corner(t, to) != 3) {
                --state.perSection[state.section[t]];
                state.section[t] = none;
                --state.alive;
            } else {
                const auto cf = corner(t, from);
                state.tris[3 * t + cf] = mapped(at(t, cf));
            }
        }
        state.quadric[to] += state.quadric[from];
        for (const auto& [w, q] : wedgeMap)
            state.next[w] = q;
        for (auto i = wedgeStart[from]; i < wedgeStart[from + 1]; ++i)
            if (state.next[wedge[i]] == none)
                state.next[wedge[i]] = wedgeMap.front().second;
        return true;
    }

    // How far a border, seam or section line moves when its vertex collapses.
    // The averaged quadric cost dilutes as area accumulates, so corners need
    // this undiluted bound. Straight lines cost nothing.
    [[nodiscard]] double lineShift(std::uint32_t from, std::uint32_t to) const {
        if (constraints[from] != 2)
            return 0;
        const auto other = neighbor[from][0] == to ? neighbor[from][1] : neighbor[from][0];
        return segment(point[from], point[other], point[to]);
    }

    // Collapse an independent set in cost order, then rebuild adjacency.
    std::size_t pass(std::size_t target, double guard) {
        const double guard2 = guard * guard;
        topology(false);
        candidates.clear();
        guarded = false;
        for (std::size_t i = 0, j = 0; i < edges.size(); i = j) {
            for (j = i + 1; j < edges.size() && edges[j].a == edges[i].a && edges[j].b == edges[i].b;)
                ++j;
            if (j - i > 2)
                continue;
            Candidate best{std::numeric_limits<double>::infinity(), none, none};
            for (auto [from, to] : {std::pair{edges[i].a, edges[i].b}, std::pair{edges[i].b, edges[i].a}}) {
                if (!movable(from, to))
                    continue;
                auto q = state.quadric[from];
                q += state.quadric[to];
                if (!(q.area > 0))
                    continue;
                const double cost = (std::max)(0.0, q(point[to])) / q.area;
                if (!(cost <= guard2) || lineShift(from, to) > guard) {
                    guarded = true;
                    continue;
                }
                // Prefer short edges in flat regions, where every cost is near zero.
                const auto e = point[to] - point[from];
                const double order = cost + 1e-6 * glm::dot(e, e);
                if (order < best.cost)
                    best = {order, from, to};
            }
            if (best.from != none)
                candidates.push_back(best);
        }
        std::ranges::sort(candidates, [](const Candidate& x, const Candidate& y) {
            return std::tie(x.cost, x.from, x.to) < std::tie(y.cost, y.from, y.to);
        });
        dirty.assign(point.size(), 0);
        std::size_t done = 0;
        for (const auto& c : candidates) {
            if (state.alive <= target)
                break;
            if (!dirty[c.from] && !dirty[c.to] && collapse(c.from, c.to))
                ++done;
        }
        std::size_t out = 0;
        for (std::size_t t = 0; t < state.section.size(); ++t)
            if (state.section[t] != none) {
                for (std::size_t c = 0; c < 3; ++c)
                    state.tris[3 * out + c] = state.tris[3 * t + c];
                state.section[out++] = state.section[t];
            }
        state.tris.resize(3 * out);
        state.section.resize(out);
        return done;
    }

    // Later collapses can pull the triangles around a representative away from
    // the vertices it absorbed. Walk over adjacent triangles while they get
    // closer. The walk stays on the connected surface, so a nearby unrelated
    // sheet never hides a deviation, and every stop is an upper bound on the
    // distance to the level. Vertices within the limit and the current maximum
    // need no walk.
    double measure(double limit) {
        rings();
        strays.clear();
        double worst = 0;
        for (auto x : usedPositions) {
            double best = std::numeric_limits<double>::infinity();
            std::uint32_t nearest = none;
            const auto visit = [&](std::uint32_t p) {
                bool closer = false;
                for (auto t : around(p)) {
                    const double d =
                        distance(point[x], point[place(t, 0)], point[place(t, 1)], point[place(t, 2)]);
                    if (d < best) {
                        best = d;
                        nearest = t;
                        closer = true;
                    }
                }
                return closer;
            };
            visit(pos[find(posVertex[x])]);
            if (nearest == none)
                return best; // No surface represents this vertex. Reject the level.
            for (bool closer = true; closer && best > (std::min)(worst, limit);) {
                closer = false;
                const std::array corners{place(nearest, 0), place(nearest, 1), place(nearest, 2)};
                for (auto p : corners)
                    if (visit(p))
                        closer = true;
            }
            if (best > limit)
                strays.push_back(x);
            worst = (std::max)(worst, best);
        }
        return worst;
    }
};
} // namespace lod_detail

// Generate a chain of nested levels by quadric-ordered half-edge collapse.
// Throws std::invalid_argument for invalid input or settings. Fragile or
// constrained meshes return fewer levels with the reason in LodChain::stop.
[[nodiscard]] inline LodChain generateLods(Geometry geometry, std::span<const std::uint32_t> sections = {},
                                           const LodSettings& settings = {}) {
    using namespace lod_detail;
    check(settings.levels >= 1 && settings.levels <= lodLevelLimit && settings.ratio >= .05f &&
              settings.ratio <= .95f && settings.minTriangles >= 1 && settings.maxError > 0 &&
              settings.maxError <= 1 && settings.maxFaceTurn > 0 &&
              settings.maxFaceTurn < std::numbers::pi_v<float>,
          "Invalid LOD settings");
    auto& vertices = geometry.vertices;
    auto& indices = geometry.indices;
    if (indices.empty()) {
        mesh_detail::sizes(vertices.size(), vertices.size());
        indices.resize(vertices.size());
        std::iota(indices.begin(), indices.end(), 0u);
    }
    mesh_detail::sizes(vertices.size(), indices.size());
    for (const auto& v : vertices) {
        mesh_detail::attributes(v);
        mesh_detail::frame(v);
    }
    for (auto i : indices)
        check(i < vertices.size(), "Out-of-range mesh index");
    std::vector<std::uint32_t> counts(sections.begin(), sections.end());
    if (counts.empty())
        counts.push_back(static_cast<std::uint32_t>(indices.size()));
    check(counts.size() <= mesh_detail::drawLimit / settings.levels,
          "Too many mesh sections for the LOD levels");
    std::size_t covered = 0;
    for (auto c : counts) {
        check(c && c % 3 == 0 && c <= indices.size() - covered, "Invalid mesh section index count");
        covered += c;
    }
    check(covered == indices.size(), "Mesh sections must cover the entire index buffer");

    const auto vertexCount = vertices.size();
    LodChain chain;
    chain.sectionCount = static_cast<std::uint32_t>(counts.size());
    chain.sections = counts;
    {
        LodLevel base;
        base.indexCount = static_cast<std::uint32_t>(indices.size());
        base.triangles = base.indexCount / 3;
        base.remap.resize(vertexCount);
        std::iota(base.remap.begin(), base.remap.end(), 0u);
        chain.levels.push_back(std::move(base));
    }
    std::vector<std::uint8_t> used(vertexCount);
    for (auto i : indices)
        used[i] = 1;
    glm::dvec3 lo(std::numeric_limits<double>::infinity()), hi(-std::numeric_limits<double>::infinity());
    for (std::size_t v = 0; v < vertexCount; ++v)
        if (used[v]) {
            lo = glm::min(lo, glm::dvec3(vertices[v].position));
            hi = glm::max(hi, glm::dvec3(vertices[v].position));
        }
    const auto center = (lo + hi) * .5;
    double radius = 0;
    for (std::size_t v = 0; v < vertexCount; ++v)
        if (used[v])
            radius = (std::max)(radius, glm::length(glm::dvec3(vertices[v].position) - center));
    chain.center = glm::vec3(center);
    chain.radius = static_cast<float>(radius);
    const auto done = [&](LodStop stop) {
        chain.stop = stop;
        chain.geometry = std::move(geometry);
        return std::move(chain);
    };
    if (settings.levels == 1)
        return done(LodStop::levels);

    Work w;
    w.vertices = vertices;
    w.cosTurn = std::cos(static_cast<double>(settings.maxFaceTurn));
    w.lockBorders = settings.lockBorders;
    w.minimum = settings.minTriangles;
    // Weld bitwise duplicates, then group the survivors by position.
    std::vector<std::uint32_t> rep(vertexCount);
    {
        std::unordered_map<std::array<std::uint32_t, 16>, std::uint32_t, WordsHash> same;
        same.reserve(vertexCount);
        for (std::uint32_t v = 0; v < vertexCount; ++v) {
            rep[v] = v;
            if (!used[v])
                continue;
            std::array<std::uint32_t, 16> key;
            static_assert(sizeof(key) == sizeof(Vertex));
            std::memcpy(key.data(), &vertices[v], sizeof(Vertex));
            rep[v] = same.try_emplace(key, v).first->second;
        }
    }
    w.pos.assign(vertexCount, none);
    {
        std::unordered_map<std::array<std::uint32_t, 3>, std::uint32_t, WordsHash> places;
        places.reserve(vertexCount);
        for (std::uint32_t v = 0; v < vertexCount; ++v) {
            if (!used[v] || rep[v] != v)
                continue;
            std::array<std::uint32_t, 3> key;
            for (int a = 0; a < 3; ++a) {
                const float coordinate = vertices[v].position[a] + 0.f; // Fold -0 into +0
                std::memcpy(&key[a], &coordinate, sizeof(float));
            }
            const auto [it, added] = places.try_emplace(key, static_cast<std::uint32_t>(w.point.size()));
            if (added)
                w.point.emplace_back(vertices[v].position);
            w.pos[v] = it->second;
        }
        for (std::uint32_t v = 0; v < vertexCount; ++v)
            if (used[v])
                w.pos[v] = w.pos[rep[v]];
    }
    const auto positions = w.point.size();
    w.wedgeStart.assign(positions + 1, 0);
    for (std::uint32_t v = 0; v < vertexCount; ++v)
        if (used[v] && rep[v] == v)
            ++w.wedgeStart[w.pos[v] + 1];
    std::partial_sum(w.wedgeStart.begin(), w.wedgeStart.end(), w.wedgeStart.begin());
    w.wedge.resize(w.wedgeStart.back());
    {
        std::vector<std::uint32_t> slot(w.wedgeStart.begin(), w.wedgeStart.end() - 1);
        for (std::uint32_t v = 0; v < vertexCount; ++v)
            if (used[v] && rep[v] == v)
                w.wedge[slot[w.pos[v]]++] = v;
    }
    // Zero-area triangles with repeated positions stay in level 0 only.
    auto& state = w.state;
    state.perSection.assign(counts.size(), 0);
    state.tris.reserve(indices.size());
    state.section.reserve(indices.size() / 3);
    w.posVertex.assign(positions, none);
    for (std::size_t i = 0, s = 0, end = counts[0]; i < indices.size(); i += 3) {
        while (i >= end)
            end += counts[++s];
        const auto a = rep[indices[i]], b = rep[indices[i + 1]], c = rep[indices[i + 2]];
        if (w.pos[a] == w.pos[b] || w.pos[b] == w.pos[c] || w.pos[a] == w.pos[c])
            continue;
        state.tris.insert(state.tris.end(), {a, b, c});
        state.section.push_back(static_cast<std::uint32_t>(s));
        ++state.perSection[s];
        for (auto v : {a, b, c})
            if (w.posVertex[w.pos[v]] == none) {
                w.posVertex[w.pos[v]] = v;
                w.usedPositions.push_back(w.pos[v]);
            }
    }
    state.alive = state.section.size();
    if (std::ranges::any_of(state.perSection, [](auto n) { return n == 0; }))
        return done(LodStop::fragile);
    state.next.assign(vertexCount, none);
    state.quadric.assign(positions, {});
    for (std::uint32_t t = 0; t < state.alive; ++t) {
        const auto p0 = w.point[w.place(t, 0)];
        auto n = glm::cross(w.point[w.place(t, 1)] - p0, w.point[w.place(t, 2)] - p0);
        const double length = glm::length(n);
        if (!(length > 0))
            continue;
        n /= length;
        const double d = -glm::dot(n, p0), area = length * .5;
        for (std::uint32_t c = 0; c < 3; ++c) {
            auto& q = state.quadric[w.place(t, c)];
            q.plane(n, d, area);
            q.area += area;
        }
    }
    w.pinned.assign(positions, 0);
    w.mark.assign(positions, 0);
    w.seen.assign(positions, 0);
    w.topology(true);

    const double limit = static_cast<double>(settings.maxError) * radius;
    LodStop stop = LodStop::levels;
    for (std::uint32_t level = 1; level < settings.levels; ++level) {
        const auto current = state.alive;
        if (current <= settings.minTriangles) {
            stop = LodStop::minimum;
            break;
        }
        const auto target =
            (std::max)(static_cast<std::size_t>(settings.minTriangles),
                       static_cast<std::size_t>(static_cast<double>(current) * settings.ratio));
        const auto saved = state;
        bool accepted = false;
        double error = 0, guard = limit;
        LodStop failure = LodStop::noProgress;
        // A level can fail in a few places only. Hold those still and let the rest shrink. When many
        // places fail, or holding them blocks the level, the cost limit is too loose for all of them.
        const auto held = w.pinned;
        for (int attempt = 0, tighter = 0; attempt < 12 && !accepted; ++attempt) {
            for (int round = 0; round < 256 && state.alive > target; ++round)
                if (!w.pass(target, guard))
                    break;
            // Round the 10% up so a tiny mesh cannot pass without any change.
            const bool enough = state.alive <= target || state.alive + (current + 9) / 10 <= current;
            if (enough) {
                error = w.measure(limit);
                accepted = error <= limit;
            }
            if (accepted)
                break;
            failure = enough || attempt || w.guarded ? LodStop::errorLimit : LodStop::noProgress;
            const bool local = enough && w.strays.size() * 50 <= w.usedPositions.size();
            state = saved;
            if (local) {
                w.pin();
                continue;
            }
            const bool pins = w.pinned != held;
            w.pinned = held;
            if ((!enough && !pins) || ++tighter > 2)
                break;
            guard *= .25;
        }
        if (!accepted) {
            state = saved;
            stop = failure;
            break;
        }
        if (3 * state.alive > mesh_detail::indexLimit - indices.size()) {
            state = saved;
            stop = LodStop::fragile;
            break;
        }
        LodLevel out;
        out.firstIndex = static_cast<std::uint32_t>(indices.size());
        out.indexCount = static_cast<std::uint32_t>(3 * state.alive);
        out.triangles = static_cast<std::uint32_t>(state.alive);
        auto e = static_cast<float>(error);
        if (static_cast<double>(e) < error)
            e = std::nextafter(e, std::numeric_limits<float>::infinity());
        out.error = (std::max)(e, chain.levels.back().error);
        // Section-major order inside the level, stable within each section.
        std::vector<std::size_t> start(counts.size() + 1, 0);
        for (auto s : state.section)
            ++start[s + 1];
        std::partial_sum(start.begin(), start.end(), start.begin());
        indices.resize(indices.size() + out.indexCount);
        for (std::size_t t = 0; t < state.section.size(); ++t) {
            const auto at = out.firstIndex + 3 * start[state.section[t]]++;
            for (std::size_t c = 0; c < 3; ++c)
                indices[at + c] = state.tris[3 * t + c];
        }
        for (auto n : state.perSection)
            chain.sections.push_back(3 * n);
        // Representatives that lost every triangle fall back to a live wedge at the same position.
        std::vector<std::uint8_t> referenced(vertexCount);
        for (auto v : state.tris)
            referenced[v] = 1;
        std::vector<std::uint32_t> live(positions, none);
        for (std::uint32_t v = 0; v < vertexCount; ++v)
            if (referenced[v] && live[w.pos[v]] == none)
                live[w.pos[v]] = v;
        out.remap.resize(vertexCount);
        for (std::uint32_t v = 0; v < vertexCount; ++v) {
            if (!used[v]) {
                out.remap[v] = v;
                continue;
            }
            auto r = w.find(rep[v]);
            if (!referenced[r] && live[w.pos[r]] != none)
                r = live[w.pos[r]];
            out.remap[v] = r;
        }
        chain.levels.push_back(std::move(out));
    }
    return done(stop);
}

// Places one LOD chain with one material per original section, repeated for
// every level. Pass the result to MeshBuilder::mesh.
[[nodiscard]] inline std::vector<MeshBuilder::MaterialId>
lodMaterials(const LodChain& chain, std::span<const MeshBuilder::MaterialId> perSection) {
    mesh_detail::check(perSection.size() == chain.sectionCount &&
                           chain.sections.size() == chain.levels.size() * chain.sectionCount,
                       "Supply one material per LOD section");
    std::vector<MeshBuilder::MaterialId> out;
    out.reserve(chain.sections.size());
    for (std::size_t l = 0; l < chain.levels.size(); ++l)
        out.insert(out.end(), perSection.begin(), perSection.end());
    return out;
}
[[nodiscard]] inline std::vector<MeshBuilder::MaterialId>
lodMaterials(const LodChain& chain, const MeshBuilder::MaterialId& finish) {
    return lodMaterials(chain, std::span(&finish, 1));
}

// Read-only after construction and add calls. Several views may select from
// one set concurrently. The scene must outlive the set. Rebuild it after
// node or draw topology changes.
class LodSet {
  public:
    struct Group {
        std::uint32_t node = 0, firstDraw = 0, levels = 1, sections = 1;
        glm::vec3 center{0}; // local bounding sphere of level 0 draws
        float radius = 0;
        std::array<float, lodLevelLimit> error{};
        std::array<std::uint32_t, lodLevelLimit> triangles{};
    };

    explicit LodSet(const Scene& scene) : source(scene) {
        const auto nodes = scene.nodes.size(), draws = scene.draws.size();
        mesh_detail::check(draws < lod_detail::none, "Too many draws for LOD selection");
        first.assign(nodes, lod_detail::none);
        count.assign(nodes, 0);
        for (std::uint32_t id = 0; id < draws; ++id) {
            const auto node = scene.draws[id].node;
            mesh_detail::check(node < nodes, "Invalid scene draw");
            if (first[node] == lod_detail::none)
                first[node] = id;
            ++count[node];
        }
        drawGroup.assign(draws, lod_detail::none);
        drawLevel.assign(draws, 0);
    }
    LodSet(Scene&&) = delete;
    LodSet(const LodSet&) = delete;
    LodSet& operator=(const LodSet&) = delete;

    // The node must own exactly levels × sections consecutive draws in chain
    // order, as MeshBuilder::mesh creates with lodMaterials. Returns the group.
    std::uint32_t add(std::uint32_t node, const LodChain& chain) {
        using mesh_detail::check;
        checkTopology();
        check(node < first.size(), "Unknown LOD node");
        const auto levels = chain.levels.size(), sections = static_cast<std::size_t>(chain.sectionCount);
        check(levels >= 1 && levels <= lodLevelLimit && sections >= 1 &&
                  chain.sections.size() == levels * sections,
              "Invalid LOD chain");
        for (std::size_t l = 0; l < levels; ++l) {
            const auto e = chain.levels[l].error;
            check(std::isfinite(e) && e >= 0 && (l == 0 || e >= chain.levels[l - 1].error),
                  "LOD errors must be finite and nondecreasing");
        }
        const auto total = levels * sections;
        check(count[node] == total, "Place LOD geometry with lodMaterials, one draw per level and section");
        const auto begin = first[node];
        for (std::size_t i = 0; i < total; ++i) {
            const auto& d = source.draws[begin + i];
            check(d.node == node && d.indexCount == chain.sections[i],
                  "LOD draws must follow the chain order");
            check(drawGroup[begin + i] == lod_detail::none, "Node already has LOD levels");
        }
        Group g;
        g.node = node;
        g.firstDraw = begin;
        g.levels = static_cast<std::uint32_t>(levels);
        g.sections = static_cast<std::uint32_t>(sections);
        glm::vec3 lo = source.draws[begin].minimum, hi = source.draws[begin].maximum;
        for (std::size_t s = 1; s < sections; ++s) {
            lo = glm::min(lo, source.draws[begin + s].minimum);
            hi = glm::max(hi, source.draws[begin + s].maximum);
        }
        check(mesh_detail::finite(lo) && mesh_detail::finite(hi) && glm::all(glm::lessThanEqual(lo, hi)),
              "Invalid LOD draw bounds");
        g.center = (lo + hi) * .5f;
        g.radius = glm::length(hi - lo) * .5f;
        for (std::size_t l = 0; l < levels; ++l) {
            g.error[l] = chain.levels[l].error;
            g.triangles[l] = chain.levels[l].triangles;
        }
        const auto id = static_cast<std::uint32_t>(list.size());
        for (std::size_t i = 0; i < total; ++i) {
            drawGroup[begin + i] = id;
            drawLevel[begin + i] = static_cast<std::uint8_t>(i / sections);
        }
        list.push_back(g);
        return id;
    }

    [[nodiscard]] std::span<const Group> groups() const { return list; }
    [[nodiscard]] const Scene& scene() const { return source; }
    // Group of a draw, or UINT32_MAX for a draw outside any chain.
    [[nodiscard]] std::uint32_t group(unsigned draw) const {
        return draw < drawGroup.size() ? drawGroup[draw] : lod_detail::none;
    }
    [[nodiscard]] std::uint32_t level(unsigned draw) const {
        return draw < drawLevel.size() ? drawLevel[draw] : 0;
    }
    void checkTopology() const {
        if (source.draws.size() != drawGroup.size() || source.nodes.size() != first.size())
            throw std::invalid_argument("Rebuild LodSet after scene topology changes");
    }

  private:
    const Scene& source;
    std::vector<Group> list;
    std::vector<std::uint32_t> first, count, drawGroup;
    std::vector<std::uint8_t> drawLevel;
};

struct LodSelection {
    float pixelError = 1;    // allowed projected deviation in pixels, (0, 10000]
    float hysteresis = .25f; // coarsen only below pixelError × (1 − hysteresis), [0, 0.9]
    std::uint32_t minLevel = 0, maxLevel = lodLevelLimit - 1;
};

struct LodStats {
    std::uint32_t groups = 0, switches = 0;
    std::uint64_t triangles = 0; // selected triangles over all groups
    std::array<std::uint32_t, lodLevelLimit> levels{};
    float worstPixels = 0; // largest projected error of a selected level
};

// Selection state for one view. Keep one per camera, viewport or player.
// Coarsening waits for the hysteresis band. Refinement is immediate.
class LodView {
  public:
    explicit LodView(LodSelection selection = {}) { select(selection); }

    void select(const LodSelection& s) {
        mesh_detail::check(s.pixelError > 0 && s.pixelError <= 10000 && s.hysteresis >= 0 &&
                               s.hysteresis <= .9f && s.minLevel <= s.maxLevel && s.maxLevel < lodLevelLimit,
                           "Invalid LOD selection");
        options = s;
    }
    [[nodiscard]] const LodSelection& selection() const { return options; }
    // The next update ignores the previous levels, e.g. after a camera cut.
    void reset() { restart = true; }

    // World(group) returns the placement used this frame. Any finite view
    // projection works, perspective or orthographic, jittered or not.
    template <class World>
    void update(const LodSet& set, const glm::mat4& viewProjection, glm::vec2 viewport, World&& world) {
        using mesh_detail::check;
        set.checkTopology();
        for (int i = 0; i < 4; ++i)
            check(mesh_detail::finite(viewProjection[i]), "Non-finite LOD view projection");
        check(viewport.x > 0 && viewport.y > 0 && viewport.x <= 65536 && viewport.y <= 65536,
              "Invalid LOD viewport");
        if (owner != &set) {
            owner = &set;
            chosen.clear();
            projected.clear();
        }
        const auto groups = set.groups();
        chosen.resize(groups.size(), lod_detail::unset);
        projected.resize(groups.size(), 0);
        const glm::dmat4 m(viewProjection);
        const auto row = [&](int i) { return glm::dvec3(m[0][i], m[1][i], m[2][i]); };
        const double scale =
            (std::max)(glm::length(row(0)) * viewport.x, glm::length(row(1)) * viewport.y) * .5;
        const glm::dvec4 depthRow(row(3), m[3][3]);
        const double depthSpread = glm::length(row(3));
        const double limit = options.pixelError,
                     coarsen = limit * (1 - static_cast<double>(options.hysteresis));
        LodStats s;
        s.groups = static_cast<std::uint32_t>(groups.size());
        for (std::uint32_t i = 0; i < groups.size(); ++i) {
            const auto& g = groups[i];
            const glm::dmat4 placed(world(i));
            for (int c = 0; c < 4; ++c)
                check(mesh_detail::finite(placed[c]), "Non-finite LOD world transform");
            const auto center = glm::dvec3(placed * glm::dvec4(glm::dvec3(g.center), 1));
            // Gershgorin bound on the largest stretch. Exact for rotation and
            // axis scale, conservative when a parent introduces shear.
            const glm::dmat3 axes(placed);
            const auto gram = glm::transpose(axes) * axes;
            double stretch = 0;
            for (int c = 0; c < 3; ++c)
                stretch =
                    (std::max)(stretch, std::abs(gram[c].x) + std::abs(gram[c].y) + std::abs(gram[c].z));
            stretch = std::sqrt(stretch);
            const double w = glm::dot(depthRow, glm::dvec4(center, 1)),
                         spread = depthSpread * g.radius * stretch;
            // Use the nearest clip depth of the bounding sphere. A sphere that
            // crosses the eye plane has no finite bound and takes the finest level.
            const double depth = w - spread > 0 ? w - spread : w + spread < 0 ? -(w + spread) : 0;
            const auto pixels = [&](std::uint32_t l) {
                const double e = static_cast<double>(g.error[l]) * stretch * scale;
                return e <= 0 ? 0.0 : depth > 0 ? e / depth : std::numeric_limits<double>::infinity();
            };
            const auto last = g.levels - 1;
            const auto lo = (std::min)(options.minLevel, last), hi = (std::min)(options.maxLevel, last);
            auto target = lo;
            for (auto l = lo + 1; l <= hi && pixels(l) <= limit; ++l)
                target = l;
            auto level = target;
            const auto previous = chosen[i];
            if (previous != lod_detail::unset && !restart) {
                const auto now = std::clamp<std::uint32_t>(previous, lo, hi);
                level = now;
                if (target < now)
                    level = target;
                else
                    for (auto l = now + 1; l <= target && pixels(l) <= coarsen; ++l)
                        level = l;
                s.switches += level != previous;
            }
            chosen[i] = static_cast<std::uint8_t>(level);
            projected[i] = static_cast<float>(pixels(level));
            s.triangles += g.triangles[level];
            ++s.levels[level];
            s.worstPixels = (std::max)(s.worstPixels, projected[i]);
        }
        restart = false;
        summary = s;
    }

    // Uses the scene's node world matrices.
    void update(const LodSet& set, const glm::mat4& viewProjection, glm::vec2 viewport) {
        update(set, viewProjection, viewport, [&](std::uint32_t g) -> const glm::mat4& {
            return set.scene().nodes[set.groups()[g].node].world;
        });
    }
    // Uses Perspective::projection, so an orthographic camera selects by its
    // orthographic scale and ignores distance.
    void update(const LodSet& set, const Perspective& camera, unsigned width, unsigned height) {
        update(set, camera.projection() * camera.view(), glm::vec2(width, height));
    }

    // Selected level, 0 before the first update.
    [[nodiscard]] std::uint32_t level(std::uint32_t group) const {
        return group < chosen.size() && chosen[group] != lod_detail::unset ? chosen[group] : 0;
    }
    // Projected error of the selected level in pixels.
    [[nodiscard]] float pixels(std::uint32_t group) const {
        return group < projected.size() ? projected[group] : 0;
    }
    // True for draws outside any chain and for the selected level's draws.
    [[nodiscard]] bool shows(const LodSet& set, unsigned draw) const {
        const auto g = set.group(draw);
        if (g == lod_detail::none)
            return true;
        return set.level(draw) == (owner == &set ? level(g) : 0);
    }
    [[nodiscard]] const LodStats& stats() const { return summary; }

  private:
    LodSelection options;
    const LodSet* owner = nullptr;
    std::vector<std::uint8_t> chosen;
    std::vector<float> projected;
    LodStats summary;
    bool restart = false;
};

// Wraps another policy. It forwards every call, selects levels in begin with
// the inner world matrices, then hides unselected levels. Hidden levels keep
// their instance history, so a switch never resets motion vectors.
template <class Inner = ScenePolicy> class LodPolicy {
    const LodSet* set;
    LodView* view;
    Inner inner;

  public:
    LodPolicy(const LodSet& lods, LodView& selection, Inner&& wrapped = Inner{})
        : set(&lods), view(&selection), inner(std::forward<Inner>(wrapped)) {}

    void begin(const FrameView& frame, const Frustum& frustum) {
        inner.begin(frame, frustum);
        view->update(*set, frame.viewProjection, glm::vec2(frame.screen), [&](std::uint32_t g) -> glm::mat4 {
            return inner.world(set->scene(), set->groups()[g].firstDraw);
        });
    }
    decltype(auto) world(const Scene& scene, unsigned id) { return inner.world(scene, id); }
    // Present only when the inner policy requests per-draw motion resets.
    [[nodiscard]] std::uint64_t history(const Scene& scene, unsigned id)
        requires requires(Inner& policy) {
            { policy.history(scene, id) } -> std::convertible_to<std::uint64_t>;
        }
    {
        return inner.history(scene, id);
    }
    void configure(unsigned id, const Material& material, DrawStyle& style) {
        inner.configure(id, material, style);
        if (!view->shows(*set, id))
            style.visible = false;
    }
};
LodPolicy(const LodSet&, LodView&) -> LodPolicy<ScenePolicy>;
template <class Inner> LodPolicy(const LodSet&, LodView&, Inner&&) -> LodPolicy<Inner>;
} // namespace engine::render
