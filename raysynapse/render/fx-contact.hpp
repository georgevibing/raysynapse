#pragma once

#include "fx-moving.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

namespace raysynapse::render::fx {

struct Triangle {
    glm::vec3 a{}, b{}, c{}; // World metres, either winding.
};
struct Response {
    float restitution = 0.f; // Fraction of inward normal speed reversed.
    float friction = 0.f;    // Fraction of tangential speed removed per impact.
};

namespace detail {

// Balanced tree in median order. All storage reserved at world creation.
// Equal times use the original triangle order, independent of traversal and partition.
class Collider {
    using V = glm::dvec3;
    struct Node {
        Triangle triangle, previous;
        std::uint32_t index;
        glm::vec3 low{}, high{};
    };
    std::vector<Node> nodes_;
    // Optional interior poses, stored in input order rather than tree order.
    std::vector<Triangle> interior_;
    std::uint32_t segments_ = 1;
    Response response_{};
    bool moving_ = false;

    [[nodiscard]] const Triangle& pose(const Node& node, std::uint32_t sample) const {
        if (sample == 0)
            return node.previous;
        if (sample == segments_)
            return node.triangle;
        return interior_[(sample - 1) * nodes_.size() + node.index];
    }

    void partition(std::size_t first, std::size_t end) {
        if (first == end)
            return;
        // The median acquires the bounds of its whole subtree. The children
        // keep their per-face bounds until their own partition step.
        auto low = nodes_[first].low, high = nodes_[first].high;
        for (auto i = first + 1; i < end; ++i) {
            low = glm::min(low, nodes_[i].low);
            high = glm::max(high, nodes_[i].high);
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
        // Compare perpendicular distance with radius. Expanding this as
        // b*b - a*c loses the radius on a long, nearly head-on trajectory.
        const auto across = glm::cross(offset, delta);
        const double discriminant = r * r * glm::dot(delta, delta) - glm::dot(across, across);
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
        double radius, elapsed;
        std::uint32_t segment;
    };
    void moving(Contact& hit, const Node& node, const Sweep& s) const {
        using Triple = DeformingSweep::Triple;
        const auto& p = pose(node, s.segment);
        const auto& q = pose(node, s.segment + 1);
        const bool last = s.segment + 1 == segments_;
        // A node's stored bounds cover its descendants as well. Reject the
        // node's own swept face before doing any polynomial work.
        const auto low = glm::min(glm::min(p.a, glm::min(p.b, p.c)), glm::min(q.a, glm::min(q.b, q.c)));
        const auto high = glm::max(glm::max(p.a, glm::max(p.b, p.c)), glm::max(q.a, glm::max(q.b, q.c)));
        if (glm::any(glm::greaterThan(s.low, V(high))) || glm::any(glm::lessThan(s.high, V(low))))
            return;
        const Triple delta{V(q.a) - V(p.a), V(q.b) - V(p.b), V(q.c) - V(p.c)};
        const double left = 1. - s.elapsed;
        // Earlier segments need barycentric coordinates for children. The
        // triangle can deform independently after the current interval.
        if (last && delta[0] == delta[1] && delta[0] == delta[2]) {
            // Exact translation in the rest frame of the end pose.
            const auto displacement = delta[0] * left;
            Contact local;
            test(local, node, s.start + displacement, s.move - displacement, s.radius);
            if (local.time <= 1. &&
                (local.time < hit.time || (local.time == hit.time && node.index < hit.triangle))) {
                local.point -= displacement * (1. - local.time);
                local.surfaceDelta = delta[0];
                hit = local;
            }
            return;
        }
        const Triple d{delta[0] * left, delta[1] * left, delta[2] * left};
        const Triple a{V(q.a) - d[0], V(q.b) - d[1], V(q.c) - d[2]};
        DeformingSweep sweep{a, d, delta, s.start, s.move, s.radius, node.index};
        if (!last) {
            const Triple end{node.triangle.a, node.triangle.b, node.triangle.c};
            sweep.endPose = &end;
            sweep.test(hit);
        } else {
            sweep.test(hit);
        }
    }
    void query(Contact& hit, const Sweep& s, std::size_t first, std::size_t end) const {
        if (first == end)
            return;
        const auto mid = (first + end) / 2;
        const auto& node = nodes_[mid];
        if (glm::any(glm::greaterThan(s.low, V(node.high))) || glm::any(glm::lessThan(s.high, V(node.low))))
            return;
        if (moving_)
            moving(hit, node, s);
        else
            test(hit, node, s.start, s.move, s.radius);
        query(hit, s, first, mid);
        query(hit, s, mid + 1, end);
    }

  public:
    static constexpr std::uint64_t bytesPerTriangle = sizeof(Node);
    void reserve(std::uint32_t count, std::uint32_t segments = 1) {
        nodes_.reserve(count);
        interior_.reserve(count * (segments - 1));
    }
    [[nodiscard]] std::uint64_t bytes() const noexcept {
        return nodes_.capacity() * bytesPerTriangle + interior_.capacity() * sizeof(Triangle);
    }
    [[nodiscard]] bool empty() const noexcept { return nodes_.empty(); }
    [[nodiscard]] bool sampled() const noexcept { return segments_ > 1; }

    void set(std::span<const Triangle> mesh, Response response, std::span<const Triangle> previous = {},
             std::span<const std::span<const Triangle>> interior = {}) {
        if (!(response.restitution >= 0.f && response.restitution <= 1.f && response.friction >= 0.f &&
              response.friction <= 1.f))
            throw std::invalid_argument("fx.restitution and friction must be in [0,1]");
        const auto validate = [](std::span<const Triangle> triangles) {
            for (const auto& t : triangles) {
                for (const auto& p : {t.a, t.b, t.c})
                    if (!glm::all(glm::lessThanEqual(glm::abs(p), glm::vec3(1e6f))))
                        throw std::invalid_argument("fx.triangle components must be in [-1000000,1000000] m");
                const auto n = glm::cross(V(t.b) - V(t.a), V(t.c) - V(t.a));
                if (glm::dot(n, n) < 1e-24)
                    throw std::invalid_argument("fx.triangle is degenerate, require twice area >= 1e-12 m^2");
            }
        };
        validate(mesh);
        validate(previous);
        for (const auto triangles : interior)
            validate(triangles);
        nodes_.clear();
        interior_.clear();
        for (const auto triangles : interior)
            for (const auto& t : triangles)
                interior_.push_back(t);
        segments_ = interior_.empty() ? 1u : 1u + static_cast<std::uint32_t>(interior.size());
        moving_ = !previous.empty();
        for (std::uint32_t i = 0; i < mesh.size(); ++i)
            nodes_.push_back({mesh[i], moving_ ? previous[i] : mesh[i], i, mesh[i].a, mesh[i].a});
        // Enclose every input pose once, rather than at every level of the tree.
        for (std::uint32_t j = moving_ ? 0u : segments_; j <= segments_; ++j)
            for (auto& node : nodes_) {
                const auto& t = pose(node, j);
                node.low = glm::min(node.low, glm::min(t.a, glm::min(t.b, t.c)));
                node.high = glm::max(node.high, glm::max(t.a, glm::max(t.b, t.c)));
            }
        partition(0, nodes_.size());
        response_ = response;
    }
    void finishStep() noexcept {
        moving_ = false;
        segments_ = 1;
        interior_.clear();
    }
    [[nodiscard]] Contact sweep(V start, V move, double radius, double elapsed) const {
        const auto interval = [&](V origin, V delta, double localElapsed, std::uint32_t segment) {
            Contact hit;
            query(hit,
                  {origin, delta, glm::min(origin, origin + delta) - radius,
                   glm::max(origin, origin + delta) + radius, radius, localElapsed, segment},
                  0, nodes_.size());
            return hit;
        };
        if (!sampled())
            return interval(start, move, elapsed, 0);

        // 'move' is the remaining particle displacement after any earlier bounces.
        // Split that chord, preserving one analytic integration and one contact
        // budget for the entire tick. At the seam the incoming interval wins.
        double begin = 0.;
        for (std::uint32_t i = 0; i < segments_; ++i) {
            const double last = double(i + 1) / segments_;
            if (last <= elapsed)
                continue;
            const double end = (last - elapsed) / (1. - elapsed);
            const double local = std::clamp(elapsed * segments_ - i, 0., 1.);
            auto hit = interval(start + move * begin, move * (end - begin), local, i);
            if (hit.time <= 1.) {
                if (i + 1 == segments_)
                    hit.endPosition = hit.point + hit.surfaceDelta * ((1. - local) * (1. - hit.time));
                hit.time = begin + hit.time * (end - begin);
                hit.surfaceDelta *= double(segments_);
                return hit;
            }
            begin = end;
        }
        return {};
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
} // namespace raysynapse::render::fx
