// SPDX-License-Identifier: MIT
#pragma once
#include "../materials/environment.hpp"
#include <glm/gtc/packing.hpp>
#include <array>
#include <cmath>
#include <stdexcept>

namespace raysynapse::gpu::detail {
// Low-order radiance of an environment map, read by air, particles and probes. Black without an
// environment.
struct DistantLight {
    glm::vec3 mean{0};                // Mean radiance, scattered by fog, smoke and mist.
    std::array<glm::vec3, 4> lobes{}; // Irradiance / pi as a mean and one linear coefficient per axis.
};
// The mean radiance of an environment over the whole sphere, from its irradiance tile. The mean
// of irradiance / pi over all normals equals the mean radiance, so the fog scatters the sky as
// a uniform ambient. Weighted by each octahedral texel's solid angle. Computed once at setup.
inline glm::vec3 environmentMean(const materials::Environment& e) {
    const auto s = materials::ibl::tileSize(e.width, e.height);
    if (e.rgba16f.size() < std::size_t(e.width) * e.height * 4)
        throw std::invalid_argument("Quality::environment has fewer texels than its size");
    const auto direction = [](glm::vec2 uv) {
        const glm::vec2 p = uv * 2.f - 1.f;
        glm::vec3 n(p, 1 - std::abs(p.x) - std::abs(p.y));
        if (n.z < 0)
            n = glm::vec3((1.f - glm::abs(glm::vec2(n.y, n.x))) * glm::vec2(n.x >= 0 ? 1.f : -1.f, n.y >= 0 ? 1.f : -1.f), n.z);
        return glm::normalize(n);
    };
    const unsigned inner = s - 2; // One texel of margin on each side.
    const float step = 1.f / float(inner);
    glm::dvec3 sum(0);
    double weights = 0;
    for (unsigned y = 0; y < inner; ++y)
        for (unsigned x = 0; x < inner; ++x) {
            const glm::vec2 uv((float(x) + .5f) * step, (float(y) + .5f) * step);
            const glm::vec3 du = direction(uv + glm::vec2(step * .5f, 0)) - direction(uv - glm::vec2(step * .5f, 0));
            const glm::vec3 dv = direction(uv + glm::vec2(0, step * .5f)) - direction(uv - glm::vec2(0, step * .5f));
            const double w = glm::length(glm::cross(du, dv));
            const auto at = materials::ibl::channel(s, 10, x + 1, y + 1);
            sum += w * glm::dvec3(glm::unpackHalf1x16(e.rgba16f[at]), glm::unpackHalf1x16(e.rgba16f[at + 1]),
                                  glm::unpackHalf1x16(e.rgba16f[at + 2]));
            weights += w;
        }
    return weights > 0 ? glm::vec3(sum / weights) : glm::vec3(0);
}
// Irradiance / pi of the environment as a mean and one linear coefficient per axis.
inline std::array<glm::vec3, 4> environmentLobes(const materials::Environment& e) {
    const auto s = materials::ibl::tileSize(e.width, e.height);
    if (e.rgba16f.size() < std::size_t(e.width) * e.height * 4)
        throw std::invalid_argument("Quality::environment has fewer texels than its size");
    std::array<glm::vec3, 4> sum{};
    float weights = 0;
    for (unsigned y = 1; y + 1 < s; ++y)
        for (unsigned x = 1; x + 1 < s; ++x) {
            const glm::vec2 p = (glm::vec2(x, y) - .5f) * 2.f / float(s - 2) - 1.f;
            glm::vec3 d(p.x, 1 - std::abs(p.x) - std::abs(p.y), p.y);
            if (d.y < 0)
                d = {(1 - std::abs(p.y)) * (p.x < 0 ? -1.f : 1.f), d.y, (1 - std::abs(p.x)) * (p.y < 0 ? -1.f : 1.f)};
            const float w = 1 / std::pow(glm::dot(d, d), 1.5f); // Proportional to the octahedral texel's solid angle.
            d = glm::normalize(d);
            const auto at = materials::ibl::channel(s, 10, x, y);
            const auto light = w * glm::vec3(glm::unpackHalf1x16(e.rgba16f[at]), glm::unpackHalf1x16(e.rgba16f[at + 1]),
                                             glm::unpackHalf1x16(e.rgba16f[at + 2]));
            sum[0] += light;
            for (int k = 0; k < 3; ++k)
                sum[k + 1] += 3 * d[k] * light;
            weights += w;
        }
    for (auto& v : sum)
        v /= weights;
    return sum;
}
} // namespace raysynapse::gpu::detail
