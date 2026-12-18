#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

namespace engine::render::fx {

struct Triangle {
    glm::vec3 a{}, b{}, c{}; // World metres, either winding.
};
struct Response {
    float restitution = 0.f; // Fraction of inward normal speed reversed.
    float friction = 0.f;    // Fraction of tangential speed removed per impact.
};

namespace detail {

struct Contact {
    double time = 2.; // Fraction of this segment. Values above one mean no hit.
    glm::dvec3 point{}, normal{};
    std::uint32_t triangle = UINT32_MAX;
};

// Balanced tree in median order. One allocation at world creation, even on replacement.
// Equal times use the original triangle order, independent of traversal and partition.
class Collider {
    using V = glm::dvec3;
    struct Node {
        Triangle triangle;
        std::uint32_t index;
        glm::vec3 low{}, high{};
    };
    std::vector<Node> nodes_;
    Response response_{};

    void partition(std::size_t first, std::size_t end) {
        if (first == end)
            return;
        auto low = nodes_[first].triangle.a, high = low;
        for (auto i = first; i < end; ++i) {
            const auto& t = nodes_[i].triangle;
            low = glm::min(low, glm::min(t.a, glm::min(t.b, t.c)));
            high = glm::max(high, glm::max(t.a, glm::max(t.b, t.c)));
        }
        const auto size = high - low;
        int axis = size.x > size.y ? 0 : 1;
        if (size.z > size[axis])
            axis = 2;
        const auto centroid = [axis](const Triangle& t) { return t.a[axis] + t.b[axis] + t.c[axis]; };
        const auto mid = (first + end) / 2;
        std::nth_element(nodes_.begin() + first, nodes_.begin() + mid, nodes_.begin() + end,
                         [&](const Node& a, const Node& b) {
                             const auto x = centroid(a.triangle), y = centroid(b.triangle);
                             return x == y ? a.index < b.index : x < y;
                         });
        nodes_[mid].low = low;
        nodes_[mid].high = high;
        partition(first, mid);
        partition(mid + 1, end);
    }

    // First entering root of |offset + t * delta|^2 = r^2. The rationalized root
    // avoids subtracting nearly equal distances near the start of a sweep.
    static double entering(V offset, V delta, double r) {
        const double b = glm::dot(offset, delta);
        if (b >= 0.)
            return 2.;
        const double c = glm::dot(offset, offset) - r * r;
        if (c <= 0.)
            return 0.;
        const double discriminant = b * b - glm::dot(delta, delta) * c;
        if (discriminant <= 0.)
            return 2.;
        return c / (std::sqrt(discriminant) - b);
    }

    // Cast the centre against the triangle expanded by the physical radius.
    // Test only the patch nearest each feature, including initial inward overlap.
    static void test(Contact& hit, const Node& node, V start, V move, double r) {
        const V v[]{node.triangle.a, node.triangle.b, node.triangle.c};
        const auto n = glm::normalize(glm::cross(v[1] - v[0], v[2] - v[0]));
        const auto earlier = [&](double t) {
            return t <= 1. && (t < hit.time || (t == hit.time && node.index < hit.triangle));
        };
        const double distance = glm::dot(start - v[0], n);
        const double speed = glm::dot(move, n);
        if (std::abs(distance) > r && (distance * speed >= 0. || std::abs(distance) - r > std::abs(speed)))
            return;
        if (speed != 0. && distance * speed <= 0.) {
            const double t = std::max(0., (std::abs(distance) - r) / std::abs(speed));
            if (earlier(t)) {
                const auto centre = start + t * move;
                const auto point = centre - glm::dot(centre - v[0], n) * n;
                bool inside = true;
                for (int i = 0; i < 3; ++i)
                    inside &= glm::dot(glm::cross(v[(i + 1) % 3] - v[i], point - v[i]), n) >= 0.;
                if (inside) {
                    hit = {t, point, speed < 0. ? n : -n, node.index};
                    return;
                }
            }
        }
        for (int i = 0; i < 3; ++i) {
            const V a = v[i], edge = v[(i + 1) % 3] - a, offset = start - a;
            const auto project = [&](V x) { return glm::dot(x, edge) / glm::dot(edge, edge); };
            // Remove motion along the edge to solve the finite cylinder in 2D.
            const double te = entering(offset - project(offset) * edge, move - project(move) * edge, r);
            if (earlier(te)) {
                const auto d = offset + te * move;
                const double u = project(d);
                if (u >= 0. && u <= 1. && glm::dot(d, glm::cross(edge, n)) >= 0.) {
                    const V radial = d - u * edge;
                    if (glm::dot(radial, radial) > 0.)
                        hit = {te, a + u * edge, glm::normalize(radial), node.index};
                }
            }
            const double tv = entering(offset, move, r);
            if (earlier(tv)) {
                const auto d = offset + tv * move;
                if (glm::dot(d, edge) <= 0. && glm::dot(d, v[(i + 2) % 3] - a) <= 0. && glm::dot(d, d) > 0.)
                    hit = {tv, a, glm::normalize(d), node.index};
            }
        }
    }

    struct Sweep {
        V start, move, low, high;
        double radius;
    };
    void query(Contact& hit, const Sweep& s, std::size_t first, std::size_t end) const {
        if (first == end)
            return;
        const auto mid = (first + end) / 2;
        const auto& node = nodes_[mid];
        if (glm::any(glm::greaterThan(s.low, V(node.high))) || glm::any(glm::lessThan(s.high, V(node.low))))
            return;
        test(hit, node, s.start, s.move, s.radius);
        query(hit, s, first, mid);
        query(hit, s, mid + 1, end);
    }

  public:
    static constexpr std::uint64_t bytesPerTriangle = sizeof(Node);
    void reserve(std::uint32_t count) { nodes_.reserve(count); }
    [[nodiscard]] std::uint64_t bytes() const noexcept { return nodes_.capacity() * bytesPerTriangle; }
    [[nodiscard]] bool empty() const noexcept { return nodes_.empty(); }

    void set(std::span<const Triangle> mesh, Response response) {
        if (!(response.restitution >= 0.f && response.restitution <= 1.f && response.friction >= 0.f &&
              response.friction <= 1.f))
            throw std::invalid_argument("fx.restitution and friction must be in [0,1]");
        for (const auto& t : mesh) {
            for (const auto& p : {t.a, t.b, t.c})
                if (!glm::all(glm::lessThanEqual(glm::abs(p), glm::vec3(1e6f))))
                    throw std::invalid_argument("fx.triangle components must be in [-1000000,1000000] m");
            const auto n = glm::cross(V(t.b) - V(t.a), V(t.c) - V(t.a));
            if (glm::dot(n, n) < 1e-24)
                throw std::invalid_argument("fx.triangle is degenerate, require twice area >= 1e-12 m^2");
        }
        nodes_.clear();
        for (const auto& t : mesh)
            nodes_.push_back({t, static_cast<std::uint32_t>(nodes_.size())});
        partition(0, nodes_.size());
        response_ = response;
    }
    [[nodiscard]] Contact sweep(V start, V move, double radius) const {
        Contact best;
        query(best,
              {start, move, glm::min(start, start + move) - radius, glm::max(start, start + move) + radius,
               radius},
              0, nodes_.size());
        return best;
    }
    [[nodiscard]] V respond(V v, V n) const {
        const double inward = glm::dot(v, n);
        if (inward >= 0.)
            return v;
        const V normal = inward * n;
        return (v - normal) * (1. - response_.friction) - normal * double(response_.restitution);
    }
};
} // namespace detail
} // namespace engine::render::fx
