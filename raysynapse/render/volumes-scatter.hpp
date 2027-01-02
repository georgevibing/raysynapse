#pragma once
#include "volumes.hpp"
#include <numbers>
#include <span>

// Offline discrete-ordinates source iteration for a bounded field.
// Store the first three angular bands of the repeatedly scattered source,
// per unit directional irradiance, on the same lattice as the density.
// The beam and primary scattering still use the full phase on the GPU.
namespace raysynapse::render::volumes {
struct Moments {
    std::array<glm::vec4, 9> coefficients{};
};
struct ScatterSettings {
    unsigned orders = 6;
    unsigned ordinates = 48;
    // Logical byte budget for reusable transport coefficients. Zero selects the streaming control.
    unsigned cacheBytes = 16u << 20;
};
namespace detail {
using glm::vec3;
using Basis = std::array<float, 9>;
inline Basis basis(vec3 d) {
    constexpr float a = 1.732050808f, b = 3.872983346f;
    return {1.f,
            a * d.x,
            a * d.y,
            a * d.z,
            b * d.x * d.y,
            b * d.x * d.z,
            b * d.y * d.z,
            .5f * b * (d.x * d.x - d.y * d.y),
            1.118033989f * (3.f * d.z * d.z - 1.f)};
}
inline vec3 evaluate(const Moments& moments, const Basis& terms) {
    vec3 out(0);
    for (unsigned i = 0; i < terms.size(); ++i)
        out += vec3(moments.coefficients[i]) * terms[i];
    return glm::max(vec3(0), out);
}
struct Stencil {
    glm::ivec3 offset;
    int start;
    std::array<float, 8> weights;
};
struct Lattice {
    glm::ivec3 cells, nodes;
    std::array<int, 8> stride{};
    float ds;
    const Grid& grid;
    struct Point {
        glm::ivec3 p;
        int index;
    };
    std::vector<Point> active;
    explicit Lattice(const Grid& g)
        : cells(g.cells), nodes(cells + 1), ds(.5f * std::min({g.spacing.x, g.spacing.y, g.spacing.z})),
          grid(g) {
        for (int i = 0; i < 8; ++i)
            stride[i] = index({i & 1, (i >> 1) & 1, i >> 2});
        for (int z = 0; z < nodes.z; ++z)
            for (int y = 0; y < nodes.y; ++y)
                for (int x = 0; x < nodes.x; ++x) {
                    glm::ivec3 p(x, y, z);
                    int k = index(p);
                    if (g.density[k] > 0)
                        active.push_back({p, k});
                }
    }
    int index(glm::ivec3 v) const { return v.x + nodes.x * (v.y + nodes.y * v.z); }
    // The local interpolation stencil depends on distance and direction
    // alone. Reuse it for every grid point instead of retracing geometry.
    std::vector<Stencil> ray(vec3 d) const {
        std::vector<Stencil> samples;
        const auto step = d * ds / grid.spacing;
        for (int i = 0;; ++i) {
            const auto v = (float(i) + .5f) * step;
            if (glm::any(glm::greaterThanEqual(glm::abs(v), vec3(cells))))
                return samples;
            auto delta = glm::ivec3(glm::floor(v));
            vec3 w = v - vec3(delta);
            Stencil s{delta, index(delta), {}};
            for (int j = 0; j < 8; ++j)
                s.weights[j] =
                    (j & 1 ? w.x : 1.f - w.x) * (j & 2 ? w.y : 1.f - w.y) * (j & 4 ? w.z : 1.f - w.z);
            samples.push_back(s);
        }
    }
    // A one-node empty boundary ensures support ends inside the field.
    template <class Emit>
    float integrate(Point a, std::span<const Stencil> path, float sigma, Emit emit) const {
        float trans = 1.f;
        for (const auto& s : path) {
            const auto base = a.p + s.offset;
            if (glm::any(glm::lessThan(base, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(base, cells)))
                break;
            float density = 0;
            std::array<float, 8> rho{};
            for (unsigned j = 0; j < 8; ++j) {
                int k = a.index + s.start + stride[j];
                rho[j] = s.weights[j] * grid.density[k];
                density += rho[j];
            }
            if (density <= 0)
                continue;
            const auto tau = density * sigma * ds;
            const auto segment = std::exp(-tau);
            const auto response =
                trans * (tau < .001f ? sigma * ds * (1.f - tau * .5f) : (1.f - segment) / density);
            for (unsigned j = 0; j < 8; ++j)
                if (rho[j] > 0)
                    emit(a.index + s.start + stride[j], response * rho[j]);
            trans *= segment;
        }
        return trans;
    }
};
} // namespace detail

inline std::vector<Moments> scatter(const Grid& field, const Medium& m, glm::vec3 toward,
                                    ScatterSettings settings = {}) {
    using namespace detail;
    validate(m);
    const auto& g = field;
    static_assert(sizeof(Moments) == 9 * 4 * sizeof(float));
    const auto count = g.density.size();
    constexpr size_t budget = 32u << 20;
    if (count == 0 || count > budget / sizeof(Moments) ||
        uint64_t(count) * (sizeof(float) + sizeof(Moments)) + uint64_t(g.majorant.size()) * sizeof(float) >
            budget ||
        glm::any(glm::lessThan(g.cells, glm::uvec3(1))) ||
        glm::any(glm::greaterThan(g.cells, glm::uvec3(4096))) ||
        count != uint64_t(g.cells.x + 1) * (g.cells.y + 1) * (g.cells.z + 1) ||
        g.majorant.size() != uint64_t(g.cells.x) * g.cells.y * g.cells.z ||
        !std::all_of(
            g.density.begin(), g.density.end(),
            [&](float v) { return v >= 0 && std::isfinite(v) && std::isfinite(v * m.extinction); }) ||
        !(std::abs(glm::length(toward) - 1.f) < .00001f) || settings.orders > 16 || settings.ordinates < 8 ||
        settings.ordinates > 512 || settings.cacheBytes > (16u << 20))
        throw std::invalid_argument("Invalid volume scattering settings or payload");
    Lattice lattice(g);
    if (!(lattice.ds > 0 && std::isfinite(glm::length(g.spacing)) &&
          glm::length(g.spacing * vec3(g.cells)) / lattice.ds <= 16384))
        throw std::invalid_argument("Density lattice is too elongated");
    if (std::any_of(lattice.active.begin(), lattice.active.end(), [&](const auto& a) {
            return glm::any(glm::equal(a.p, glm::ivec3(0))) || glm::any(glm::equal(a.p, lattice.cells));
        }))
        throw std::invalid_argument("Scattering requires a one-node empty boundary");
    std::vector<Moments> last(count), next(count);
    if (!settings.orders || m.extinction == 0 || lattice.active.empty())
        return last;
    const auto sunPath = lattice.ray(toward);
    std::vector<float> direct(count);
    std::vector<vec3> source(count);
    for (auto a : lattice.active)
        direct[a.index] = lattice.integrate(a, sunPath, m.extinction, [](int, float) {});
    // The operator mapping node source to directional radiance is linear.
    // Reuse it across orders until a bounded scratch budget is exhausted.
    struct Link {
        int index;
        float gain;
    };
    struct Sweep {
        std::vector<Link> links;
        std::vector<uint32_t> ends;
    };
    std::vector<Sweep> sweeps(settings.ordinates);
    std::vector<float> weight(count, 0);
    std::vector<int> touched;
    size_t scratch = settings.cacheBytes;
    const float h = m.asymmetry;
    for (unsigned order = 0; order < settings.orders; ++order) {
        for (auto a : lattice.active)
            next[a.index] = {};
        for (unsigned j = 0; j < settings.ordinates; ++j) {
            const float mu = 2.f * (float(j) + .5f) / float(settings.ordinates) - 1.f;
            const float r = std::sqrt(1.f - mu * mu), phi = 2.39996323f * float(j);
            const vec3 d(r * std::cos(phi), mu, r * std::sin(phi));
            auto& sweep = sweeps[j];
            std::vector<Stencil> path;
            if (sweep.ends.empty())
                path = lattice.ray(d);
            if (!order && settings.orders > 1 && scratch >= lattice.active.size() * sizeof(uint32_t)) {
                for (auto a : lattice.active) {
                    lattice.integrate(a, path, m.extinction, [&](int i, float gain) {
                        if (gain > 0 && !weight[i])
                            touched.push_back(i);
                        weight[i] += gain;
                    });
                    for (auto i : touched) {
                        sweep.links.push_back({i, weight[i]});
                        weight[i] = 0;
                    }
                    touched.clear();
                    sweep.ends.push_back(uint32_t(sweep.links.size()));
                    if (sweep.links.size() * sizeof(Link) + sweep.ends.size() * sizeof(uint32_t) > scratch) {
                        sweep = {};
                        scratch = 0;
                        break;
                    }
                }
                scratch -= sweep.links.size() * sizeof(Link) + sweep.ends.size() * sizeof(uint32_t);
            }
            auto terms = basis(d);
            const auto k = std::max(1.e-10f, 1.f + h * h - 2.f * h * glm::dot(toward, d));
            const auto phase = (1.f - h * h) / (4.f * std::numbers::pi_v<float> * k * std::sqrt(k));
            for (auto a : lattice.active) {
                const auto i = a.index;
                source[i] = m.albedo * (phase * direct[i]) + evaluate(last[i], terms);
            }
            // The phase eigenvalue of band l is g^l. Normalization of the
            // basis makes the angular integral an equal-weight average.
            for (unsigned i = 0; i < 9; ++i)
                terms[i] *= (i == 0 ? 1.f : i < 4 ? h : h * h) / float(settings.ordinates);
            size_t row = 0, offset = 0;
            for (auto a : lattice.active) {
                vec3 incoming(0);
                if (!sweep.ends.empty()) {
                    auto stop = sweep.ends[row++];
                    while (offset < stop) {
                        const auto& link = sweep.links[offset++];
                        incoming += source[link.index] * link.gain;
                    }
                } else {
                    lattice.integrate(a, path, m.extinction,
                                      [&](int i, float gain) { incoming += source[i] * gain; });
                }
                incoming *= m.albedo;
                for (unsigned i = 0; i < 9; ++i)
                    next[a.index].coefficients[i] += glm::vec4(incoming * terms[i], 0);
            }
        }
        last.swap(next);
    }
    for (auto a : lattice.active)
        for (auto& coefficient : last[a.index].coefficients) {
            coefficient *= g.density[a.index];
            if (!glm::all(
                    glm::lessThanEqual(glm::abs(coefficient), glm::vec4(std::numeric_limits<float>::max()))))
                throw std::invalid_argument("Non-finite volume moments");
        }
    return last;
}
} // namespace raysynapse::render::volumes
