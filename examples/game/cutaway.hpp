// SPDX-License-Identifier: MIT
// The Night Line pack batches its columns with other fixtures. Separate
// just the four freestanding columns so the split can see past them.
#pragma once

#include <raysynapse/render/gameplay.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace shift {
namespace layout {
struct Circle {
    glm::vec2 centre;
    float radius;
};
inline constexpr std::array columns{Circle{{-3.7f, 4.47f}, .33f}, Circle{{3.7f, 4.47f}, .33f},
                                    Circle{{-5.96f, 4.47f}, .33f}, Circle{{5.96f, 4.47f}, .33f}};
} // namespace layout

struct Cutaway {
    static constexpr glm::vec3 sideOffset{2, 2.85f, 3.15f};
    std::vector<std::uint8_t> columns; // One bit per column. Zero for all other draws.

    // Call once after appendStatic has checked the draws and composed the
    // node transforms. Each split stays in its original index range. Keep
    // all existing draw IDs, append new ones before any deformation data.
    void prepare(raysynapse::render::Scene& scene, std::size_t hallDrawCount) {
        columns.assign(scene.draws.size(), 0);
        const auto count = std::min(hallDrawCount, scene.draws.size());
        for (std::size_t id = 0; id < count; ++id) {
            const auto source = scene.draws[id];
            const auto& name = scene.materials[source.material].name;
            if (name != "Blued steel" && name != "Bronze fillet" && name != "Brushed brass" &&
                name != "Gunmetal")
                continue;
            // Shared meshes must keep their original index order in every placement.
            const auto end = source.firstIndex + source.indexCount;
            if (std::ranges::any_of(scene.draws, [&](const auto& d) {
                    return &d != &scene.draws[id] && d.firstIndex < end &&
                           source.firstIndex < d.firstIndex + d.indexCount;
                }))
                continue;

            const auto& world = scene.nodes[source.node].world;
            const auto part = [&](std::uint32_t index) -> std::size_t {
                const auto p = world * glm::vec4(scene.vertices[index].position, 1);
                // station.py fluted() ends with a 0.73 m square capital.
                // The inner pair actually sit at +/-3.7026 m.
                if (p.y >= -.001f && p.y <= 4.961f)
                    for (std::size_t i = 0; i < layout::columns.size(); ++i) {
                        const auto d = glm::abs(glm::vec2(p.x, p.z) - layout::columns[i].centre);
                        if (d.x <= .37f && d.y <= .37f)
                            return i + 1;
                    }
                return 0;
            };
            std::array<std::vector<std::uint32_t>, 1 + layout::columns.size()> groups;
            for (auto k = source.firstIndex; k < end; k += 3) {
                const auto* triangle = scene.indices.data() + k;
                auto group = part(triangle[0]);
                if (group && (part(triangle[1]) != group || part(triangle[2]) != group))
                    group = 0;
                groups[group].insert(groups[group].end(), triangle, triangle + 3);
            }
            if (groups[0].size() == source.indexCount)
                continue;

            auto first = source.firstIndex;
            for (std::size_t i = 0; i < groups.size(); ++i) {
                const auto& indices = groups[i];
                if (indices.empty())
                    continue;
                auto draw = source;
                draw.firstIndex = first;
                draw.indexCount = static_cast<std::uint32_t>(indices.size());
                draw.minimum = draw.maximum = scene.vertices[indices.front()].position;
                for (auto index : indices) {
                    const auto p = scene.vertices[index].position;
                    draw.minimum = glm::min(draw.minimum, p);
                    draw.maximum = glm::max(draw.maximum, p);
                }
                const auto mask = static_cast<std::uint8_t>(i ? 1u << (i - 1) : 0u);
                if (first == source.firstIndex) {
                    scene.draws[id] = draw;
                    columns[id] = mask;
                } else {
                    scene.draws.push_back(draw);
                    columns.push_back(mask);
                }
                std::copy(indices.begin(), indices.end(), scene.indices.begin() + first);
                first += draw.indexCount;
            }
        }
    }

    struct Policy : raysynapse::render::game::Policy {
        std::span<const std::uint8_t> columns;
        unsigned hidden;
        void configure(unsigned id, const raysynapse::render::Material& material,
                       raysynapse::render::DrawStyle& style) const {
            raysynapse::render::game::Policy::configure(id, material, style);
            if (id < columns.size() && (columns[id] & hidden))
                style.visible = false;
        }
    };

    [[nodiscard]] Policy policy(raysynapse::render::game::Policy base, glm::vec3 anchor,
                                bool split = true) const {
        unsigned hidden = 0;
        if (split) {
            // Head and feet cast parallel sight lines in the orthographic
            // split. Use the longer one down to the boots, widened by the
            // clerk's shoulder radius. The camera looks along -sideOffset.
            const auto back = glm::normalize(glm::vec2(sideOffset.x, sideOffset.z));
            for (std::size_t i = 0; i < layout::columns.size(); ++i) {
                const auto& c = layout::columns[i];
                const auto delta = c.centre - glm::vec2(anchor.x, anchor.z);
                const float along = glm::dot(delta, back);
                if (along > 0 && glm::length(delta - std::min(along, 3.1f) * back) < c.radius + .25f)
                    hidden |= 1u << i;
            }
        }
        return {base, columns, hidden};
    }
};
} // namespace shift
