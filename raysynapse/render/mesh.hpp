#pragma once

#include "geometry.hpp"
#include "camera.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>

namespace raysynapse::render {
namespace mesh_detail {
// Limits of a scene that is built or extended in code: by MeshBuilder, MeshStream, splitDraw and the detail levels. They
// refuse a larger one. A scene pack can hold more. The device may impose smaller caps.
inline constexpr std::size_t vertexLimit = 16'000'000, indexLimit = 96'000'000, drawLimit = 65'536;
inline void check(bool valid, const char* message) {
    if (!valid)
        throw std::invalid_argument(message);
}
inline void sizes(std::size_t vertices, std::size_t indices) {
    check(vertices && vertices <= vertexLimit && indices && indices <= indexLimit && indices % 3 == 0,
          "Expected triangle data within vertex and index limits");
}
inline bool finite(auto v) {
    return !glm::any(glm::isnan(v)) && !glm::any(glm::isinf(v));
}
// Keep culling arithmetic finite after combining a transform and local bounds.
inline bool bounded(auto v) {
    return glm::all(glm::lessThanEqual(glm::abs(v), decltype(v)(1e12f)));
}
inline bool unit(float v) {
    return v >= 0 && v <= 1;
}
inline bool color(glm::vec4 v) {
    return unit(v.x) && unit(v.y) && unit(v.z) && unit(v.w);
}
inline void attributes(const Vertex& v) {
    check(bounded(v.position) && bounded(v.uv) && color(v.color), "Invalid mesh position, UV or colour");
}
inline void frame(const Vertex& v) {
    const auto t = glm::vec3(v.tangent);
    check(std::abs(glm::dot(v.normal, v.normal) - 1) < .001f && std::abs(glm::dot(t, t) - 1) < .001f &&
              std::abs(glm::dot(v.normal, t)) < .001f && std::abs(v.tangent.w) == 1,
          "Supply orthonormal mesh frames or call recomputeFrames");
}
inline void texture(const Texture& t) {
    const bool bc = t.format == Format::bc7 || t.format == Format::bc7srgb;
    check(t.width && t.height && t.width <= 16384 && t.height <= 16384 && t.format <= Format::bc7srgb &&
              t.levels && t.levels <= static_cast<unsigned>(std::bit_width((std::max)(t.width, t.height))) &&
              (!bc || (t.width % 4 == 0 && t.height % 4 == 0)),
          "Invalid texture dimensions, format or mip count");
    std::uint64_t bytes = 0;
    for (unsigned i = 0; i < t.levels; ++i) {
        const std::uint64_t w = (std::max)(1u, t.width >> i), h = (std::max)(1u, t.height >> i);
        bytes += bc ? ((w + 3) / 4) * ((h + 3) / 4) * 16 : w * h * (t.format == Format::rgba16f ? 8 : 4);
    }
    check(bytes == t.bytes.size(), "Invalid texture data, expected tightly packed mips");
}
inline void transform(const glm::mat4& m) {
    for (int i = 0; i < 4; ++i)
        check(bounded(m[i]) && m[i].w == (i == 3 ? 1.f : 0.f), "Expected a finite affine transform");
    const auto det = glm::determinant(m);
    check(std::isfinite(det) && det > 0, "Use an invertible transform and bake reflections into geometry");
    const auto inverse = glm::inverse(m);
    for (int i = 0; i < 4; ++i)
        check(finite(inverse[i]), "Nonfinite inverse transform");
}
template <typename T> inline void grow(std::vector<T>& buffer, std::size_t count, std::size_t limit) {
    check(count <= limit - buffer.size(), "Mesh scene storage limit exceeded");
    const auto end = buffer.size() + count;
    if (end > buffer.capacity())
        buffer.reserve((std::min)(limit, (std::max)(end, buffer.capacity() * 2)));
}
} // namespace mesh_detail

// Area-weighted vertex normals. Split sharp corners and mirrored UV islands
// into separate vertices. Geometry remains unchanged on validation failure.
inline void recomputeFrames(Geometry& geometry) {
    using mesh_detail::check;
    auto& vertices = geometry.vertices;
    const auto& indices = geometry.indices;
    const auto count = indices.empty() ? vertices.size() : indices.size();
    mesh_detail::sizes(vertices.size(), count);
    for (const auto& v : vertices)
        mesh_detail::attributes(v);
    struct Sum {
        glm::dvec3 normal{0}, u{0}, v{0};
    };
    std::vector<Sum> sums(vertices.size());
    const auto index = [&](std::size_t i) {
        const auto id = indices.empty() ? i : indices[i];
        check(id < vertices.size(), "Out-of-range triangle index");
        return id;
    };
    for (std::size_t i = 0; i < count; i += 3) {
        const auto a = index(i), b = index(i + 1), c = index(i + 2);
        const auto p = glm::dvec3(vertices[a].position);
        const auto e = glm::dvec3(vertices[b].position) - p, f = glm::dvec3(vertices[c].position) - p;
        const auto n = glm::cross(e, f);
        check(glm::dot(n, n) > 0, "Cannot generate a normal for a degenerate triangle");
        for (auto id : {a, b, c})
            sums[id].normal += n;

        const auto uv = glm::dvec2(vertices[a].uv);
        const auto s = glm::dvec2(vertices[b].uv) - uv, t = glm::dvec2(vertices[c].uv) - uv;
        const auto det = s.x * t.y - s.y * t.x;
        if (det != 0) {
            const auto u = (e * t.y - f * s.y) / det, v = (f * s.x - e * t.x) / det;
            for (auto id : {a, b, c}) {
                sums[id].u += u;
                sums[id].v += v;
            }
        }
    }
    for (const auto& sum : sums)
        check(glm::dot(sum.normal, sum.normal) > 0,
              "Unused vertex or cancelling normals, check winding and seams");
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        const auto& sum = sums[i];
        const auto n = glm::normalize(sum.normal);
        auto u = sum.u - n * glm::dot(sum.u, n);
        // Missing or collapsed UVs still need a stable orthogonal basis.
        if (glm::dot(u, u) <= 1e-20 * glm::dot(sum.u, sum.u)) {
            const auto axis = std::abs(n.x) < .8 ? glm::dvec3(1, 0, 0) : glm::dvec3(0, 1, 0);
            u = axis - n * glm::dot(axis, n);
        }
        u = glm::normalize(u);
        const float sign = glm::dot(glm::cross(n, u), sum.v) < 0 ? -1.f : 1.f;
        vertices[i].normal = glm::vec3(n);
        vertices[i].tangent = glm::vec4(glm::vec3(u), sign);
    }
}

[[nodiscard]] inline Geometry triangles(std::span<const glm::vec3> positions,
                                        std::span<const std::uint32_t> indices = {},
                                        std::span<const glm::vec2> uv = {},
                                        std::span<const glm::vec4> colors = {}) {
    const auto count = positions.size();
    mesh_detail::sizes(count, indices.empty() ? count : indices.size());
    mesh_detail::check((uv.empty() || uv.size() == count) && (colors.empty() || colors.size() == count),
                       "Expected one UV and colour per position when supplied");
    Geometry g;
    g.vertices.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        g.vertices.push_back({positions[i], glm::vec3(0), uv.empty() ? glm::vec2(0) : uv[i], glm::vec4(0),
                              colors.empty() ? glm::vec4(1) : colors[i]});
    if (indices.empty()) {
        g.indices.resize(count);
        std::iota(g.indices.begin(), g.indices.end(), 0u);
    } else
        g.indices.assign(indices.begin(), indices.end());
    recomputeFrames(g);
    return g;
}

// The token protects against foreign and expired handles even when builders
// reuse memory. It owns no geometry, textures, scene or device resources.
class MeshBuilder {
    struct Token {};
    template <class T> class Handle {
        friend class MeshBuilder;
        std::shared_ptr<const Token> owner;
        std::uint32_t slot;
        Handle(const std::shared_ptr<const Token>& token, std::size_t i)
            : owner(token), slot(static_cast<std::uint32_t>(i)) {}

      public:
        [[nodiscard]] std::uint32_t index() const noexcept { return slot; }
    };

  public:
    using MaterialId = Handle<Material>;
    using GeometryId = Handle<Geometry>;
    using TextureId = Handle<Texture>;
    using NodeId = Handle<Node>;
    struct Maps {
        std::optional<TextureId> albedo{}, normal{}, orm{};
    };

    MeshBuilder() = default;
    MeshBuilder(const MeshBuilder&) = delete;
    MeshBuilder& operator=(const MeshBuilder&) = delete;

    void reserve(std::size_t nodes, std::size_t draws) {
        mesh_detail::check(nodes <= mesh_detail::drawLimit && draws <= mesh_detail::drawLimit,
                           "Invalid node or draw capacity");
        scene.nodes.reserve(nodes);
        scene.draws.reserve(draws);
    }

    [[nodiscard]] TextureId texture(Texture t) {
        mesh_detail::texture(t);
        mesh_detail::grow(scene.textures, 1, 4096);
        scene.textures.push_back(std::move(t));
        return {token, scene.textures.size() - 1};
    }

    [[nodiscard]] MaterialId material(Material m) { return material(std::move(m), Maps{}); }
    [[nodiscard]] MaterialId material(Material m, Maps maps) {
        using mesh_detail::check;
        using mesh_detail::unit;
        check(mesh_detail::color(m.base) && unit(m.roughness) && unit(m.metallic) && unit(m.cutoff) &&
                  (m.coat == -1 || unit(m.coat)) && unit(m.reflection) && m.normalScale >= 0 &&
                  m.normalScale <= 8 && glm::all(glm::greaterThanEqual(m.emissive, glm::vec3(0))) &&
                  glm::all(glm::lessThanEqual(m.emissive, glm::vec3(65504))),
              "Invalid mesh material factors");
        m.checkDisplacement();
        check(m.albedo == -1 && m.normal == -1 && m.orm == -1, "Bind textures through MeshBuilder::Maps");
        lobes::validate(m.lobes, m.name);
        const auto map = [&](const std::optional<TextureId>& id, bool color) {
            if (!id)
                return -1;
            const auto index = resolve(*id);
            const auto format = scene.textures[index].format;
            check((format == Format::srgb8 || format == Format::bc7srgb) == color,
                  "Expected sRGB albedo and linear normal and ORM maps");
            return static_cast<int>(index);
        };
        m.albedo = map(maps.albedo, true);
        m.normal = map(maps.normal, false);
        m.orm = map(maps.orm, false);
        mesh_detail::grow(scene.materials, 1, 16384);
        scene.materials.push_back(std::move(m));
        return {token, scene.materials.size() - 1};
    }

    // Register once. Ordered section sizes are in indices and cover the
    // complete mesh. Cache bounds here, never per placement or per frame.
    [[nodiscard]] GeometryId geometry(Geometry data, std::span<const std::uint32_t> sections = {}) {
        using namespace mesh_detail;
        if (data.indices.empty()) {
            sizes(data.vertices.size(), data.vertices.size());
            data.indices.resize(data.vertices.size());
            std::iota(data.indices.begin(), data.indices.end(), 0u);
        }
        sizes(data.vertices.size(), data.indices.size());
        check(sections.size() <= drawLimit, "Too many mesh sections");
        for (const auto& v : data.vertices) {
            attributes(v);
            frame(v);
        }
        const auto base = static_cast<std::uint32_t>(scene.vertices.size());
        const auto first = static_cast<std::uint32_t>(scene.indices.size());
        const auto count = static_cast<std::uint32_t>(data.indices.size());
        Entry entry;
        entry.parts.reserve(sections.size());
        std::uint32_t offset = 0;
        auto part = [&](std::uint32_t length) {
            check(length && length % 3 == 0 && length <= count - offset, "Invalid mesh section index count");
            Draw d{0, 0, first + offset, length, {}, {}};
            for (std::uint32_t j = 0; j < length; ++j) {
                auto& index = data.indices[offset + j];
                check(index < data.vertices.size(), "Out-of-range mesh index");
                const auto p = data.vertices[index].position;
                if (j == 0)
                    d.minimum = d.maximum = p;
                else {
                    d.minimum = glm::min(d.minimum, p);
                    d.maximum = glm::max(d.maximum, p);
                }
                index += base;
            }
            offset += length;
            return d;
        };
        if (sections.empty())
            entry.whole = part(count);
        else {
            for (auto length : sections)
                entry.parts.push_back(part(length));
            check(offset == count, "Mesh sections must cover the entire index buffer");
            entry.whole = {0, 0, first, count, entry.parts.front().minimum, entry.parts.front().maximum};
            for (const auto& d : entry.parts) {
                entry.whole.minimum = glm::min(entry.whole.minimum, d.minimum);
                entry.whole.maximum = glm::max(entry.whole.maximum, d.maximum);
            }
        }
        grow(entries, 1, drawLimit);
        if (scene.vertices.empty()) {
            scene.vertices = std::move(data.vertices);
            scene.indices = std::move(data.indices);
        } else {
            grow(scene.vertices, data.vertices.size(), vertexLimit);
            grow(scene.indices, data.indices.size(), indexLimit);
            scene.vertices.insert(scene.vertices.end(), data.vertices.begin(), data.vertices.end());
            scene.indices.insert(scene.indices.end(), data.indices.begin(), data.indices.end());
        }
        entries.push_back(std::move(entry));
        return {token, entries.size() - 1};
    }

    NodeId group(glm::mat4 local = glm::mat4(1), std::optional<NodeId> parent = {}, std::string name = {}) {
        return add(node(local, parent, std::move(name), 0));
    }

    NodeId mesh(const GeometryId& shape, const MaterialId& finish, glm::mat4 local = glm::mat4(1),
                std::optional<NodeId> parent = {}, std::string name = {}) {
        const auto& entry = entries[resolve(shape)];
        return place(entry.whole, resolve(finish), node(local, parent, std::move(name), 1));
    }

    NodeId mesh(Geometry data, const MaterialId& finish, glm::mat4 local = glm::mat4(1),
                std::optional<NodeId> parent = {}, std::string name = {}) {
        const auto mat = resolve(finish);
        auto n = node(local, parent, std::move(name), 1);
        auto shape = geometry(std::move(data));
        return place(entries[shape.index()].whole, mat, std::move(n));
    }

    NodeId mesh(const GeometryId& shape, std::span<const MaterialId> finishes, glm::mat4 local = glm::mat4(1),
                std::optional<NodeId> parent = {}, std::string name = {}) {
        const auto& parts = entries[resolve(shape)].parts;
        mesh_detail::check(!parts.empty() && parts.size() == finishes.size(),
                           "Supply one material per mesh section");
        for (const auto& finish : finishes)
            resolve(finish);
        auto id = add(node(local, parent, std::move(name), parts.size()));
        for (std::size_t i = 0; i < parts.size(); ++i) {
            Draw d = parts[i];
            d.node = id.index();
            d.material = finishes[i].index();
            scene.draws.push_back(d);
        }
        return id;
    }

    [[nodiscard]] Scene finish() {
        token = std::make_shared<Token>();
        entries.clear();
        return std::exchange(scene, Scene{});
    }

  private:
    struct Entry {
        Draw whole{};
        std::vector<Draw> parts;
    };
    std::shared_ptr<const Token> token = std::make_shared<Token>();
    Scene scene;
    std::vector<Entry> entries;

    template <class T> std::uint32_t resolve(const Handle<T>& id) const {
        mesh_detail::check(id.owner == token, "Foreign or expired mesh handle");
        return id.slot;
    }
    Node node(glm::mat4 local, const std::optional<NodeId>& parent, std::string name, std::size_t draws) {
        mesh_detail::transform(local);
        Node n{std::move(name), -1, local, local};
        if (parent) {
            const auto p = resolve(*parent);
            n.parent = static_cast<int>(p);
            n.world = scene.nodes[p].world * local;
            mesh_detail::transform(n.world);
        }
        mesh_detail::grow(scene.nodes, 1, mesh_detail::drawLimit);
        mesh_detail::grow(scene.draws, draws, mesh_detail::drawLimit);
        return n;
    }
    NodeId add(Node n) {
        scene.nodes.push_back(std::move(n));
        return {token, scene.nodes.size() - 1};
    }
    NodeId place(Draw d, std::uint32_t material, Node n) {
        auto id = add(std::move(n));
        d.node = id.index();
        d.material = material;
        scene.draws.push_back(d);
        return id;
    }
};

struct MeshHit {
    std::size_t draw;
    std::uint32_t triangle; // relative to the draw
    float distance;         // from Ray::origin
    glm::vec3 position, normal, barycentric;
    glm::vec2 uv;
};

namespace mesh_detail {
// A ray expressed in a frame where it runs along (0,0,t), so the same
// two-dimensional edge test works at any orientation. Built once per query.
struct RayFrame {
    glm::dvec3 origin, direction;
    int x, y, z;
    [[nodiscard]] glm::dvec3 project(glm::dvec3 v) const {
        const auto t = v[z] / direction[z];
        return {v[x] - t * direction[x], v[y] - t * direction[y], t};
    }
};

[[nodiscard]] inline RayFrame rayFrame(const Ray& ray) {
    check(finite(ray.origin) && std::abs(glm::dot(ray.direction, ray.direction) - 1) < .001f &&
              ray.distance > 0 && std::isfinite(ray.distance),
          "Expected a finite ray with unit direction and positive reach");
    RayFrame f{glm::dvec3(ray.origin), glm::dvec3(ray.direction), 0, 0, 0};
    const auto a = glm::abs(f.direction);
    f.z = a.x > a.y ? 0 : 1;
    if (a.z > a[f.z])
        f.z = 2;
    f.x = (f.z + 1) % 3;
    f.y = (f.z + 2) % 3;
    return f;
}

inline void checkDraw(const Scene& scene, const Draw& d) {
    check(d.node < scene.nodes.size() && d.material < scene.materials.size() &&
              d.firstIndex <= scene.indices.size() && d.indexCount <= scene.indices.size() - d.firstIndex &&
              d.indexCount % 3 == 0,
          "Invalid picking draw");
}

// The exact nearest-triangle test for one validated draw. A triangle replaces
// the current hit when it is closer, or equally close with a lower draw ID.
// Within a draw the lowest triangle wins a tie. Visiting draws in any order
// therefore returns the same hit as visiting them in ascending order.
inline void intersect(const Scene& scene, const RayFrame& f, std::size_t id, double& limit,
                      std::optional<MeshHit>& hit) {
    using V = glm::dvec3;
    const auto& d = scene.draws[id];
    const auto& world = scene.nodes[d.node].world;
    const glm::dmat3 axes(world);
    const glm::dmat3 basis(f.project(axes[0]), f.project(axes[1]), f.project(axes[2]));
    const auto offset = f.project(V(world[3]) - f.origin);
    // Reject disjoint projected boxes before visiting their triangles.
    const V lo(d.minimum), hi(d.maximum), half = (hi - lo) * .5;
    const auto center = basis * ((lo + hi) * .5) + offset;
    const auto extent =
        glm::abs(basis[0]) * half.x + glm::abs(basis[1]) * half.y + glm::abs(basis[2]) * half.z;
    if (std::abs(center.x) > extent.x || std::abs(center.y) > extent.y || center.z + extent.z < 0 ||
        center.z - extent.z > limit)
        return;
    const auto edge = [](V u, V v) { return u.x * v.y - u.y * v.x; };
    const auto vertex = [&](std::uint32_t i) -> const Vertex& {
        const auto v = scene.indices[static_cast<std::size_t>(d.firstIndex) + i];
        check(v < scene.vertices.size(), "Invalid picking vertex");
        return scene.vertices[v];
    };
    const bool doubleSided = scene.materials[d.material].doubleSided;
    // The ray runs along z through x = y = 0. A triangle on one side of it in x or y cannot be hit,
    // and nearly all of a large mesh leaves here after one or two dot products for each corner.
    const auto beside = [&](int axis, const Vertex& p, const Vertex& q, const Vertex& r) {
        const auto at = [&](const Vertex& a) {
            return basis[0][axis] * a.position.x + basis[1][axis] * a.position.y + basis[2][axis] * a.position.z + offset[axis];
        };
        const double a = at(p), b = at(q), c = at(r);
        return (a > 0 && b > 0 && c > 0) || (a < 0 && b < 0 && c < 0);
    };
    for (std::uint32_t j = 0; j < d.indexCount; j += 3) {
        const auto &p = vertex(j), &q = vertex(j + 1), &r = vertex(j + 2);
        if (beside(0, p, q, r) || beside(1, p, q, r))
            continue;
        const auto u = basis * V(p.position) + offset, v = basis * V(q.position) + offset,
                   w = basis * V(r.position) + offset;
        const V weights(edge(v, w), edge(w, u), edge(u, v));
        if (glm::any(glm::lessThan(weights, V(0))) && glm::any(glm::greaterThan(weights, V(0))))
            continue;
        const double area = weights.x + weights.y + weights.z;
        if (area == 0 || (!doubleSided && area * f.direction[f.z] > 0))
            continue;
        const V bary = weights / area;
        const auto distance = glm::dot(bary, V(u.z, v.z, w.z));
        if (!(distance >= 0 && distance <= limit) || (hit && distance == limit && id >= hit->draw))
            continue;
        auto normal =
            glm::cross(axes * (V(q.position) - V(p.position)), axes * (V(r.position) - V(p.position)));
        if (!(glm::dot(normal, normal) > 0))
            continue;
        if (glm::dot(f.direction, normal) > 0)
            normal = -normal;
        const auto uv = glm::dvec2(p.uv) * bary.x + glm::dvec2(q.uv) * bary.y + glm::dvec2(r.uv) * bary.z;
        hit = MeshHit{id,
                      j / 3,
                      static_cast<float>(distance),
                      glm::vec3(f.origin + distance * f.direction),
                      glm::vec3(glm::normalize(normal)),
                      glm::vec3(bary),
                      glm::vec2(uv)};
        limit = distance;
    }
}
} // namespace mesh_detail

// Closest visible CPU triangle. Ties resolve to the lowest draw ID, then the
// lowest triangle. game::Picker shares the same per-draw test.
[[nodiscard]] inline std::optional<MeshHit> raycast(const Scene& scene, const Ray& ray) {
    using mesh_detail::check;
    const auto frame = mesh_detail::rayFrame(ray);
    std::vector<bool> visible;
    visible.reserve(scene.nodes.size());
    for (const auto& n : scene.nodes) {
        check(n.parent >= -1 && (n.parent < 0 || static_cast<std::size_t>(n.parent) < visible.size()),
              "Invalid picking hierarchy");
        visible.push_back(n.visible && (n.parent < 0 || visible[static_cast<std::size_t>(n.parent)]));
    }
    std::optional<MeshHit> hit;
    double limit = ray.distance;
    for (std::size_t id = 0; id < scene.draws.size(); ++id) {
        mesh_detail::checkDraw(scene, scene.draws[id]);
        if (visible[scene.draws[id].node])
            mesh_detail::intersect(scene, frame, id, limit, hit);
    }
    return hit;
}
} // namespace raysynapse::render
