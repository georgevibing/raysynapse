#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace raysynapse::render::fx::detail {

struct Contact {
    double time = 2.; // Fraction of this segment. Values above one mean no hit.
    glm::dvec3 point{}, normal{};
    std::uint32_t triangle = UINT32_MAX;
    glm::dvec3 surfaceDelta{}; // Local surface velocity in metres per tick after remapping the segment.
    glm::dvec3 endPosition{};  // End of tick material point for a sampled collider.
};

// Squared distance to a moving vertex, edge line or face plane minus radius
// squared, with denominators cleared, crosses zero at contact. Degree <= 6.
// Isolate all sign-changing roots by splitting at stationary points. No
// allocation, at most six derivative levels and 56 bisections per bracket.
struct ContactPolynomial {
    std::array<double, 7> c{};
    struct Roots {
        std::array<double, 6> t{};
        int count = 0;
    };
    template <class Evaluate> [[nodiscard]] Roots roots(int degree, const Evaluate& eval) const {
        while (degree && !c[degree])
            --degree;
        Roots result;
        if (!degree)
            return result;
        if (degree == 1) {
            const double t = -c[0] / c[1];
            if (t > 0. && t <= 1.)
                result.t[result.count++] = t;
            return result;
        }
        ContactPolynomial derivative;
        for (int i = 1; i <= degree; ++i)
            derivative.c[i - 1] = i * c[i];
        const auto turns = derivative.roots(degree - 1);
        double begin = 0., fa = eval(0.);
        for (int i = 0; i <= turns.count; ++i) {
            const double end = i < turns.count ? turns.t[i] : 1.;
            if (end <= begin)
                continue;
            const double fb = eval(end);
            if (fb == 0.)
                result.t[result.count++] = end;
            else if ((fa < 0. && fb > 0.) || (fa > 0. && fb < 0.)) {
                double a = begin, b = end;
                for (int step = 0; step < 56; ++step) {
                    const double m = .5 * (a + b);
                    if (m == a || m == b)
                        break;
                    if ((eval(m) < 0.) == (fa < 0.))
                        a = m;
                    else
                        b = m;
                }
                result.t[result.count++] = .5 * (a + b);
            }
            begin = end;
            fa = fb;
        }
        return result;
    }
    // Power coefficients suffice to split at derivative roots. Evaluate the
    // final gap directly from the geometry below, preserving small radii when
    // the total travel is many orders of magnitude larger than the particle.
    [[nodiscard]] Roots roots(int degree) const {
        return roots(degree, [&](double t) {
            double value = c[degree];
            for (int i = degree - 1; i >= 0; --i)
                value = value * t + c[i];
            return value;
        });
    }
};

// Vertex i starts at a[i] and moves d[i] over the remaining part of a tick.
// delta spans the whole pose interval, even after a prior bounce.
struct DeformingSweep {
    using V = glm::dvec3;
    using Triple = std::array<V, 3>;
    Triple a, d, delta;
    V start, move;
    double radius;
    std::uint32_t index;
    const Triple* endPose = nullptr;

    void consider(Contact& hit, double t) const {
        if (t > hit.time || (t == hit.time && index >= hit.triangle))
            return;
        const V p = start + t * move;
        const Triple v{a[0] + t * d[0], a[1] + t * d[1], a[2] + t * d[2]};
        const auto normal = glm::cross(v[1] - v[0], v[2] - v[0]);
        const double area = glm::dot(normal, normal);
        // Select the nearest finite feature. If the triangle folds to a line,
        // edge and vertex tests still work without dividing by the face area.
        V weights{};
        if (area > 0.) {
            const double b = glm::dot(glm::cross(p - v[0], v[2] - v[0]), normal) / area;
            const double c = glm::dot(glm::cross(v[1] - v[0], p - v[0]), normal) / area;
            if (b >= 0. && c >= 0. && b + c <= 1.)
                weights = {1. - b - c, b, c};
        }
        if (weights == V(0.)) {
            double best = 1e100;
            for (int i = 0; i < 3; ++i) {
                const int j = (i + 1) % 3;
                const V e = v[j] - v[i];
                const double len = glm::dot(e, e);
                const double u = len > 0. ? std::clamp(glm::dot(p - v[i], e) / len, 0., 1.) : 0.;
                const V r = p - v[i] - u * e;
                if (glm::dot(r, r) < best) {
                    best = glm::dot(r, r);
                    weights = V(0.);
                    weights[i] = 1. - u;
                    weights[j] = u;
                }
            }
        }
        const auto mix = [&](const Triple& x) {
            return x[0] * weights.x + x[1] * weights.y + x[2] * weights.z;
        };
        const V point = mix(v), diff = p - point, relative = move - mix(d);
        const double length = glm::length(diff);
        const double tolerance = 1e-9 + radius * 1e-7;
        if (length > radius + tolerance || (t > 0. && length < radius - tolerance))
            return;
        V n{};
        if (length > 0.)
            n = diff / length;
        else if (area > 0.)
            n = glm::normalize(normal) * (glm::dot(relative, normal) > 0. ? -1. : 1.);
        if (glm::dot(relative, n) < 0.) {
            hit = {t, point, n, index, mix(delta)};
            if (endPose)
                hit.endPosition = mix(*endPose);
        }
    }

    void test(Contact& hit) const {
        consider(hit, 0.);
        if (hit.time == 0.)
            return;
        const double rr = radius * radius;
        const auto solve = [&](const ContactPolynomial& p, int degree, const auto& gap) {
            const auto contacts = p.roots(degree, gap);
            for (int i = 0; i < contacts.count; ++i)
                consider(hit, contacts.t[i]);
        };
        const auto cross = [](V e, V de, V f, V df) {
            return Triple{glm::cross(e, f), glm::cross(e, df) + glm::cross(de, f), glm::cross(de, df)};
        };
        for (int i = 0; i < 3; ++i) {
            const int j = (i + 1) % 3;
            const V x = start - a[i], dx = move - d[i], e = a[j] - a[i], de = d[j] - d[i];
            solve({{glm::dot(x, x) - rr, 2. * glm::dot(x, dx), glm::dot(dx, dx)}}, 2, [&](double t) {
                const V v = x + t * dx;
                return glm::dot(v, v) - rr;
            });
            // |x cross e|^2 - r^2 |e|^2
            const auto z = cross(x, dx, e, de);
            ContactPolynomial edge{
                {-rr * glm::dot(e, e), -2. * rr * glm::dot(e, de), -rr * glm::dot(de, de)}};
            for (int l = 0; l < 3; ++l)
                for (int k = 0; k < 3; ++k)
                    edge.c[l + k] += glm::dot(z[l], z[k]);
            solve(edge, 4, [&](double t) {
                const V direction = e + t * de;
                const V v = glm::cross(x + t * dx, direction);
                return glm::dot(v, v) - rr * glm::dot(direction, direction);
            });
        }
        // (x dot n)^2 - r^2 |n|^2
        const auto n = cross(a[1] - a[0], d[1] - d[0], a[2] - a[0], d[2] - d[0]);
        std::array<double, 4> h{};
        ContactPolynomial face;
        for (int i = 0; i < 3; ++i) {
            h[i] += glm::dot(start - a[0], n[i]);
            h[i + 1] += glm::dot(move - d[0], n[i]);
            for (int j = 0; j < 3; ++j)
                face.c[i + j] -= rr * glm::dot(n[i], n[j]);
        }
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                face.c[i + j] += h[i] * h[j];
        solve(face, 6, [&](double t) {
            const V area = glm::cross((a[1] - a[0]) + t * (d[1] - d[0]), (a[2] - a[0]) + t * (d[2] - d[0]));
            const double height = glm::dot((start - a[0]) + t * (move - d[0]), area);
            return height * height - rr * glm::dot(area, area);
        });
        consider(hit, 1.);
    }
};
} // namespace raysynapse::render::fx::detail
