// SPDX-License-Identifier: MIT
#pragma once
#include "diffuse-mesh.hpp"
#include <bit>
#include <cmath>

namespace raysynapse::gpu::detail {
// Match the rectangle that emitterPoint integrates. A pair of triangles must
// cover both halves of the same diagonal, in the same winding. Test the actual
// selected mesh. A bounding box or a matching total area alone is insufficient.
inline bool rectangularPanel(const render::Scene& scene, const DiffuseSource& mesh, const render::Draw& draw,
                             glm::mat3 world, unsigned k) {
    if (!mesh.valid || mesh.clusters || mesh.indices.size() != 6 || k >= 3 || draw.minimum[k] != draw.maximum[k])
        return false;
    const unsigned u = (k + 1) % 3, v = (k + 2) % 3;
    if (!(draw.maximum[u] > draw.minimum[u] && draw.maximum[v] > draw.minimum[v]))
        return false;
    for (unsigned j = 0; j < 3; ++j) {
        const float scale = glm::length(world[j]);
        if (!(scale > 0) || !std::isfinite(scale))
            return false;
        world[j] /= scale;
        for (unsigned i = 0; i < j; ++i)
            if (std::abs(glm::dot(world[i], world[j])) > .00001f)
                return false;
    }
    unsigned halves[2]{};
    bool reversed[2]{};
    for (unsigned t = 0; t < 2; ++t) {
        unsigned corner[3]{};
        for (unsigned j = 0; j < 3; ++j) {
            const auto index = mesh.indices[t * 3 + j];
            if (index >= scene.vertices.size())
                return false;
            const auto& p = scene.vertices[index].position;
            if (p[k] != draw.minimum[k] || (p[u] != draw.minimum[u] && p[u] != draw.maximum[u]) ||
                (p[v] != draw.minimum[v] && p[v] != draw.maximum[v]))
                return false;
            corner[j] = unsigned(p[u] == draw.maximum[u]) | (unsigned(p[v] == draw.maximum[v]) << 1);
            halves[t] |= 1u << corner[j];
        }
        if (std::popcount(halves[t]) != 3)
            return false;
        const auto x = [&](unsigned j) { return int(corner[j] & 1); };
        const auto y = [&](unsigned j) { return int(corner[j] >> 1); };
        reversed[t] = (x(1) - x(0)) * (y(2) - y(0)) < (x(2) - x(0)) * (y(1) - y(0));
    }
    const auto diagonal = halves[0] & halves[1];
    return (diagonal == 9 || diagonal == 6) && reversed[0] == reversed[1];
}

// An old box can share the current inverse basis only for a pure translation.
// Match the previous field's entire resident set before using any old centres.
class PanelTranslation {
    unsigned candidate = 0;
    glm::vec3 displacement{}, lo{}, hi{};

  public:
    bool eligible;

    PanelTranslation(const render::FrameView& view, bool uninterrupted)
        : eligible(uninterrupted && !view.reset && view.previousVP == view.viewProjection) {}

    void observe(unsigned slot, const render::Instance& instance, bool solid, bool fixedMesh,
                 std::uint8_t mask, std::uint8_t previousMask,
                 const std::array<glm::vec3, 2>& before, const std::array<glm::vec3, 2>& now) {
        if (!eligible)
            return;
        const auto& a = instance.previous;
        const auto& b = instance.world;
        if (mask != previousMask || !fixedMesh || a[0] != b[0] || a[1] != b[1] || a[2] != b[2] || a[3].w != b[3].w) {
            eligible = false;
            return;
        }
        const glm::vec3 offset = glm::vec3(a[3] - b[3]);
        for (unsigned i = 0; i < 2; ++i) {
            const auto tolerance = .00001f + .000001f * glm::abs(before[i]);
            if (!glm::all(glm::lessThanEqual(glm::abs((now[i] + offset) - before[i]), tolerance))) {
                eligible = false;
                return;
            }
        }
        if (offset == glm::vec3(0))
            return;
        if (candidate || !solid || (mask & 3) != 3) {
            eligible = false;
            return;
        }
        candidate = slot + 1;
        displacement = offset;
        const auto scale = glm::max(glm::abs(before[0]), glm::abs(before[1]));
        const auto margin = glm::abs(offset) + .0001f + .000002f * scale;
        lo = glm::min(before[0], now[0]) - margin;
        hi = glm::max(before[1], now[1]) + margin;
    }

    // Only the probe path uses these words. Surface capture owns word 11 in
    // the other layout. Never overwrite the first word of the following shape.
    void write(std::span<std::uint32_t> grid) const {
        if (!eligible || !candidate || grid[3] != 1 || grid[7] != 0)
            return;
        const unsigned at = 36 + 48 * (candidate - 1);
        for (unsigned axis = 0; axis < 3; ++axis)
            grid[at + 45 + axis] = std::bit_cast<std::uint32_t>(std::bit_cast<float>(grid[at + axis]) + displacement[axis]);
        // Probe mode with one emitter and no local lights leaves these list lanes vacant.
        for (unsigned axis = 0; axis < 3; ++axis) {
            grid[13 + axis] = std::bit_cast<std::uint32_t>(lo[axis]);
            grid[32 + axis] = std::bit_cast<std::uint32_t>(hi[axis]);
        }
        grid[11] = candidate;
    }
};

} // namespace raysynapse::gpu::detail
