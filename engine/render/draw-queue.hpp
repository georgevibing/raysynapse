#pragma once

#include "camera.hpp"
#include "scene.hpp"
#include "visibility.hpp"

#include <algorithm>
#include <span>
#include <vector>

namespace engine::render {
enum class DrawMode { opaque, transparent, indirect };
struct ShadowTarget {
    Frustum volume;
    std::vector<unsigned>& casters;
    bool active = true;
};

// One frame. The host owns the output vectors, shadow targets and one depth
// per draw ID. Construction clears the lists in place, retaining capacity.
class DrawQueue {
    Frustum view;
    glm::vec3 eye, forward;
    std::span<float> depths;
    std::vector<unsigned>& opaque;
    std::vector<unsigned>& transparent;
    std::span<const ShadowTarget> shadows;
    bool anyShadows = false, hasIndirect = false;

  public:
    DrawQueue(const Perspective& camera, const Frustum& frustum, std::span<float> depthBuffer,
              std::vector<unsigned>& solids, std::vector<unsigned>& blended,
              std::span<const ShadowTarget> targets = {})
        : view(frustum), eye(camera.eye), forward(camera.forward), depths(depthBuffer), opaque(solids),
          transparent(blended), shadows(targets) {
        opaque.clear();
        transparent.clear();
        for (const auto& target : shadows) {
            target.casters.clear();
            anyShadows = anyShadows || target.active;
        }
    }

    void submit(unsigned id, const Draw& draw, const glm::mat4& world, DrawMode mode,
                bool castsShadow = false, float padding = 0) {
        // The indirect pass handles its own view culling. Only compute CPU
        // bounds if a shadow target can still need this draw.
        if (mode == DrawMode::indirect) {
            hasIndirect = true;
            opaque.push_back(id);
            if (!anyShadows || !castsShadow)
                return;
        }
        auto bounds = worldBounds(draw.minimum, draw.maximum, world);
        if (padding != 0)
            bounds.half += padding;
        if (castsShadow)
            for (const auto& target : shadows)
                if (target.active && target.volume.intersects(bounds))
                    target.casters.push_back(id);
        if (mode == DrawMode::indirect || !view.intersects(bounds))
            return;
        depths[id] = glm::dot(bounds.center - eye, forward);
        (mode == DrawMode::transparent ? transparent : opaque).push_back(id);
    }

    void finish(bool sortOpaque = true) {
        if (sortOpaque && !hasIndirect)
            std::ranges::sort(opaque, [&](unsigned a, unsigned b) { return depths[a] < depths[b]; });
        std::ranges::stable_sort(transparent, [&](unsigned a, unsigned b) { return depths[a] > depths[b]; });
    }
};
} // namespace engine::render
