#pragma once

// Opt-in ordering for blended meshes that overlap themselves. Split a mesh into
// small draws at load time and Renderer sorts those like any other transparent
// draw. TriangleOrder can then refine the order each frame by comparing the
// triangles where they overlap on screen. CPU only. See docs/draw-tools.md.

#include "frame.hpp"
#include "mesh.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <queue>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace raysynapse::render {
struct SplitOptions {
    // Longest edge after splitting, in local units. Zero keeps the triangles.
    float maxEdge = 0;
    // TriangleOrder needs 1. A larger group costs fewer draws and keeps a fixed
    // order inside each draw.
    std::uint32_t trianglesPerDraw = 1;
    // Exceeding either limit throws std::length_error and changes nothing.
    std::uint32_t maxTriangles = 4096, maxDraws = 4096;
};

// The original draw ID stays valid and holds the first group. The other groups
// are [firstAdded, firstAdded + addedCount), with the same node and material.
struct DrawSplit {
    std::uint32_t original = 0, firstAdded = 0, addedCount = 0;
    std::uint32_t triangles = 0, addedVertices = 0;
};

namespace transparency_detail {
using mesh_detail::check;

inline void limits(const SplitOptions& o) {
    check(o.maxEdge >= 0 && std::isfinite(o.maxEdge) && o.trianglesPerDraw && o.maxTriangles && o.maxDraws,
          "Expected a finite nonnegative edge length and positive split limits");
}

// Symmetric in position, so separate vertices along a seam split to the same point.
inline Vertex midpoint(const Vertex& a, const Vertex& b) {
    Vertex v = a;
    v.position = (a.position + b.position) * .5f;
    v.uv = (a.uv + b.uv) * .5f;
    v.color = (a.color + b.color) * .5f;
    const auto n = a.normal + b.normal;
    if (glm::dot(n, n) > 1e-6f)
        v.normal = glm::normalize(n);
    const auto flatten = [&](glm::vec3 t) { return t - v.normal * glm::dot(v.normal, t); };
    auto t = flatten(glm::vec3(a.tangent) + glm::vec3(b.tangent));
    if (!(glm::dot(t, t) > 1e-6f))
        t = flatten(glm::vec3(a.tangent));
    if (!(glm::dot(t, t) > 1e-6f))
        t = flatten(std::abs(v.normal.x) < .8f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0));
    v.tangent = glm::vec4(glm::normalize(t), a.tangent.w);
    return v;
}

// Split every edge longer than maxEdge at its midpoint until none remain.
// The choice depends only on the edge, so neighbours agree and no cracks or
// T-junctions appear. New vertices continue the numbering of `source`.
inline std::vector<Vertex> refine(std::span<const Vertex> source, std::vector<std::uint32_t>& indices,
                                  float maxEdge, std::size_t maxTriangles) {
    std::vector<Vertex> added;
    const auto at = [&](std::uint32_t i) -> const Vertex& {
        return i < source.size() ? source[i] : added[i - source.size()];
    };
    const auto tooMany = [&](std::size_t count) {
        if (count / 3 > maxTriangles)
            throw std::length_error("Transparent split exceeds maxTriangles, raise it or maxEdge");
    };
    tooMany(indices.size());
    if (maxEdge == 0)
        return added;
    const auto limit = double(maxEdge) * maxEdge;
    const auto squared = [&](std::uint32_t a, std::uint32_t b) {
        const auto d = glm::dvec3(at(a).position) - glm::dvec3(at(b).position);
        return glm::dot(d, d);
    };
    std::unordered_map<std::uint64_t, std::uint32_t> middles;
    const auto middle = [&](std::uint32_t a, std::uint32_t b) {
        if (a > b)
            std::swap(a, b);
        const auto key = std::uint64_t(a) << 32 | b;
        if (const auto found = middles.find(key); found != middles.end())
            return found->second;
        const auto v = midpoint(at(a), at(b));
        if (v.position == at(a).position || v.position == at(b).position)
            throw std::length_error("maxEdge is below the precision of the mesh positions");
        if (source.size() + added.size() >= mesh_detail::vertexLimit)
            throw std::length_error("Transparent split exceeds the vertex limit");
        const auto id = static_cast<std::uint32_t>(source.size() + added.size());
        added.push_back(v);
        middles.emplace(key, id);
        return id;
    };
    std::vector<std::uint32_t> next;
    for (bool changed = true; changed;) {
        changed = false;
        next.clear();
        next.reserve(indices.size());
        const auto emit = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
            next.insert(next.end(), {a, b, c});
        };
        for (std::size_t i = 0; i < indices.size(); i += 3) {
            auto a = indices[i], b = indices[i + 1], c = indices[i + 2];
            bool ab = squared(a, b) > limit, bc = squared(b, c) > limit, ca = squared(c, a) > limit;
            const int split = ab + bc + ca;
            // Rotate to one canonical case per count, preserving the winding.
            while ((split == 1 && !ab) || (split == 2 && ca)) {
                const auto corner = a;
                a = b;
                b = c;
                c = corner;
                const bool edge = ab;
                ab = bc;
                bc = ca;
                ca = edge;
            }
            if (split == 0)
                emit(a, b, c);
            else if (split == 1) {
                const auto m = middle(a, b);
                emit(a, m, c);
                emit(m, b, c);
            } else if (split == 2) {
                const auto m = middle(a, b), n = middle(b, c);
                emit(m, b, n);
                if (squared(a, n) <= squared(m, c)) {
                    emit(a, m, n);
                    emit(a, n, c);
                } else {
                    emit(a, m, c);
                    emit(m, n, c);
                }
            } else {
                const auto m = middle(a, b), n = middle(b, c), o = middle(c, a);
                emit(a, m, o);
                emit(m, b, n);
                emit(o, n, c);
                emit(m, n, o);
            }
            changed = changed || split != 0;
            tooMany(next.size());
        }
        indices.swap(next);
    }
    return added;
}

struct Face {
    std::array<std::uint32_t, 3> corner;
    glm::dvec3 center;
    std::size_t id;
};

// Halve along the longest axis of the centres in whole groups, so only the last
// group can be short.
inline void cluster(std::span<Face> faces, std::size_t group) {
    if (faces.size() <= group) {
        std::ranges::sort(faces, {}, &Face::id);
        return;
    }
    auto low = faces.front().center, high = low;
    for (const auto& f : faces) {
        low = glm::min(low, f.center);
        high = glm::max(high, f.center);
    }
    const auto size = high - low;
    int axis = size.y > size.x ? 1 : 0;
    if (size.z > size[axis])
        axis = 2;
    const auto half = (faces.size() + group - 1) / group / 2 * group;
    std::nth_element(faces.begin(), faces.begin() + static_cast<std::ptrdiff_t>(half), faces.end(),
                     [axis](const Face& a, const Face& b) {
                         return a.center[axis] != b.center[axis] ? a.center[axis] < b.center[axis]
                                                                 : a.id < b.id;
                     });
    cluster(faces.first(half), group);
    cluster(faces.subspan(half), group);
}

// Drop triangles without area, which cover no pixel, then order the rest by group.
template <class Position>
inline void arrange(std::vector<std::uint32_t>& indices, const SplitOptions& o, Position&& position) {
    std::vector<Face> faces;
    faces.reserve(indices.size() / 3);
    for (std::size_t i = 0; i < indices.size(); i += 3) {
        const glm::dvec3 a(position(indices[i])), b(position(indices[i + 1])), c(position(indices[i + 2]));
        const auto n = glm::cross(b - a, c - a);
        if (glm::dot(n, n) > 0)
            faces.push_back({{indices[i], indices[i + 1], indices[i + 2]}, (a + b + c) / 3., i});
    }
    check(!faces.empty(), "Transparent split needs at least one triangle with area");
    if ((faces.size() - 1) / o.trianglesPerDraw + 1 > o.maxDraws)
        throw std::length_error("Transparent split exceeds maxDraws, raise it or trianglesPerDraw");
    if (o.trianglesPerDraw > 1)
        cluster(faces, o.trianglesPerDraw);
    indices.clear();
    for (const auto& f : faces)
        indices.insert(indices.end(), f.corner.begin(), f.corner.end());
}

inline void indexed(Geometry& g) {
    if (g.indices.empty()) {
        g.indices.resize(g.vertices.size());
        std::iota(g.indices.begin(), g.indices.end(), 0u);
    }
    mesh_detail::sizes(g.vertices.size(), g.indices.size());
    for (const auto& v : g.vertices)
        check(mesh_detail::bounded(v.position), "Invalid mesh position");
    for (const auto i : g.indices)
        check(i < g.vertices.size(), "Out-of-range mesh index");
}

// A convex polygon on screen. x and y span [-1, 1], z grows toward the viewer
// and is linear in x and y.
struct Polygon {
    std::array<glm::dvec3, 24> p;
    unsigned count = 0;
    void add(glm::dvec3 v) {
        if (count < p.size())
            p[count++] = v;
    }
    [[nodiscard]] double area() const {
        double sum = 0;
        for (unsigned i = 0; i < count; ++i) {
            const auto &a = p[i], &b = p[i + 1 == count ? 0 : i + 1];
            sum += a.x * b.y - a.y * b.x;
        }
        return sum * .5;
    }
};

// Keep the part where distance(point) >= 0.
template <class Distance> inline void cut(Polygon& poly, Distance&& distance) {
    Polygon out;
    for (unsigned i = 0; i < poly.count; ++i) {
        const auto &a = poly.p[i], &b = poly.p[i + 1 == poly.count ? 0 : i + 1];
        const double da = distance(a), db = distance(b);
        if (da >= 0)
            out.add(a);
        if ((da >= 0) != (db >= 0))
            out.add(a + (b - a) * (da / (da - db)));
    }
    poly = out;
}
} // namespace transparency_detail

// Refine a mesh before registering it. Positions stay on the original flat
// triangles, so the silhouette is unchanged. Normals, tangents, UVs and colours
// interpolate. Throws std::length_error past maxTriangles.
[[nodiscard]] inline Geometry subdivide(Geometry geometry, float maxEdge,
                                        std::uint32_t maxTriangles = 65536) {
    transparency_detail::limits({.maxEdge = maxEdge, .maxTriangles = maxTriangles});
    transparency_detail::indexed(geometry);
    const auto added =
        transparency_detail::refine(geometry.vertices, geometry.indices, maxEdge, maxTriangles);
    geometry.vertices.insert(geometry.vertices.end(), added.begin(), added.end());
    return geometry;
}

// Refine and group a mesh. Pass the returned sizes as the sections of
// MeshBuilder::geometry. Placements then share the split mesh. On an exception
// the geometry is unchanged.
[[nodiscard]] inline std::vector<std::uint32_t> splitSections(Geometry& geometry,
                                                              const SplitOptions& options = {}) {
    transparency_detail::limits(options);
    auto next = geometry;
    transparency_detail::indexed(next);
    const auto added = transparency_detail::refine(next.vertices, next.indices, options.maxEdge,
                                                   options.maxTriangles);
    next.vertices.insert(next.vertices.end(), added.begin(), added.end());
    transparency_detail::arrange(next.indices, options,
                                 [&](std::uint32_t i) { return next.vertices[i].position; });
    const auto group = std::size_t(options.trianglesPerDraw) * 3;
    std::vector<std::uint32_t> sections;
    sections.reserve((next.indices.size() - 1) / group + 1);
    for (std::size_t i = 0; i < next.indices.size(); i += group)
        sections.push_back(static_cast<std::uint32_t>((std::min)(group, next.indices.size() - i)));
    geometry = std::move(next);
    return sections;
}

// Split one draw of a finished scene, such as an imported one. Call it before
// creating a Renderer, device, game::World or deformation range. Existing IDs
// keep their meaning and the scene is unchanged on an exception.
inline DrawSplit splitDraw(Scene& scene, std::uint32_t id, const SplitOptions& options = {}) {
    using mesh_detail::check;
    transparency_detail::limits(options);
    check(scene.deform.firstDraw == UINT32_MAX && scene.deform.firstVertex == UINT32_MAX &&
              scene.deform.revision == 0,
          "Split transparent draws before adding deformation ranges");
    check(id < scene.draws.size(), "Transparent split draw out of range");
    const Draw source = scene.draws[id];
    check(source.node < scene.nodes.size() && source.material < scene.materials.size() && source.indexCount &&
              source.indexCount % 3 == 0 && source.firstIndex <= scene.indices.size() &&
              source.indexCount <= scene.indices.size() - source.firstIndex,
          "Invalid transparent split draw");
    const auto original = std::span(scene.indices).subspan(source.firstIndex, source.indexCount);
    for (const auto i : original)
        check(i < scene.vertices.size() && mesh_detail::bounded(scene.vertices[i].position),
              "Invalid transparent split vertex");
    std::vector<std::uint32_t> indices(original.begin(), original.end());
    const auto added =
        transparency_detail::refine(scene.vertices, indices, options.maxEdge, options.maxTriangles);
    const auto position = [&](std::uint32_t i) {
        return i < scene.vertices.size() ? scene.vertices[i].position
                                         : added[i - scene.vertices.size()].position;
    };
    transparency_detail::arrange(indices, options, position);

    // Reuse the index range when the triangles and their order did not change.
    const bool reuse = std::ranges::equal(indices, original);
    const auto first = reuse ? source.firstIndex : static_cast<std::uint32_t>(scene.indices.size());
    const auto group = std::size_t(options.trianglesPerDraw) * 3;
    std::vector<Draw> draws;
    draws.reserve((indices.size() - 1) / group + 1);
    for (std::size_t i = 0; i < indices.size(); i += group) {
        Draw d = source;
        d.firstIndex = first + static_cast<std::uint32_t>(i);
        d.indexCount = static_cast<std::uint32_t>((std::min)(group, indices.size() - i));
        d.minimum = d.maximum = position(indices[i]);
        for (std::uint32_t j = 1; j < d.indexCount; ++j) {
            d.minimum = glm::min(d.minimum, position(indices[i + j]));
            d.maximum = glm::max(d.maximum, position(indices[i + j]));
        }
        draws.push_back(d);
    }
    const DrawSplit result{id, static_cast<std::uint32_t>(scene.draws.size()),
                           static_cast<std::uint32_t>(draws.size() - 1),
                           static_cast<std::uint32_t>(indices.size() / 3),
                           static_cast<std::uint32_t>(added.size())};
    // Check and reserve everything first. The writes below cannot throw.
    check(scene.draws.size() <= mesh_detail::drawLimit && scene.vertices.size() <= mesh_detail::vertexLimit &&
              scene.indices.size() <= mesh_detail::indexLimit,
          "Mesh scene storage limit exceeded");
    mesh_detail::grow(scene.draws, draws.size() - 1, mesh_detail::drawLimit);
    mesh_detail::grow(scene.vertices, added.size(), mesh_detail::vertexLimit);
    mesh_detail::grow(scene.indices, reuse ? 0 : indices.size(), mesh_detail::indexLimit);
    scene.vertices.insert(scene.vertices.end(), added.begin(), added.end());
    if (!reuse)
        scene.indices.insert(scene.indices.end(), indices.begin(), indices.end());
    scene.draws[id] = draws.front();
    scene.draws.insert(scene.draws.end(), draws.begin() + 1, draws.end());
    return result;
}

struct TriangleOrderLimits {
    std::uint32_t maxTriangles = 4096; // single-triangle draws in one view
    std::uint32_t maxPairs = 1u << 20; // candidate pairs compared in one view
};

enum class TriangleOrderResult {
    exact,       // every overlapping pair is drawn back to front
    approximate, // some triangles intersect or overlap in a cycle
    skipped,     // over a limit, the order from Renderer is unchanged
};

struct TriangleOrderStats {
    TriangleOrderResult result = TriangleOrderResult::exact;
    std::uint32_t triangles = 0;     // single-triangle transparent draws found
    std::uint32_t others = 0;        // larger transparent draws, left in place
    std::uint32_t pairs = 0;         // candidates compared
    std::uint32_t constraints = 0;   // pairs whose order matters
    std::uint32_t intersections = 0; // pairs that pass through one another
    std::uint32_t cycles = 0;        // times a cycle had to be broken
};

// Reorder the single-triangle draws of a prepared packet. Triangles are compared
// where they overlap on screen, across all split meshes in the view. Larger
// draws keep their position in the list. The scene must outlive this object and
// keep CPU vertices that match the drawn ones. Use one object per thread.
class TriangleOrder {
  public:
    explicit TriangleOrder(const Scene& source, TriangleOrderLimits budget = {})
        : scene(&source), limits(budget) {
        mesh_detail::check(limits.maxTriangles && limits.maxPairs, "Triangle order needs positive limits");
    }
    TriangleOrder(Scene&&, TriangleOrderLimits = {}) = delete;

    // Pass renderer.output() after prepare() and the camera given to prepare().
    // Invalid input throws std::invalid_argument and leaves the packet unchanged.
    template <std::size_t Layers>
    TriangleOrderStats apply(FramePacket<Layers>& packet, const Perspective& camera) {
        return order(packet.transparent, packet.instances, camera);
    }

    TriangleOrderStats order(std::span<unsigned> ids, std::span<const Instance> instances,
                             const Perspective& camera) {
        using mesh_detail::check;
        check(camera.valid(), "Triangle order needs a valid camera");
        TriangleOrderStats stats;
        slots.clear();
        for (std::size_t i = 0; i < ids.size(); ++i) {
            const auto id = ids[i];
            check(id < scene->draws.size() && id < instances.size(), "Invalid transparent draw ID");
            const auto& d = scene->draws[id];
            if (d.indexCount != 3) {
                ++stats.others;
                continue;
            }
            check(d.material < scene->materials.size() && d.firstIndex <= scene->indices.size() &&
                      scene->indices.size() - d.firstIndex >= 3,
                  "Invalid transparent draw range");
            slots.push_back(i);
            ++stats.triangles;
        }
        if (stats.triangles > limits.maxTriangles) {
            stats.result = TriangleOrderResult::skipped;
            return stats;
        }
        if (stats.triangles < 2)
            return stats;

        items.clear();
        items.reserve(slots.size());
        const Lens lens{glm::dmat4(camera.view()), glm::dvec2(camera.halfExtent()), camera.nearClip,
                        camera.orthographic()};
        for (const auto slot : slots)
            items.push_back(project(ids[slot], instances[ids[slot]].world, lens));
        if (!compare(stats)) {
            stats.result = TriangleOrderResult::skipped;
            return stats;
        }
        arrange(stats);
        for (std::size_t i = 0; i < slots.size(); ++i)
            ids[slots[i]] = items[sorted[i]].id;
        if (stats.intersections || stats.cycles)
            stats.result = TriangleOrderResult::approximate;
        return stats;
    }

  private:
    using Polygon = transparency_detail::Polygon;
    struct Lens {
        glm::dmat4 view;
        glm::dvec2 extent;
        double nearClip;
        bool parallel;
    };
    struct Item {
        unsigned id = 0;
        double depth = 0;        // of the centroid, along the view direction
        glm::dvec3 plane{0};     // nearness = plane.x * x + plane.y * y + plane.z
        glm::dvec3 low{0}, high{0};
        Polygon shape;           // counter-clockwise, empty when it covers no pixel
    };
    // Screen area below which an overlap is ignored, far smaller than a pixel.
    static constexpr double minimumArea = 1e-8;
    // Relative depth difference treated as touching. Vertices are 32-bit floats.
    static constexpr double tolerance = 1e-6;
    // Temporal jitter can reveal slightly more than the unjittered view.
    static constexpr double border = 1.05;

    const Scene* scene;
    TriangleOrderLimits limits;
    std::vector<std::size_t> slots;
    std::vector<Item> items;
    std::vector<std::uint32_t> sweep, sorted, offsets, targets, incoming;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> edges; // farther, nearer

    Item project(unsigned id, const glm::mat4& world, const Lens& lens) const {
        const auto& d = scene->draws[id];
        const auto model = lens.view * glm::dmat4(world);
        Item item;
        item.id = id;
        std::array<glm::dvec3, 3> corner;
        for (std::uint32_t i = 0; i < 3; ++i) {
            const auto v = scene->indices[d.firstIndex + i];
            mesh_detail::check(v < scene->vertices.size(), "Invalid transparent vertex");
            corner[i] = glm::dvec3(model * glm::dvec4(scene->vertices[v].position, 1));
            mesh_detail::check(mesh_detail::finite(corner[i]), "Nonfinite transparent vertex");
            item.depth -= corner[i].z / 3;
        }
        auto& shape = item.shape;
        for (const auto& c : corner)
            shape.add(c);
        transparency_detail::cut(shape, [&](const glm::dvec3& p) { return -p.z - lens.nearClip; });
        for (unsigned i = 0; i < shape.count; ++i) {
            auto& p = shape.p[i];
            const auto depth = (std::max)(-p.z, lens.nearClip);
            const auto scale = lens.parallel ? 1 : depth;
            p = {p.x / (scale * lens.extent.x), p.y / (scale * lens.extent.y),
                 lens.parallel ? -depth : lens.nearClip / depth};
        }
        for (const double side : {-1., 1.}) {
            transparency_detail::cut(shape, [&](const glm::dvec3& p) { return border + side * p.x; });
            transparency_detail::cut(shape, [&](const glm::dvec3& p) { return border + side * p.y; });
        }
        const auto area = shape.area();
        const bool culled = area < 0 && !scene->materials[d.material].doubleSided;
        const auto n = glm::cross(corner[1] - corner[0], corner[2] - corner[0]);
        const auto offset = glm::dot(n, corner[0]);
        const auto divisor = lens.parallel ? n.z : offset;
        if (shape.count < 3 || !(std::abs(area) > minimumArea) || culled || divisor == 0) {
            shape.count = 0;
            return item;
        }
        if (area < 0)
            std::reverse(shape.p.begin(), shape.p.begin() + shape.count);
        // Solve the plane n . p = offset for nearness in screen coordinates.
        const glm::dvec3 scaled(n.x * lens.extent.x, n.y * lens.extent.y, 0);
        item.plane = lens.parallel
                         ? glm::dvec3(-scaled.x, -scaled.y, offset) / divisor
                         : glm::dvec3(scaled.x, scaled.y, -n.z) * (lens.nearClip / divisor);
        item.low = item.high = shape.p[0];
        for (unsigned i = 1; i < shape.count; ++i) {
            item.low = glm::min(item.low, shape.p[i]);
            item.high = glm::max(item.high, shape.p[i]);
        }
        return item;
    }

    // Clamping keeps nearly edge-on triangles within their own depth range.
    static double nearness(const Item& item, const glm::dvec3& p) {
        return std::clamp(item.plane.x * p.x + item.plane.y * p.y + item.plane.z, item.low.z, item.high.z);
    }

    // Sweep along x and compare every pair whose screen bounds overlap.
    bool compare(TriangleOrderStats& stats) {
        edges.clear();
        sweep.clear();
        for (std::uint32_t i = 0; i < items.size(); ++i)
            if (items[i].shape.count)
                sweep.push_back(i);
        std::ranges::sort(sweep, [&](std::uint32_t a, std::uint32_t b) {
            return items[a].low.x != items[b].low.x ? items[a].low.x < items[b].low.x : a < b;
        });
        for (std::size_t i = 0; i < sweep.size(); ++i) {
            const auto& a = items[sweep[i]];
            for (std::size_t j = i + 1; j < sweep.size(); ++j) {
                const auto& b = items[sweep[j]];
                if (b.low.x >= a.high.x)
                    break;
                if (stats.pairs == limits.maxPairs)
                    return false;
                ++stats.pairs;
                if (a.low.y < b.high.y && b.low.y < a.high.y)
                    relate(sweep[i], sweep[j], stats);
            }
        }
        stats.constraints = static_cast<std::uint32_t>(edges.size());
        return true;
    }

    void relate(std::uint32_t first, std::uint32_t second, TriangleOrderStats& stats) {
        const auto &a = items[first], &b = items[second];
        auto overlap = a.shape;
        for (unsigned i = 0; i < b.shape.count && overlap.count; ++i) {
            const auto& p = b.shape.p[i];
            const auto e = b.shape.p[i + 1 == b.shape.count ? 0 : i + 1] - p;
            transparency_detail::cut(overlap, [&](const glm::dvec3& q) {
                return e.x * (q.y - p.y) - e.y * (q.x - p.x);
            });
        }
        if (overlap.count < 3 || !(overlap.area() > minimumArea))
            return;
        // Both depths are linear here, so the corners hold the extremes.
        double front = 0, behind = 0;
        for (unsigned i = 0; i < overlap.count; ++i) {
            const auto x = nearness(a, overlap.p[i]), y = nearness(b, overlap.p[i]);
            const auto slack = tolerance * (std::max)(std::abs(x), std::abs(y));
            if (x - y > slack)
                front = (std::max)(front, x - y);
            else if (y - x > slack)
                behind = (std::max)(behind, y - x);
        }
        if (front == 0 && behind == 0)
            return;
        if (front > 0 && behind > 0)
            ++stats.intersections;
        if (front > behind)
            edges.emplace_back(second, first);
        else
            edges.emplace_back(first, second);
    }

    // Topological order. Unrelated triangles go farthest first, then by their
    // incoming position, so equal inputs always give equal output.
    void arrange(TriangleOrderStats& stats) {
        const auto count = static_cast<std::uint32_t>(items.size());
        offsets.assign(std::size_t(count) + 1, 0);
        incoming.assign(count, 0);
        targets.resize(edges.size());
        for (const auto& [below, above] : edges) {
            ++offsets[std::size_t(below) + 1];
            ++incoming[above];
        }
        std::partial_sum(offsets.begin(), offsets.end(), offsets.begin());
        sweep.assign(offsets.begin(), offsets.end() - 1);
        for (const auto& [below, above] : edges)
            targets[sweep[below]++] = above;

        auto later =[&](std::uint32_t a, std::uint32_t b) {
            return items[a].depth != items[b].depth ? items[a].depth < items[b].depth : a > b;
        };
        std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, decltype(later)> ready(later);
        constexpr auto done = UINT32_MAX;
        for (std::uint32_t i = 0; i < count; ++i)
            if (!incoming[i])
                ready.push(i);
        sorted.clear();
        while (sorted.size() < count) {
            std::uint32_t next = done;
            if (!ready.empty()) {
                next = ready.top();
                ready.pop();
            } else {
                // Only a cycle remains. Release its farthest triangle.
                ++stats.cycles;
                for (std::uint32_t i = 0; i < count; ++i)
                    if (incoming[i] != done && (next == done || later(next, i)))
                        next = i;
            }
            incoming[next] = done;
            sorted.push_back(next);
            for (auto i = offsets[next]; i < offsets[std::size_t(next) + 1]; ++i) {
                auto& left = incoming[targets[i]];
                if (left != done && --left == 0)
                    ready.push(targets[i]);
            }
        }
    }
};
} // namespace raysynapse::render
