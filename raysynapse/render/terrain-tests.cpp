// CPU contracts for heightfield terrain (terrain.hpp). Fixtures are generated here: two hills,
// a terraced courtyard with a sharp step, and an empty grid. Every check has a negative control
// that breaks the property on purpose and shows the same check fails.
#include "renderer.hpp"
#include "terrain.hpp"
#include "terrain-layers.hpp"

#include <array>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <functional>
#include <iostream>
#include <random>
#include <string>

namespace {
using namespace raysynapse::render;

void check(bool value, const std::string& message) {
    if (!value)
        throw std::runtime_error(message);
}
// Expect std::invalid_argument whose message names `field`.
void rejects(const std::function<void()>& operation, const std::string& field) {
    try {
        operation();
    } catch (const std::invalid_argument& e) {
        check(std::string(e.what()).find(field) != std::string::npos,
              "Message \"" + std::string(e.what()) + "\" does not name " + field);
        return;
    }
    throw std::runtime_error("Accepted invalid " + field);
}

struct Grid {
    std::uint32_t columns = 0, rows = 0;
    float spacing = 1;
    glm::vec3 origin{0};
    std::vector<float> metres;
    [[nodiscard]] Heights view() const { return {columns, rows, spacing, origin, metres}; }
};
// Two round hills and a ripple: smooth, but every level has real error.
Grid hills(std::uint32_t n, float spacing, glm::vec3 origin = {-40, 2, -30}) {
    Grid g{n, n, spacing, origin, {}};
    const float size = float(n - 1) * spacing;
    for (std::uint32_t r = 0; r < n; ++r)
        for (std::uint32_t c = 0; c < n; ++c) {
            const float x = float(c) * spacing / size, z = float(r) * spacing / size;
            const auto hill = [&](float cx, float cz, float radius, float top) {
                const float d2 = ((x - cx) * (x - cx) + (z - cz) * (z - cz)) / (radius * radius);
                return top * std::exp(-d2);
            };
            g.metres.push_back(hill(.3f, .35f, .18f, size * .18f) + hill(.7f, .6f, .22f, size * .12f) +
                               size * .004f * std::sin(40 * x) * std::cos(31 * z));
        }
    return g;
}
// Terraces 0.6 m high with a 2.4 m wall down the middle: steps no level can hide.
Grid courtyard(std::uint32_t n = 257, float spacing = .25f) {
    Grid g{n, n, spacing, {-32, 0, -32}, {}};
    for (std::uint32_t r = 0; r < n; ++r)
        for (std::uint32_t c = 0; c < n; ++c) {
            float h = .6f * float(int(r / 37));
            if (c > n / 2)
                h += 2.4f;
            g.metres.push_back(h);
        }
    return g;
}

// Hills with rough detail at every scale from 512 m down to 4 m: the budget case.
Grid rough(std::uint32_t n, float spacing, glm::vec3 origin) {
    auto g = hills(n, spacing, origin);
    std::mt19937 random(3);
    std::uniform_real_distribution<float> unit(0, 1);
    for (int octave = 0; octave < 8; ++octave) {
        const float wavelength = 512.f / float(1 << octave), amplitude = wavelength * .03f;
        for (int wave = 0; wave < 3; ++wave) {
            const float angle = unit(random) * 6.283f, phase = unit(random) * 6.283f;
            const glm::vec2 k = glm::vec2(std::cos(angle), std::sin(angle)) * (6.283f / wavelength);
            for (std::uint32_t r = 0; r < n; ++r)
                for (std::uint32_t c = 0; c < n; ++c)
                    g.metres[std::size_t(r) * n + c] +=
                        amplitude / 3 * std::sin(k.x * float(c) * spacing + k.y * float(r) * spacing + phase);
        }
    }
    return g;
}

using Mesh = std::pair<std::vector<Vertex>, std::vector<std::uint32_t>>;
Mesh mesh(const Terrain& t, TerrainChunk c) {
    Mesh m{std::vector<Vertex>(t.chunkVertices()), std::vector<std::uint32_t>(t.chunkIndices())};
    (void)t.write(c, m.first);
    t.indices(0, m.second);
    return m;
}
std::vector<TerrainChunk> chunks(const Terrain& t, std::uint32_t level) {
    std::vector<TerrainChunk> out;
    for (std::uint32_t r = 0;; ++r) {
        bool any = false;
        for (std::uint32_t c = 0;; ++c) {
            try {
                (void)t.error({level, c, r});
            } catch (const std::invalid_argument&) {
                break;
            }
            out.push_back({level, c, r});
            any = true;
        }
        if (!any)
            break;
    }
    return out;
}

// 1. Every grid vertex of a chunk lies on its sample. Returns the largest error in metres.
float sampleError(const Terrain& t, TerrainChunk c, const std::vector<Vertex>& v) {
    const std::uint32_t Q = t.settings().chunk, step = 1u << c.level, span = Q * step;
    float worst = 0;
    for (std::uint32_t z = 0; z <= Q; ++z)
        for (std::uint32_t x = 0; x <= Q; ++x) {
            const auto col = std::min(c.column * span + x * step, t.columns() - 1);
            const auto row = std::min(c.row * span + z * step, t.rows() - 1);
            const float expected = t.origin().y + t.heights()[std::size_t(row) * t.columns() + col];
            const auto& p = v[z * (Q + 1) + x].position;
            worst = std::max({worst, std::abs(p.y - expected), std::abs(p.x - t.position(col, row).x),
                              std::abs(p.z - t.position(col, row).z)});
        }
    return worst;
}

// 2. Crack check between two chunks that share a grid line. `axis` 0: the line is x = const,
// 1: z = const. Along every finest sample on the shared stretch and between them, the vertical
// gap between the two surfaces must be covered by triangles lying in the line's plane (the
// skirts). Returns the largest uncovered gap in metres.
float crack(const Mesh& a, const Mesh& b, int axis, float line, float from, float to, float step) {
    const int along = axis == 0 ? 2 : 0, across = axis == 0 ? 0 : 2;
    // Surface along the line from a mesh's surface triangles: every triangle edge on the line.
    const auto surface = [&](const Mesh& m, float p) {
        float best = std::numeric_limits<float>::quiet_NaN();
        for (std::size_t i = 0; i < m.second.size(); i += 3)
            for (int e = 0; e < 3; ++e) {
                const auto& u = m.first[m.second[i + e]].position;
                const auto& w = m.first[m.second[i + (e + 1) % 3]].position;
                const auto& third = m.first[m.second[i + (e + 2) % 3]].position;
                if (u[across] != line || w[across] != line || third[across] == line)
                    continue; // Only surface triangles touch the line with exactly one edge.
                const float lo = std::min(u[along], w[along]), hi = std::max(u[along], w[along]);
                if (p < lo || p > hi || hi == lo)
                    continue;
                const float f = (p - u[along]) / (w[along] - u[along]);
                best = u.y + f * (w.y - u.y);
            }
        return best;
    };
    // Vertical intervals covered at p by triangles lying in the plane.
    const auto cover = [&](const Mesh& m, float p, std::vector<glm::vec2>& out) {
        for (std::size_t i = 0; i < m.second.size(); i += 3) {
            const glm::vec3 v[3] = {m.first[m.second[i]].position, m.first[m.second[i + 1]].position,
                                    m.first[m.second[i + 2]].position};
            if (v[0][across] != line || v[1][across] != line || v[2][across] != line)
                continue;
            float lo = std::numeric_limits<float>::max(), hi = -lo;
            for (int e = 0; e < 3; ++e) {
                const auto& u = v[e];
                const auto& w = v[(e + 1) % 3];
                const float l = std::min(u[along], w[along]), h = std::max(u[along], w[along]);
                if (p < l || p > h)
                    continue;
                if (h == l) {
                    lo = std::min({lo, u.y, w.y});
                    hi = std::max({hi, u.y, w.y});
                    continue;
                }
                const float y = u.y + (p - u[along]) / (w[along] - u[along]) * (w.y - u.y);
                lo = std::min(lo, y);
                hi = std::max(hi, y);
            }
            if (lo <= hi)
                out.emplace_back(lo, hi);
        }
    };
    float worst = 0;
    std::vector<glm::vec2> spans;
    for (float p = from; p <= to + step * .25f; p += step * .5f) {
        const float ha = surface(a, p), hb = surface(b, p);
        check(!std::isnan(ha) && !std::isnan(hb), "Crack check found no surface edge on the shared line");
        float lo = std::min(ha, hb);
        const float hi = std::max(ha, hb);
        spans.clear();
        cover(a, p, spans);
        cover(b, p, spans);
        // Sweep up from the lower surface through the covering intervals.
        for (bool grew = true; grew && lo < hi;) {
            grew = false;
            for (const auto s : spans)
                if (s.x <= lo + 1e-5f && s.y > lo) {
                    lo = s.y;
                    grew = true;
                }
        }
        worst = std::max(worst, hi - lo);
    }
    return worst;
}

// Every pair of chunks at levels (a, b) that share a stretch of grid line, both directions.
// Calls `visit(meshA, meshB, axis, line, from, to)`.
void neighbours(const Terrain& t, const std::function<void(const Mesh&, const Mesh&, int, float, float, float)>& visit,
                std::uint32_t& pairs, std::vector<std::uint32_t>& combos) {
    const std::uint32_t Q = t.settings().chunk;
    combos.assign(t.levels() * t.levels(), 0);
    for (std::uint32_t la = 0; la < t.levels(); ++la)
        for (const auto a : chunks(t, la)) {
            const std::uint32_t sa = Q << la;
            const auto ma = mesh(t, a);
            for (std::uint32_t lb = 0; lb < t.levels(); ++lb)
                for (const auto b : chunks(t, lb)) {
                    const std::uint32_t sb = Q << lb;
                    for (int axis = 0; axis < 2; ++axis) {
                        // b lies after a along `axis`, starting at a's far edge.
                        const std::uint32_t aFar = (axis == 0 ? a.column + 1 : a.row + 1) * sa;
                        const std::uint32_t bNear = (axis == 0 ? b.column : b.row) * sb;
                        if (aFar != bNear || aFar >= (axis == 0 ? t.columns() - 1 : t.rows() - 1))
                            continue;
                        const std::uint32_t a0 = (axis == 0 ? a.row : a.column) * sa,
                                            b0 = (axis == 0 ? b.row : b.column) * sb;
                        const std::uint32_t last = (axis == 0 ? t.rows() : t.columns()) - 1;
                        const std::uint32_t from = std::max(a0, b0), to = std::min({a0 + sa, b0 + sb, last});
                        if (from >= to)
                            continue;
                        const auto mb = mesh(t, b);
                        const float line = axis == 0 ? t.position(aFar, 0).x : t.position(0, aFar).z;
                        const float f = axis == 0 ? t.position(0, from).z : t.position(from, 0).x;
                        const float e = axis == 0 ? t.position(0, to).z : t.position(to, 0).x;
                        visit(ma, mb, axis, line, f, e);
                        ++pairs;
                        ++combos[la * t.levels() + lb];
                    }
                }
        }
}

void checkCracks(const Terrain& t, const char* name) {
    std::uint32_t pairs = 0;
    std::vector<std::uint32_t> combos;
    float worst = 0, gap = 0, noSkirt = 0, shortSkirt = 0, shared = 0, levelStep = 0;
    const float step = t.spacing();
    const auto V = std::size_t(t.settings().chunk + 1) * (t.settings().chunk + 1);
    // Normal from central differences over `s` samples, as each level drew them before.
    const auto stepped = [&](std::uint32_t c, std::uint32_t r, std::uint32_t s) {
        const auto H = [&](std::uint32_t x, std::uint32_t z) { return t.heights()[std::size_t(z) * t.columns() + x]; };
        const auto l = std::min(c, s), rr = std::min(t.columns() - 1 - c, s), d = std::min(r, s), u = std::min(t.rows() - 1 - r, s);
        return glm::normalize(glm::vec3(-(H(c + rr, r) - H(c - l, r)) / (float(l + rr) * t.spacing()), 1,
                                        -(H(c, r + u) - H(c, r - d)) / (float(d + u) * t.spacing())));
    };
    // Degrees between unit vectors, from the chord: exact near zero, where acos of a dot is not.
    const auto angle = [](glm::vec3 x, glm::vec3 y) { return 2 * std::asin(std::min(1.f, glm::length(x - y) / 2)) * 57.29578f; };
    neighbours(t, [&](const Mesh& a, const Mesh& b, int axis, float line, float from, float to) {
        worst = std::max(worst, crack(a, b, axis, line, from, to, step));
        // Vertices both chunks draw on the shared line get one normal, so light does not step.
        const auto stepOf = [&](const Mesh& m) {
            return std::uint32_t(std::lround((m.first[1].position.x - m.first[0].position.x) / t.spacing()));
        };
        for (std::size_t i = 0; i < V; ++i) {
            const auto& u = a.first[i];
            if ((axis == 0 ? u.position.x : u.position.z) != line)
                continue;
            for (std::size_t j = 0; j < V; ++j)
                if (b.first[j].position == u.position) {
                    shared = std::max(shared, angle(u.normal, b.first[j].normal));
                    const auto c = std::uint32_t(std::lround((u.position.x - t.origin().x) / t.spacing()));
                    const auto r = std::uint32_t(std::lround((u.position.z - t.origin().z) / t.spacing()));
                    levelStep = std::max(levelStep, angle(stepped(c, r, stepOf(a)), stepped(c, r, stepOf(b))));
                }
        }
        // The gap the skirts must cover: the largest step between the two surfaces.
        auto flat = a, flatB = b;
        const auto V = (t.settings().chunk + 1) * (t.settings().chunk + 1);
        for (auto* m : {&flat, &flatB}) // Missing stitch: skirts with no depth.
            for (std::size_t i = V; i < m->first.size(); ++i) {
                const auto k = (i - V) % (t.settings().chunk + 1), edge = (i - V) / (t.settings().chunk + 1);
                const std::uint32_t Q = t.settings().chunk, row = Q + 1;
                const std::uint32_t top = edge == 0 ? std::uint32_t(k) : edge == 1 ? std::uint32_t(k) * row + Q
                                          : edge == 2 ? Q * row + std::uint32_t(k) : std::uint32_t(k) * row;
                m->first[i].position.y = m->first[top].position.y;
            }
        const float open = crack(flat, flatB, axis, line, from, to, step);
        noSkirt = std::max(noSkirt, open);
        gap = std::max(gap, open);
        // Off by one: the last skirt segment of every edge of both chunks is missing.
        auto cut = a, cutB = b;
        for (auto* m : {&cut, &cutB}) {
            const std::uint32_t Q = t.settings().chunk;
            for (std::uint32_t edge = 0; edge < 4; ++edge) {
                const std::size_t at = 6 * std::size_t(Q) * Q + (std::size_t(edge) * Q + Q - 1) * 12;
                for (std::size_t i = at; i < at + 12; ++i)
                    m->second[i] = m->second[at]; // Degenerate: covers nothing.
            }
        }
        shortSkirt = std::max(shortSkirt, crack(cut, cutB, axis, line, from, to, step));
    }, pairs, combos);
    std::uint32_t covered = 0;
    for (std::uint32_t la = 0; la < t.levels(); ++la)
        for (std::uint32_t lb = 0; lb < t.levels(); ++lb)
            covered += combos[la * t.levels() + lb] > 0;
    std::printf("%s: %u neighbour pairs over %u level combinations of %u; widest gap %.4f m; uncovered %.6f m; "
                "without skirts %.4f m; last segment missing %.4f m; shared vertices' normals within %.4f degrees, "
                "%.2f degrees with each level's own step\n",
                name, pairs, covered, t.levels() * t.levels(), gap, worst, noSkirt, shortSkirt, shared, levelStep);
    check(shared <= 1e-3f, std::string(name) + ": two chunks give a shared vertex different normals");
    check(pairs > 0, std::string(name) + ": no neighbour pairs");
    check(worst <= 1e-4f, std::string(name) + ": a crack between chunks is not covered by a skirt");
    // Negative controls: the same check must see the cracks a broken skirt leaves.
    if (t.levels() > 1) {
        check(noSkirt > 1e-3f, std::string(name) + ": the crack check cannot see a missing stitch");
        check(shortSkirt > 1e-3f, std::string(name) + ": the crack check cannot see an off-by-one skirt");
        check(levelStep > 1, std::string(name) + ": the normal check cannot see normals taken over each level's step");
    }
}

void checkSamples(const Terrain& t, const char* name) {
    float worst = 0;
    std::size_t visited = 0;
    for (std::uint32_t level = 0; level < t.levels(); ++level)
        for (const auto c : chunks(t, level)) {
            const auto m = mesh(t, c);
            worst = std::max(worst, sampleError(t, c, m.first));
            // Every surface triangle faces up.
            for (std::size_t i = 0; i < 6 * std::size_t(t.settings().chunk) * t.settings().chunk; i += 3) {
                const auto a = m.first[m.second[i]].position, b = m.first[m.second[i + 1]].position,
                           d = m.first[m.second[i + 2]].position;
                check(glm::cross(b - a, d - a).y >= 0, std::string(name) + ": a chunk triangle faces down"); // 0: clamped
            }
            ++visited;
            // Frames the device accepts: unit normal, unit orthogonal tangent, handedness.
            for (const auto& v : m.first) {
                const auto tan = glm::vec3(v.tangent);
                check(std::abs(glm::length(v.normal) - 1) < 1e-3f && std::abs(glm::length(tan) - 1) < 1e-3f &&
                          std::abs(glm::dot(v.normal, tan)) < 1e-3f && std::abs(v.tangent.w) == 1 && v.color == glm::vec4(1),
                      std::string(name) + ": invalid vertex frame");
            }
        }
    std::printf("%s: %zu chunks, sample error %.6f mm\n", name, visited, worst * 1e3);
    check(worst <= 1e-3f, std::string(name) + ": a chunk vertex misses its sample by more than 1 mm");
    // Negative control: a chunk written one sample off.
    if (!t.empty()) {
        auto m = mesh(t, {0, 0, 0});
        for (std::uint32_t z = 0; z < t.settings().chunk; ++z)
            m.first[z * (t.settings().chunk + 1)].position = m.first[z * (t.settings().chunk + 1) + 1].position;
        check(sampleError(t, {0, 0, 0}, m.first) > 1e-3f, std::string(name) + ": the sample check cannot see a shifted column");
    }
}

// The finest chunk's triangles at a point, interpolated from the written vertices.
std::optional<std::pair<float, glm::vec3>> drawn(const Terrain& t, float x, float z) {
    const std::uint32_t Q = t.settings().chunk;
    const auto fx = (x - t.origin().x) / t.spacing(), fz = (z - t.origin().z) / t.spacing();
    const auto c = std::min(std::uint32_t(fx), t.columns() - 2), r = std::min(std::uint32_t(fz), t.rows() - 2);
    const TerrainChunk chunk{0, c / Q, r / Q};
    const auto m = mesh(t, chunk);
    const auto lx = c - chunk.column * Q, lz = r - chunk.row * Q;
    for (int tri = 0; tri < 2; ++tri) {
        const std::size_t i = (std::size_t(lz) * Q + lx) * 6 + tri * 3;
        const auto &a = m.first[m.second[i]], &b = m.first[m.second[i + 1]], &d = m.first[m.second[i + 2]];
        // Barycentric weights in the ground plane.
        const glm::vec2 p(x, z), pa(a.position.x, a.position.z), pb(b.position.x, b.position.z), pd(d.position.x, d.position.z);
        const float area = (pb.x - pa.x) * (pd.y - pa.y) - (pd.x - pa.x) * (pb.y - pa.y);
        const float wb = ((p.x - pa.x) * (pd.y - pa.y) - (pd.x - pa.x) * (p.y - pa.y)) / area;
        const float wd = ((pb.x - pa.x) * (p.y - pa.y) - (p.x - pa.x) * (pb.y - pa.y)) / area;
        const float wa = 1 - wb - wd;
        if (wa < -1e-5f || wb < -1e-5f || wd < -1e-5f)
            continue;
        return std::pair{wa * a.position.y + wb * b.position.y + wd * d.position.y,
                         glm::normalize(wa * a.normal + wb * b.normal + wd * d.normal)};
    }
    return std::nullopt;
}

// `curved`: the surface is not flat along grid lines, so bilinear interpolation must differ.
void checkQueries(const Terrain& t, const char* name, bool curved) {
    std::mt19937 random(7);
    std::uniform_real_distribution<float> unit(0, 1);
    const float sizeX = float(t.columns() - 1) * t.spacing(), sizeZ = float(t.rows() - 1) * t.spacing();
    float atSamples = 0, between = 0, normals = 0, bilinear = 0;
    for (int i = 0; i < 2000; ++i) {
        const auto c = std::uint32_t(unit(random) * float(t.columns() - 1)), r = std::uint32_t(unit(random) * float(t.rows() - 1));
        const auto p = t.position(c, r);
        atSamples = std::max(atSamples, std::abs(*t.height(p.x, p.z) - p.y));
        const float x = t.origin().x + unit(random) * sizeX, z = t.origin().z + unit(random) * sizeZ;
        const auto mesh = drawn(t, x, z);
        check(mesh.has_value(), std::string(name) + ": no finest triangle under a point");
        between = std::max(between, std::abs(*t.height(x, z) - mesh->first));
        normals = std::max(normals, glm::length(*t.normal(x, z) - mesh->second));
        // Negative control: bilinear interpolation of the same samples.
        const float fx = (x - t.origin().x) / t.spacing(), fz = (z - t.origin().z) / t.spacing();
        const auto c0 = std::min(std::uint32_t(fx), t.columns() - 2), r0 = std::min(std::uint32_t(fz), t.rows() - 2);
        const float u = fx - float(c0), v = fz - float(r0);
        const auto H = [&](std::uint32_t cc, std::uint32_t rr) { return t.position(cc, rr).y; };
        const float bl = (1 - v) * ((1 - u) * H(c0, r0) + u * H(c0 + 1, r0)) + v * ((1 - u) * H(c0, r0 + 1) + u * H(c0 + 1, r0 + 1));
        bilinear = std::max(bilinear, std::abs(bl - mesh->first));
    }
    std::printf("%s: height() at samples %.4f mm, between samples %.4f mm, normal %.6f; bilinear would be %.3f mm\n",
                name, atSamples * 1e3, between * 1e3, normals, bilinear * 1e3);
    check(atSamples <= 1e-3f && between <= 1e-3f, std::string(name) + ": height() does not match the drawn surface");
    check(normals <= 1e-3f, std::string(name) + ": normal() does not match the drawn normals");
    check(!curved || bilinear > 1e-3f, std::string(name) + ": the height check cannot tell bilinear from the drawn triangles");
    check(!t.height(t.origin().x - 1, t.origin().z) && !t.height(t.origin().x, t.origin().z + sizeZ + 1),
          std::string(name) + ": height() answered outside the grid");
}

// Ray against one triangle, written apart from Terrain::triangle: the plane first, then the
// three edge tests. Returns the distance (or -1) and the barycentric weights of a, b and c.
// `shrink` pulls the corners toward the centre by that fraction: the negative control.
double planeHit(glm::dvec3 o, glm::dvec3 d, glm::dvec3 a, glm::dvec3 b, glm::dvec3 c, glm::dvec3& w, double shrink = 0) {
    if (shrink > 0) {
        const auto centre = (a + b + c) / 3.;
        a += (centre - a) * shrink;
        b += (centre - b) * shrink;
        c += (centre - c) * shrink;
    }
    const auto n = glm::cross(b - a, c - a);
    const double area = glm::length(n);
    const double facing = glm::dot(n, d);
    if (area == 0 || std::abs(facing) < 1e-12 * area)
        return -1;
    const double t = glm::dot(n, a - o) / facing;
    if (t < 0)
        return -1;
    const auto p = o + d * t;
    const double wa = glm::dot(glm::cross(c - b, p - b), n), wb = glm::dot(glm::cross(a - c, p - c), n),
                 wc = glm::dot(glm::cross(b - a, p - a), n);
    const double tolerance = -1e-9 * area * area;
    if (wa < tolerance || wb < tolerance || wc < tolerance)
        return -1;
    const double sum = wa + wb + wc;
    w = {wa / sum, wb / sum, wc / sum};
    return t;
}

// Ray query against every finest triangle, with its own intersection and its own normals.
void checkRays(const Terrain& t, const char* name, int count) {
    std::mt19937 random(11);
    std::uniform_real_distribution<float> unit(0, 1);
    const float sizeX = float(t.columns() - 1) * t.spacing(), sizeZ = float(t.rows() - 1) * t.spacing();
    float low = 1e30f, high = -1e30f;
    for (const auto h : t.heights()) {
        low = std::min(low, h + t.origin().y);
        high = std::max(high, h + t.origin().y);
    }
    const auto H = [&](std::uint32_t c, std::uint32_t r) { return double(t.heights()[std::size_t(r) * t.columns() + c]); };
    const auto at = [&](std::uint32_t c, std::uint32_t r) {
        return glm::dvec3(t.origin().x + double(c) * t.spacing(), t.origin().y + H(c, r), t.origin().z + double(r) * t.spacing());
    };
    // Vertex normals from central differences of the finest heights, one-sided at the border.
    const auto vertexNormal = [&](std::uint32_t c, std::uint32_t r) {
        const auto c0 = c ? c - 1 : c, c1 = c + 1 < t.columns() ? c + 1 : c;
        const auto r0 = r ? r - 1 : r, r1 = r + 1 < t.rows() ? r + 1 : r;
        const double dx = (H(c1, r) - H(c0, r)) / (double(c1 - c0) * t.spacing());
        const double dz = (H(c, r1) - H(c, r0)) / (double(r1 - r0) * t.spacing());
        return glm::normalize(glm::dvec3(-dx, 1, -dz));
    };
    struct Reference {
        double distance = -1;
        glm::dvec3 normal{0};
    };
    // `step` 2 brute-forces the level-1 surface instead, and `shrink` smaller triangles: the
    // negative controls.
    const auto brute = [&](const Ray& ray, std::uint32_t step, double shrink) {
        Reference best;
        glm::dvec3 w;
        for (std::uint32_t r = 0; r + step < t.rows(); r += step)
            for (std::uint32_t c = 0; c + step < t.columns(); c += step)
                for (int tri = 0; tri < 2; ++tri) {
                    const glm::uvec2 ca{c, r}, cb = tri == 0 ? glm::uvec2{c + step, r + step} : glm::uvec2{c, r + step},
                                     cc = tri == 0 ? glm::uvec2{c + step, r} : glm::uvec2{c + step, r + step};
                    const double hit = planeHit(glm::dvec3(ray.origin), glm::dvec3(ray.direction), at(ca.x, ca.y),
                                                at(cb.x, cb.y), at(cc.x, cc.y), w, shrink);
                    if (hit >= 0 && hit <= ray.distance && (best.distance < 0 || hit < best.distance)) {
                        best.distance = hit;
                        best.normal = glm::normalize(w.x * vertexNormal(ca.x, ca.y) + w.y * vertexNormal(cb.x, cb.y) +
                                                     w.z * vertexNormal(cc.x, cc.y));
                    }
                }
        return best;
    };
    const auto differ = [](const Reference& a, const Reference& b) {
        return (a.distance < 0) != (b.distance < 0) || (a.distance >= 0 && std::abs(a.distance - b.distance) > 1e-3);
    };
    int hits = 0, misses = 0, wrong = 0, coarseWrong = 0, shrunkWrong = 0;
    double worst = 0, worstNormal = 0;
    for (int i = 0; i < count; ++i) {
        const glm::vec3 from(t.origin().x + (unit(random) * 1.4f - .2f) * sizeX, low + (unit(random) * 2 - .5f) * (high - low + 1),
                             t.origin().z + (unit(random) * 1.4f - .2f) * sizeZ);
        const glm::vec3 to(t.origin().x + unit(random) * sizeX, low + unit(random) * (high - low),
                           t.origin().z + unit(random) * sizeZ);
        glm::vec3 dir = to - from;
        if (i % 10 == 0)
            dir = {0, -1, 0}; // Straight down, the character's query.
        if (glm::length(dir) < 1e-3f)
            continue;
        dir = glm::normalize(dir);
        const Ray ray{from, dir, (sizeX + sizeZ) * (.3f + unit(random))};
        const auto hit = t.raycast(ray);
        const auto reference = brute(ray, 1, 0);
        if (reference.distance < 0) {
            ++misses;
            wrong += hit.has_value();
        } else {
            ++hits;
            if (!hit)
                ++wrong;
            else {
                worst = std::max(worst, std::abs(double(hit->distance) - reference.distance));
                worstNormal = std::max(worstNormal, glm::length(glm::dvec3(hit->normal) - reference.normal));
            }
        }
        if (i < 2000) {
            coarseWrong += differ(brute(ray, 2, 0), reference);
            shrunkWrong += differ(brute(ray, 1, .02), reference);
        }
    }
    std::printf("%s: %d rays, %d hits, %d misses, %d disagree, worst distance %.6f m, worst normal %.6f; of 2000, the "
                "level-1 surface disagrees on %d and triangles shrunk by 2%% on %d\n",
                name, hits + misses, hits, misses, wrong, worst, worstNormal, coarseWrong, shrunkWrong);
    check(hits > count / 5 && misses > count / 20, std::string(name) + ": ray sample does not exercise hits and misses");
    check(wrong == 0 && worst < 1e-3, std::string(name) + ": raycast differs from the brute-force triangle test");
    check(worstNormal < 1e-3, std::string(name) + ": raycast normal differs from the interpolated vertex normals");
    check(coarseWrong > 0, std::string(name) + ": the ray check cannot tell the finest surface from a coarser one");
    check(shrunkWrong > 0, std::string(name) + ": the ray check cannot see triangles shrunk by 2%");
}

// `control`: the drawn chunks reach the patch's neighbours, so a too-narrow marking must miss one.
void checkEdit(const Grid& grid, const char* name, bool control) {
    Terrain t(grid.view(), {.chunk = 8, .chunks = 4096});
    const auto top = t.levels() - 1;
    // Show every finest chunk: a camera right above the ground with a tiny error limit.
    Perspective camera{t.position(t.columns() / 2, t.rows() / 2) + glm::vec3(0, .5f, 0), {0, -1, 0}, 1.2f, 1, .1f, 1e4f};
    camera.up = {0, 0, 1};
    (void)top;
    Terrain fine(grid.view(), {.chunk = 8, .pixelError = .05f, .chunks = 4096});
    (void)fine.update(camera, 100000);
    fine.written();
    std::vector<std::vector<Vertex>> before(fine.slots());
    for (std::uint32_t s = 0; s < fine.slots(); ++s)
        if (fine.shown(s)) {
            before[s].resize(fine.chunkVertices());
            (void)fine.write(s, before[s]);
        }
    // A 6 by 5 patch beside a chunk border at column 16.
    const std::uint32_t c0 = 10, r0 = 20, w = 6, hgt = 5;
    std::vector<float> patch(std::size_t(w) * hgt, 3.5f);
    const auto start = std::chrono::steady_clock::now();
    const auto marked = fine.edit(c0, r0, w, hgt, patch);
    (void)start;
    std::uint32_t changed = 0, missed = 0, naiveMissed = 0;
    std::vector<bool> isPending(fine.slots());
    for (const auto s : fine.pending())
        isPending[s] = true;
    for (std::uint32_t s = 0; s < fine.slots(); ++s) {
        if (!fine.shown(s))
            continue;
        std::vector<Vertex> after(fine.chunkVertices());
        (void)fine.write(s, after);
        const bool differs = std::memcmp(after.data(), before[s].data(), after.size() * sizeof(Vertex)) != 0;
        changed += differs;
        missed += differs && !isPending[s];
        // Negative control: mark only the chunks that hold an edited sample.
        const auto c = *fine.chunk(s);
        const std::uint32_t span = 8u << c.level;
        const bool holds = c.column * span <= c0 + w - 1 && (c.column + 1) * span >= c0 && c.row * span <= r0 + hgt - 1 &&
                           (c.row + 1) * span >= r0;
        naiveMissed += differs && !holds;
    }
    std::uint32_t drawnChunks = 0;
    for (std::uint32_t s = 0; s < fine.slots(); ++s)
        drawnChunks += fine.shown(s);
    std::printf("%s: edit of %ux%u samples marked %u of %u drawn chunks, %u changed, %u changed but unmarked; marking only "
                "chunks that hold a sample would miss %u\n",
                name, w, hgt, marked, drawnChunks, changed, missed, naiveMissed);
    check(changed > 0 && missed == 0, std::string(name) + ": an edit changed a chunk it did not mark");
    check(marked < fine.slots() / 2, std::string(name) + ": an edit marked most of the terrain");
    // Marked chunks that do not change cost an upload for nothing: at most as many as change.
    check(marked <= 2 * changed, std::string(name) + ": an edit marked " + std::to_string(marked) + " chunks to change " +
                                     std::to_string(changed));
    check(!control || naiveMissed > 0, std::string(name) + ": the edit check cannot see a too-narrow marking");
    // Errors after the edit equal a terrain built from the edited heights.
    auto edited = grid;
    for (std::uint32_t r = 0; r < hgt; ++r)
        for (std::uint32_t c = 0; c < w; ++c)
            edited.metres[std::size_t(r0 + r) * grid.columns + c0 + c] = 3.5f;
    Terrain fresh(edited.view(), {.chunk = 8, .chunks = 4096});
    Terrain old(grid.view(), {.chunk = 8, .chunks = 4096});
    std::uint32_t differ = 0, differBefore = 0;
    for (std::uint32_t level = 0; level < fresh.levels(); ++level)
        for (const auto c : chunks(fresh, level)) {
            differ += fresh.error(c) != fine.error(c);
            differBefore += fresh.error(c) != old.error(c);
        }
    check(differ == 0, std::string(name) + ": chunk errors after an edit differ from a fresh build");
    check(differBefore > 0, std::string(name) + ": the error check cannot see an unedited terrain");
    // A failed edit changes nothing.
    const auto pendingBefore = fine.pending().size();
    const std::vector<float> heightsBefore(fine.heights().begin(), fine.heights().end());
    patch[3] = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { (void)fine.edit(c0, r0, w, hgt, patch); }, "Terrain edit metres[3]");
    rejects([&] { (void)fine.edit(fine.columns() - 2, r0, w, hgt, patch); }, "Terrain edit region");
    rejects([&] { (void)fine.edit(c0, r0, w, hgt, std::span(patch).first(4)); }, "Terrain edit metres");
    check(pendingBefore == fine.pending().size() &&
              std::equal(heightsBefore.begin(), heightsBefore.end(), fine.heights().begin()),
          std::string(name) + ": a refused edit changed the terrain");
}

// Selected chunks tile the grid exactly and keep their projected error within the limit.
void checkSelection(const Terrain& t, const Perspective& camera, std::uint32_t height, TerrainCost cost, const char* name) {
    std::uint64_t area = 0;
    float measured = 0;
    const float scale = float(height) / (2 * std::tan(camera.fovY * .5f));
    std::vector<std::uint8_t> owner(std::size_t(t.columns() - 1) * (t.rows() - 1), 0);
    for (std::uint32_t s = 0; s < t.slots(); ++s) {
        const auto c = t.chunk(s);
        if (!c)
            continue;
        const std::uint32_t span = t.settings().chunk << c->level;
        for (std::uint32_t r = c->row * span; r < std::min((c->row + 1) * span, t.rows() - 1); ++r)
            for (std::uint32_t q = c->column * span; q < std::min((c->column + 1) * span, t.columns() - 1); ++q) {
                ++owner[std::size_t(r) * (t.columns() - 1) + q];
                ++area;
            }
        // Measured error of the chunk's surface, projected at its nearest distance.
        float err = 0;
        glm::vec3 lo(1e30f), hi(-1e30f);
        for (std::uint32_t r = c->row * span; r <= std::min((c->row + 1) * span, t.rows() - 1); ++r)
            for (std::uint32_t q = c->column * span; q <= std::min((c->column + 1) * span, t.columns() - 1); ++q) {
                err = std::max(err, std::abs(t.levelHeight(c->level, q, r) + t.origin().y - t.position(q, r).y));
                lo = glm::min(lo, t.position(q, r));
                hi = glm::max(hi, t.position(q, r));
            }
        const float d = glm::length(glm::clamp(camera.eye, lo, hi) - camera.eye);
        if (err > 0)
            measured = std::max(measured, d > 0 ? err * scale / d : 1e30f);
    }
    check(std::ranges::all_of(owner, [](std::uint8_t n) { return n == 1; }),
          std::string(name) + ": selected chunks do not tile the grid exactly once");
    check(area == std::uint64_t(t.columns() - 1) * (t.rows() - 1), std::string(name) + ": selection area");
    if (!cost.limited)
        check(measured <= t.settings().pixelError * 1.001f && cost.worstError <= t.settings().pixelError,
              std::string(name) + ": a drawn chunk exceeds the screen error limit");
    check(measured <= cost.worstError * 1.001f + 1e-6f, std::string(name) + ": reported error below measured");
}

void checkLarge() {
    // 1 km by 1 km at 1 m.
    auto grid = rough(1025, 1.f, {-512, 0, -512});
    const auto start = std::chrono::steady_clock::now();
    Terrain t(grid.view());
    const double build = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("1 km: %u levels, %u slots of %u vertices and %u indices: %.1f MiB vertices + %.1f MiB indices = %.1f MiB "
                "geometry; CPU %.1f MiB; build %.1f ms\n",
                t.levels(), t.slots(), t.chunkVertices(), t.chunkIndices(), double(t.vertexBytes()) / (1 << 20),
                double(t.indexBytes()) / (1 << 20), double(t.vertexBytes() + t.indexBytes()) / (1 << 20),
                double(t.cpuBytes()) / (1 << 20), build);
    check(t.vertexBytes() + t.indexBytes() <= 64ull << 20, "1 km terrain exceeds 64 MiB of geometry");
    check(t.slots() <= 400, "1 km terrain exceeds 400 draws");
    std::vector<Vertex> scratch(t.chunkVertices());
    for (const float above : {2.f, 30.f, 300.f}) {
        const glm::vec3 at(-100, 0, 150);
        const auto ground = *t.height(at.x, at.z);
        Perspective camera{at + glm::vec3(0, above, 0), glm::normalize(glm::vec3(1, -.25f, -.6f)), .9f, 1672.f / 941, .1f, 3000};
        const auto s0 = std::chrono::steady_clock::now();
        const auto cost = t.update(camera, 941);
        const double select = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s0).count();
        const auto w0 = std::chrono::steady_clock::now();
        for (const auto s : t.pending())
            (void)t.write(s, scratch);
        const double writeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - w0).count();
        t.written();
        std::printf("1 km, eye %.0f m above ground (%.1f m): %u draws, %llu triangles, worst %.2f px%s; select %.2f ms, "
                    "first write of %u chunks %.1f ms, %.1f MiB uploaded\n",
                    above, ground, cost.shown, (unsigned long long)cost.triangles, cost.worstError,
                    cost.limited ? " (limited)" : "", select, cost.rebuilt, writeMs, double(cost.bytes) / (1 << 20));
        checkSelection(t, camera, 941, cost, "1 km");
        check(!cost.limited, "1 km terrain hit the slot limit at the default error");
        // Standing still costs nothing.
        const auto still = t.update(camera, 941);
        check(still.rebuilt == 0 && still.bytes == 0, "A still camera rebuilt chunks");
        // Walking one metre rebuilds a few.
        camera.eye += glm::vec3(1, 0, 0);
        const auto step = t.update(camera, 941);
        for (const auto s : t.pending())
            (void)t.write(s, scratch);
        t.written();
        std::printf("    one metre on: %u chunks rebuilt, %.2f MiB\n", step.rebuilt, double(step.bytes) / (1 << 20));
    }
    // Edit a 64 by 64 rectangle.
    std::vector<float> patch(64 * 64, 12.f);
    const auto e0 = std::chrono::steady_clock::now();
    const auto marked = t.edit(400, 500, 64, 64, patch);
    for (const auto s : t.pending())
        (void)t.write(s, scratch);
    t.written();
    const double editMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - e0).count();
    std::printf("1 km: edit 64 x 64 samples: %u chunks rebuilt, %.2f MiB, %.2f ms including the writes\n", marked,
                double(std::uint64_t(marked) * t.chunkVertices() * 64) / (1 << 20), editMs);
}

void checkScene() {
    const auto grid = hills(129, .5f);
    Terrain t(grid.view(), {.chunk = 16, .chunks = 64});
    Scene scene;
    scene.nodes.push_back({"Root"});
    scene.materials.push_back({.name = "Ground", .base = {.4f, .5f, .3f, 1}});
    rejects([&] {
        Scene other = scene;
        other.materials[0].doubleSided = true;
        TerrainScene bad(other, t, 0);
    }, "single-sided");
    rejects([&] { TerrainScene bad(scene, t, 3); }, "material index");
    TerrainScene ground(scene, t, 0);
    // A terrain feeds one scene: a second would never be written. Refused before the scene changes.
    {
        const auto draws = scene.draws.size();
        rejects([&] { TerrainScene twice(scene, t, 0); }, "already feeds");
        check(scene.draws.size() == draws, "A refused second TerrainScene changed the scene");
        Terrain copy = t; // A copy is free to feed another scene.
        Scene other;
        other.materials.push_back(scene.materials[0]);
        TerrainScene second(other, copy, 0);
    }
    check(scene.draws.size() == t.slots() && scene.vertices.size() == std::size_t(t.slots()) * t.chunkVertices(),
          "TerrainScene storage");
    Renderer<> renderer(scene);
    Perspective camera{{0, 30, 40}, glm::normalize(glm::vec3(0, -.5f, -1)), .9f, 16.f / 9, .1f, 500};
    const auto cost = ground.update(camera, 720);
    const auto edit = ground.edit();
    check(cost.rebuilt == cost.shown && !edit.vertices.empty() && !edit.draws.empty(), "TerrainScene pending edit");
    const auto& packet = renderer.prepare({.camera = camera, .width = 1280, .height = 720});
    check(!packet.opaque.empty() && packet.opaque.size() <= cost.shown, "Terrain draws through the renderer");
    // A device that refuses keeps the change pending; one that accepts clears it.
    struct Refuse {
        int edit(const SceneEdit&) { throw std::length_error("full"); }
    } refuse;
    struct Accept {
        std::size_t ranges = 0;
        int edit(const SceneEdit& e) {
            ranges = e.vertices.size();
            return 1;
        }
    } accept;
    bool threw = false;
    try {
        (void)ground.sync(refuse);
    } catch (const std::length_error&) {
        threw = true;
    }
    check(threw && !ground.edit().vertices.empty(), "A refused sync lost the pending terrain change");
    check(ground.sync(accept).has_value() && accept.ranges > 0 && ground.edit().vertices.empty(), "TerrainScene sync");
    // A refused edit leaves the scene's vertices as they were.
    const auto copy = scene.vertices;
    std::vector<float> bad(4, std::numeric_limits<float>::infinity());
    rejects([&] { (void)ground.edit(0, 0, 2, 2, bad); }, "Terrain edit metres[0]");
    check(std::memcmp(copy.data(), scene.vertices.data(), copy.size() * sizeof(Vertex)) == 0, "A refused edit changed the scene");
    // A device without edit(), like the forward gpu::Device, cannot follow the chunks.
    struct Forward {
        void draw() {}
    };
    static_assert(!TerrainDevice<Forward> && TerrainDevice<Accept>);
    // A device that takes no scene edits (ray tracing, computeBend, materialMaps) is refused
    // by name before anything is sent, and the change stays pending. One that does is not.
    struct Pipeline {
        bool open = false;
        std::size_t sent = 0;
        [[nodiscard]] bool editable() const { return open; }
        int edit(const SceneEdit& e) {
            sent += e.vertices.size();
            return 1;
        }
    } pipeline;
    const std::vector<float> raise(4, 1.f);
    (void)ground.edit(0, 0, 2, 2, raise);
    check(!ground.edit().vertices.empty(), "An edit changed no chunk");
    rejects([&] { (void)ground.sync(pipeline); }, "Tracing::raster, Quality::computeBend = false and Quality::materialMaps");
    check(pipeline.sent == 0 && !ground.edit().vertices.empty(), "A refused device was sent the terrain change");
    pipeline.open = true;
    check(ground.sync(pipeline).has_value() && pipeline.sent > 0, "An editable device was refused");
    // Moving a chunk node is refused by name, by update and by sync.
    scene.nodes[ground.firstNode()].local = glm::translate(glm::mat4(1), glm::vec3(1, 0, 0));
    rejects([&] { (void)ground.update(camera, 720); }, "identity transform");
    rejects([&] { (void)ground.sync(accept); }, "identity transform");
}

void checkInputs() {
    auto grid = hills(65, 1);
    grid.metres[17] = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { Terrain t(grid.view()); }, "Heights::metres[17]");
    grid.metres[17] = 0;
    auto zero = grid;
    zero.spacing = 0;
    rejects([&] { Terrain t(zero.view()); }, "Heights::spacing");
    auto shortGrid = grid;
    shortGrid.metres.pop_back();
    rejects([&] { Terrain t(shortGrid.view()); }, "Heights::metres or Heights::codes");
    auto line = grid;
    line.rows = 1;
    line.metres.resize(65);
    rejects([&] { Terrain t(line.view()); }, "Heights::rows");
    rejects([&] { Terrain t(grid.view(), {.chunk = 24}); }, "TerrainSettings::chunk");
    rejects([&] { Terrain t(grid.view(), {.pixelError = 0}); }, "TerrainSettings::pixelError");
    rejects([&] { Terrain t(grid.view(), {.chunks = 0}); }, "TerrainSettings::chunks");
    {
        // Slot geometry is capped at 128 MiB: the 409 chunks of this grid at chunk 64 need 152 MiB.
        Grid wide{1089, 1089, 1, {}, std::vector<float>(1089 * 1089, 0.f)};
        rejects([&] { Terrain t(wide.view(), {.chunk = 64, .chunks = 4096}); }, "TerrainSettings::chunks = 4096 and TerrainSettings::chunk = 64");
        Terrain fits(wide.view(), {.chunk = 64, .chunks = 256});
        check(fits.vertexBytes() + fits.indexBytes() <= Terrain::maxSlotBytes, "The slot cap let too much through");
    }
    // Negative control: the same grid with valid values is accepted.
    Terrain good(grid.view());
    check(!good.empty(), "A valid grid was refused");
    // A camera that is not a valid Perspective, and a zero view height, are refused by name.
    rejects([&] { (void)good.update({{0, 5, 0}, {0, -.3f, -.95f}, .9f, 1, .1f, 100}, 100); }, "valid Perspective");
    rejects([&] { (void)good.update({{0, 5, 0}, {0, 0, -1}, .9f, 1, .1f, 100}, 0); }, "viewHeight");
    check(good.update({{0, 5, 0}, {0, 0, -1}, .9f, 1, .1f, 100}, 100).shown > 0, "A valid camera was refused");
    // 16-bit codes with a scale give the same heights.
    Grid codes{65, 65, 1, {0, -3, 0}, {}};
    std::vector<std::uint16_t> raw(65 * 65);
    for (std::size_t i = 0; i < raw.size(); ++i)
        raw[i] = std::uint16_t((i * 7919) % 65536);
    Heights fromCodes{65, 65, 1, {0, -3, 0}, {}, raw, .01f};
    Terrain coded(fromCodes);
    for (std::size_t i = 0; i < raw.size(); ++i)
        check(coded.heights()[i] == float(raw[i]) * .01f, "16-bit heights");
    rejects([&] { Terrain t(Heights{65, 65, 1, {}, {}, raw, -1}); }, "Heights::metresPerCode");
}

// Layer weights: the finest level carries the caller's map exactly, coarser levels a filtered
// map, paint() marks every chunk whose colours change, and a wrong-size map is refused.
void checkWeights() {
    const auto grid = hills(129, 1);
    const std::size_t n = std::size_t(grid.columns) * grid.rows;
    std::vector<std::uint8_t> map(4 * n);
    for (std::size_t i = 0; i < n; ++i) {
        const auto c = i % grid.columns, r = i / grid.columns;
        map[4 * i + 0] = std::uint8_t(c * 2);
        map[4 * i + 1] = std::uint8_t(r * 2);
        map[4 * i + 2] = std::uint8_t((c * 37 + r * 11) % 256);
        map[4 * i + 3] = 255;
    }
    auto view = grid.view();
    view.weights = map;
    Terrain t(view, {.chunk = 8, .pixelError = .05f, .chunks = 4096});
    check(t.weighted() && t.weightBytes() > n * 8, "Weights were not kept");
    // Level 0 is exact.
    float worst = 0;
    for (const auto c : chunks(t, 0)) {
        const auto m = mesh(t, c);
        for (std::uint32_t z = 0; z <= 8; ++z)
            for (std::uint32_t x = 0; x <= 8; ++x) {
                const auto i = std::size_t(c.row * 8 + z) * grid.columns + c.column * 8 + x;
                for (int k = 0; k < 4; ++k)
                    worst = std::max(worst, std::abs(m.first[z * 9 + x].color[k] * 255 - map[4 * i + k]));
            }
    }
    // A coarse level of a constant map is the constant; of a linear ramp, the ramp (the tent is
    // symmetric) away from the border.
    float ramp = 0;
    for (const auto c : chunks(t, 3)) {
        const auto m = mesh(t, c);
        for (std::uint32_t z = 1; z < 8; ++z)
            for (std::uint32_t x = 1; x < 8; ++x) {
                const auto col = (c.column * 8 + x) * 8, row = (c.row * 8 + z) * 8;
                if (col + 8 >= grid.columns || row + 8 >= grid.rows)
                    continue;
                ramp = std::max({ramp, std::abs(m.first[z * 9 + x].color.r * 255 - float(col * 2)),
                                 std::abs(m.first[z * 9 + x].color.a * 255 - 255)});
            }
    }
    // Without weights every vertex is white, as before.
    Terrain plain(grid.view(), {.chunk = 8});
    const auto white = mesh(plain, chunks(plain, 1)[3]);
    check(std::ranges::all_of(white.first, [](const Vertex& v) { return v.color == glm::vec4(1); }),
          "A terrain without weights has coloured vertices");
    // paint() marks every chunk it changes. Show every finest chunk first.
    Perspective camera{t.position(64, 64) + glm::vec3(0, .5f, 0), {0, -1, 0}, 1.2f, 1, .1f, 1e4f};
    camera.up = {0, 0, 1};
    std::uint32_t changed = 0, missed = 0, naiveMissed = 0, marked = 0, shown = 0;
    std::array<std::uint32_t, 8> levels{};
    for (const float above : {.5f, 30.f, 120.f}) {
        // Higher cameras draw coarser chunks, whose filtered colours reach further.
        auto cam = camera;
        cam.eye = t.position(30, 41) + glm::vec3(0, above, 0);
        Terrain painted(view, {.chunk = 8, .pixelError = above < 1 ? .05f : 1.f, .chunks = 4096});
        (void)painted.update(cam, above < 1 ? 100000 : 400);
        painted.written();
        std::vector<std::vector<Vertex>> before(painted.slots());
        for (std::uint32_t s = 0; s < painted.slots(); ++s)
            if (painted.shown(s)) {
                before[s].resize(painted.chunkVertices());
                (void)painted.write(s, before[s]);
                ++shown;
            }
        const std::uint32_t c0 = 29, r0 = 41, w = 3, h = 2; // Ends one sample before a border at 32.
        std::vector<std::uint8_t> patch(4 * w * h, 200);
        marked += painted.paint(c0, r0, w, h, patch);
        std::vector<bool> isPending(painted.slots());
        for (const auto s : painted.pending())
            isPending[s] = true;
        for (std::uint32_t s = 0; s < painted.slots(); ++s) {
            if (!painted.shown(s))
                continue;
            std::vector<Vertex> after(painted.chunkVertices());
            (void)painted.write(s, after);
            const bool differs = std::memcmp(after.data(), before[s].data(), after.size() * sizeof(Vertex)) != 0;
            changed += differs;
            missed += differs && !isPending[s];
            // Negative control: mark only chunks holding a painted sample.
            const auto c = *painted.chunk(s);
            levels[c.level] += differs;
            const std::uint32_t span = 8u << c.level;
            const bool holds = c.column * span <= c0 + w - 1 && (c.column + 1) * span >= c0 &&
                               c.row * span <= r0 + h - 1 && (c.row + 1) * span >= r0;
            naiveMissed += differs && !holds;
        }
        // A refused paint changes nothing.
        const auto pendingBefore = painted.pending().size();
        rejects([&] { (void)painted.paint(c0, r0, w, h, std::span(patch).first(7)); }, "Terrain paint rgba");
        rejects([&] { (void)painted.paint(128, r0, w, h, patch); }, "Terrain paint region");
        check(pendingBefore == painted.pending().size(), "A refused paint marked chunks");
    }
    std::printf("weights: level 0 within %.4f codes of the map, level 3 within %.4f codes of a ramp; paint from three "
                "heights marked %u, changed %u (levels 0 to 3: %u %u %u %u), %u changed but unmarked; marking only "
                "chunks holding a sample would miss %u\n",
                worst, ramp, marked, changed, levels[0], levels[1], levels[2], levels[3], missed, naiveMissed);
    check(worst <= 1e-3f, "Level 0 weights differ from the map");
    check(ramp <= .51f, "Level 3 weights do not keep a ramp");
    check(changed > 0 && missed == 0, "paint changed a chunk it did not mark");
    check(naiveMissed > 0, "The paint check cannot see a too-narrow marking");
    // Inputs.
    auto shortMap = view;
    shortMap.weights = std::span(map).first(4 * n - 4);
    rejects([&] { Terrain bad(shortMap); }, "Heights::weights");
    rejects([&] { (void)plain.paint(0, 0, 1, 1, std::span(map).first(4)); }, "Heights::weights");
    // Negative control: the full map is accepted.
    Terrain good(view);
    check(good.weighted(), "A valid weight map was refused");
}

void checkEmpty() {
    Terrain empty(Heights{});
    check(empty.empty() && empty.slots() == 0 && !empty.height(0, 0) && !empty.raycast({{0, 5, 0}, {0, -1, 0}, 10}),
          "Empty terrain answers queries");
    const Perspective camera{{0, 2, 5}, {0, 0, -1}, .9f, 1, .1f, 100};
    const auto cost = empty.update(camera, 100);
    check(cost.shown == 0 && cost.rebuilt == 0, "Empty terrain selected chunks");
    Scene scene;
    scene.materials.push_back({.name = "Ground"});
    TerrainScene ground(scene, empty, 0);
    (void)ground.update(camera, 100);
    check(scene.draws.empty() && ground.edit().vertices.empty(), "Empty terrain added draws");
    rejects([&] { (void)empty.edit(0, 0, 1, 1, std::vector<float>{1}); }, "Terrain edit region");
    std::printf("empty: valid, no chunks, no draws\n");
}

void checkOneChunk() {
    const auto grid = hills(33, .5f);
    Terrain t(grid.view());
    check(t.levels() == 1 && t.slots() == 1, "One-chunk terrain has one slot");
    const Perspective camera{{0, 20, 30}, glm::normalize(glm::vec3(0, -1, -1)), .9f, 1, .1f, 100};
    const auto cost = t.update(camera, 720);
    check(cost.shown == 1 && cost.rebuilt == 1, "One-chunk terrain draws one chunk");
    checkSamples(t, "one chunk");
}
} // namespace

// Layers the terrain_layers program cannot draw are refused naming the layer and the field.
void checkLayers() {
    const auto texture = [](std::string name, std::uint32_t side, Format format, std::uint32_t levels = 1) {
        std::size_t bytes = 0;
        for (std::uint32_t l = 0; l < levels; ++l)
            bytes += std::size_t(std::max(1u, side >> l)) * std::max(1u, side >> l) * 4;
        return Texture{std::move(name), side, side, levels, format, std::vector<std::uint8_t>(bytes, 128)};
    };
    const auto make = [&](int count) {
        TerrainLayers t;
        for (int i = 0; i < count; ++i) {
            t.textures.push_back(texture("base " + std::to_string(i), 64, Format::srgb8, 7));
            t.textures.push_back(texture("normal " + std::to_string(i), 64, Format::rgba8, 7));
            t.layers.push_back({{.name = "layer" + std::to_string(i), .albedo = 2 * i, .normal = 2 * i + 1}, 3});
        }
        return t;
    };
    for (const int count : {1, 2, 4})
        checkTerrainLayers(make(count));
    check(terrainMaps(make(3), 0).size() == 3 && terrainMaps(make(3), 2).empty(), "Layer maps by kind");
    rejects([&] { checkTerrainLayers(make(0)); }, "TerrainLayers::layers holds 0");
    rejects([&] { checkTerrainLayers(make(5)); }, "TerrainLayers::layers holds 5");
    auto bad = make(2);
    bad.layers[1].tiling = 0;
    rejects([&] { checkTerrainLayers(bad); }, "layer 1 (layer1) tiling");
    for (const auto& [field, set] : std::initializer_list<std::pair<const char*, std::function<void(Material&)>>>{
             {"Material::blend", [](Material& m) { m.blend = true; }},
             {"Material::doubleSided", [](Material& m) { m.doubleSided = true; }},
             {"Material::cutoff", [](Material& m) { m.cutoff = .5f; }},
             {"Material::emissive", [](Material& m) { m.emissive = glm::vec3(1); }},
             {"Material::coat", [](Material& m) { m.coat = .5f; }},
             {"Material::unlit", [](Material& m) { m.unlit = true; }},
             {"Material::shader", [](Material& m) { m.shader = 0; }},
             {"Material::displacement", [](Material& m) { m.displacement = .1f; }},
             {"Material::lobes", [](Material& m) { m.lobes.sheenColour = glm::vec3(.5f); }}}) {
        auto lobe = make(2);
        set(lobe.layers[1].material);
        rejects([&] { checkTerrainLayers(lobe); }, std::string("layer 1 (layer1) sets ") + field);
    }
    auto wetted = make(2);
    wetted.layers[1].material.wetting = Wetting::foliage;
    checkTerrainLayers(wetted);
    auto missing = make(2);
    missing.layers[1].material.normal = -1;
    rejects([&] { checkTerrainLayers(missing); }, "layer 1 (layer1) has no normal map");
    auto outside = make(2);
    outside.layers[0].material.albedo = 9;
    rejects([&] { checkTerrainLayers(outside); }, "texture 9 outside TerrainLayers::textures");
    auto size = make(3);
    size.textures[4] = texture("small", 32, Format::srgb8, 6);
    rejects([&] { checkTerrainLayers(size); }, "albedo map is 32 x 32, 6 levels");
    auto format = make(2);
    format.textures[3] = texture("normal bc", 64, Format::srgb8, 7);
    rejects([&] { checkTerrainLayers(format); }, "resize or re-encode TerrainLayers layer 1 (layer1)'s to match");
    auto linear = make(1);
    linear.textures[1].format = Format::srgb8;
    rejects([&] { checkTerrainLayers(linear); }, "normal and ORM maps hold linear values");
    std::cout << "layers: 1, 2 and 4 accepted; count, tiling, 9 material fields, a missing map, an index, size, format "
                 "and an sRGB normal map refused by name\n";
}

int main() try {
    checkInputs();
    checkLayers();
    checkWeights();
    checkEmpty();
    checkOneChunk();
    for (const auto chunk : {8u, 32u}) {
        const auto twoHills = hills(129, 1);
        const auto yard = courtyard();
        Terrain a(twoHills.view(), {.chunk = chunk}), b(yard.view(), {.chunk = chunk});
        const std::string tag = " (chunk " + std::to_string(chunk) + ")";
        checkSamples(a, ("two hills" + tag).c_str());
        checkSamples(b, ("courtyard" + tag).c_str());
        checkCracks(a, ("two hills" + tag).c_str());
        checkCracks(b, ("courtyard" + tag).c_str());
    }
    // An odd size, so the last chunk of each level is clamped to the grid.
    {
        auto odd = hills(101, .75f);
        Terrain t(odd.view(), {.chunk = 8});
        checkSamples(t, "two hills 101 x 101");
        checkCracks(t, "two hills 101 x 101");
    }
    {
        const auto twoHills = hills(65, 1);
        Terrain a(twoHills.view());
        checkQueries(a, "two hills", true);
        checkRays(a, "two hills", 10000);
        const auto yard = courtyard(65, .25f);
        Terrain b(yard.view());
        checkQueries(b, "courtyard", false); // Steps along grid lines: bilinear and triangles agree.
        checkRays(b, "courtyard", 10000);
    }
    checkEdit(hills(129, 1), "two hills", true);
    checkEdit(courtyard(129, .25f), "courtyard", false); // Flat chunks stay coarse.
    checkScene();
    {
        // The courtyard keeps every drawn chunk within the error at three heights.
        const auto yard = courtyard();
        Terrain t(yard.view());
        for (const float above : {1.7f, 10.f, 60.f}) {
            Perspective camera{{0, above + 2.4f, 20}, glm::normalize(glm::vec3(0, -.3f, -1)), .9f, 16.f / 9, .05f, 500};
            const auto cost = t.update(camera, 941);
            t.written();
            checkSelection(t, camera, 941, cost, "courtyard");
            std::printf("courtyard, eye %.1f m up: %u draws, worst %.2f px\n", above, cost.shown, cost.worstError);
        }
    }
    checkLarge();
    std::cout << "terrain tests passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
