// SPDX-License-Identifier: MIT
#pragma once

#include <raysynapse/render/decal-binding.hpp>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace model_viewer {

// Project one solid ink swatch onto a selected surface in the rig's local rest pose.
struct RigStamp {
    raysynapse::render::fx::DecalBox box;
    float lift{};
    glm::vec3 color{};
    float roughness{};
};

class BoundStamp {
    using Scene = raysynapse::render::Scene;
    using Vertex = raysynapse::render::Vertex;
    raysynapse::render::fx::DecalBinding binding;
    std::size_t first{};

  public:
    BoundStamp(Scene& scene, const RigStamp& stamp, std::uint32_t node, std::span<const Vertex> rest,
               std::span<const std::uint32_t> indices, std::uint32_t base) {
        namespace fx = raysynapse::render::fx;
        if (indices.size() / 3 > fx::DecalBudget{}.maxInputTriangles)
            throw std::invalid_argument("rig-stamp exceeds the projection triangle budget");
        std::vector<std::uint32_t> local;
        local.reserve(indices.size());
        for (auto index : indices)
            local.push_back(index - base); // Validated by ClipPlayer for this surface only.
        fx::DecalSpec spec;
        spec.box = stamp.box;
        spec.surfaceOffset = stamp.lift;
        spec.node = node;
        spec.material = static_cast<std::uint32_t>(scene.materials.size());
        binding.bind(rest, local, spec);
        const auto& g = binding.geometry();
        if (g.empty())
            throw std::invalid_argument("rig-stamp missed the front of rig-surface. Check its local box");

        // The actor and its mark are one contiguous upload. Reserve the suffix
        // once before device creation. Neither topology nor UVs change in play.
        first = scene.vertices.size();
        if (first > INT32_MAX - g.vertices.size() || scene.indices.size() > INT32_MAX - g.indices.size() ||
            scene.draws.size() >= INT32_MAX || scene.materials.size() >= INT32_MAX)
            throw std::length_error("rig-stamp exceeds scene limits");
        scene.materials.push_back({.name = "Projected ink", .base = glm::vec4(stamp.color, 1),
                                   .roughness = stamp.roughness});
        scene.draws.push_back(g.draw(static_cast<std::uint32_t>(scene.indices.size())));
        scene.vertices.insert(scene.vertices.end(), g.vertices.begin(), g.vertices.end());
        scene.indices.reserve(scene.indices.size() + g.indices.size());
        for (auto index : g.indices)
            scene.indices.push_back(static_cast<std::uint32_t>(first) + index);
    }

    [[nodiscard]] glm::vec3 minimum() const { return binding.geometry().minimum; }
    [[nodiscard]] glm::vec3 maximum() const { return binding.geometry().maximum; }

    void update(Scene& scene, std::span<const Vertex> surface, bool packed, bool reset) {
        binding.update(surface);
        const auto& g = binding.geometry();
        for (std::size_t i = 0; i < g.vertices.size(); ++i) {
            auto& dst = scene.vertices[first + i];
            const auto previous = dst.position;
            dst = g.vertices[i];
            // Tint lives in the material. Pack white RGB alongside the prior
            // position, including the old normal offset, just like actor skin.
            if (packed)
                dst.color = glm::vec4(reset ? dst.position : previous, float(0xffffffu));
        }
        scene.draws.back().minimum = g.minimum;
        scene.draws.back().maximum = g.maximum;
    }
};

} // namespace model_viewer
