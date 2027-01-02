#pragma once

#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace raysynapse::render::volumes {
// Homogeneous scalar extinction in inverse metres, RGB single-scattering
// albedo, Henyey-Greenstein asymmetry. The source function is unexposed.
struct Medium {
    float extinction{};
    glm::vec3 albedo{1};
    float asymmetry{};
};
inline void validate(const Medium& m) {
    if (!(m.extinction >= 0 && std::isfinite(m.extinction) &&
          glm::all(glm::greaterThanEqual(m.albedo, glm::vec3(0))) &&
          glm::all(glm::lessThanEqual(m.albedo, glm::vec3(1))) && std::abs(m.asymmetry) < 1.f))
        throw std::invalid_argument("Invalid medium");
}

struct Transfer {
    glm::vec3 radiance{};
    float transmission = 1;
    glm::vec3 over(glm::vec3 behind) const { return radiance + transmission * behind; }
};
inline Transfer homogeneous(float extinction, float metres, glm::vec3 source) {
    if (!(extinction >= 0 && metres >= 0 && std::isfinite(extinction + metres) &&
          glm::all(glm::greaterThanEqual(source, glm::vec3(0))) &&
          glm::all(glm::lessThanEqual(source, glm::vec3(std::numeric_limits<float>::max())))))
        throw std::invalid_argument("Invalid path");
    const auto tau = extinction * metres;
    return {-std::expm1(-tau) * source, std::exp(-tau)};
}
inline Transfer compose(Transfer front, Transfer back) {
    return {front.over(back.radiance), front.transmission * back.transmission};
}

// A source seen through a convex aperture defines a lit region. Each
// inward half-space is dot(n, position) + d >= 0. The near plane excludes
// the volume between the aperture and the light. Use disjoint regions to
// accumulate visibility of a single source without counting energy twice.
using Region = std::array<glm::vec4, 5>;
inline Region aperture(glm::vec3 light, glm::vec3 centre, glm::vec3 u, glm::vec3 v) {
    const auto forward = centre - light;
    auto plane = [](glm::vec3 p, glm::vec3 a, glm::vec3 b, glm::vec3 inside) {
        auto n = glm::normalize(glm::cross(a, b));
        if (glm::dot(n, inside) < 0)
            n = -n;
        const auto d = -glm::dot(n, p);
        if (!(glm::dot(n, inside) > 0 && std::isfinite(d)))
            throw std::invalid_argument("Degenerate aperture or light on plane");
        return glm::vec4(n, d);
    };
    return {plane(centre, u, v, forward), plane(light, forward - u, v, forward),
            plane(light, forward + u, v, forward), plane(light, forward - v, u, forward),
            plane(light, forward + v, u, forward)};
}

// Node samples of a trilinearly reconstructed scalar field. A cell can
// only be skipped when all eight nodes are zero. The same field and
// lattice remain in use when running the unaccelerated control.
struct Grid {
    glm::uvec3 cells{};
    glm::vec3 origin{}, spacing{};
    std::vector<float> density;
    std::vector<float> majorant;
};
inline Grid build(glm::uvec3 cells, glm::vec3 origin, glm::vec3 spacing, std::vector<float> density) {
    constexpr uint64_t maxWords = (32ull << 20) / sizeof(float);
    if (!glm::all(glm::greaterThan(cells, glm::uvec3(0))) ||
        !glm::all(glm::lessThanEqual(cells, glm::uvec3(4096))) ||
        !glm::all(glm::greaterThan(spacing, glm::vec3(0))) ||
        !glm::all(glm::greaterThanEqual(origin, glm::vec3(-std::numeric_limits<float>::max()))) ||
        !glm::all(glm::lessThanEqual(origin + spacing * glm::vec3(cells),
                                     glm::vec3(std::numeric_limits<float>::max()))))
        throw std::invalid_argument("Invalid density grid bounds");
    const auto nodes = cells + 1u;
    const auto size = [](glm::uvec3 n) { return uint64_t(n.x) * n.y * n.z; };
    if (size(nodes) != density.size() || size(nodes) + size(cells) > maxWords ||
        !std::all_of(density.begin(), density.end(), [](float v) { return v >= 0 && std::isfinite(v); }))
        throw std::invalid_argument("Invalid density grid data");
    Grid out{cells, origin, spacing, std::move(density), {}};
    out.majorant.reserve(size_t(size(cells)));
    for (unsigned z = 0; z < cells.z; ++z)
        for (unsigned y = 0; y < cells.y; ++y)
            for (unsigned x = 0; x < cells.x; ++x) {
                float m = 0;
                for (unsigned j = 0; j < 8; ++j) {
                    const auto k = x + (j & 1u) + nodes.x * (y + ((j >> 1) & 1u) + nodes.y * (z + (j >> 2)));
                    m = std::max(m, out.density[k]);
                }
                out.majorant.push_back(m);
            }
    return out;
}
} // namespace raysynapse::render::volumes
