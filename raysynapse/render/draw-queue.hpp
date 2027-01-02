#pragma once

#include "camera.hpp"
#include "scene.hpp"
#include "visibility.hpp"

#include <algorithm>
#include <span>
#include <stdexcept>
#include <vector>

namespace raysynapse::render {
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
    std::span<Bounds> retained, kept;
    std::vector<unsigned>* candidates = nullptr;
    bool authoredOrder = false;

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

    // A second camera can reuse the first camera's work, including padded boxes
    // outside its frustum. The caller reserves one entry per draw in both arrays.
    void retain(std::span<Bounds> bounds, std::vector<unsigned>& draws, bool ordered) {
        if (bounds.size() < depths.size())
            throw std::invalid_argument("Provide one secondary bound per draw");
        retained = bounds;
        candidates = &draws;
        candidates->clear();
        authoredOrder = ordered;
    }

    // Leave the padded box of every opaque draw in view here. One entry per draw.
    void keep(std::span<Bounds> bounds) {
        if (bounds.size() < depths.size())
            throw std::invalid_argument("Provide one bound per draw");
        kept = bounds;
    }

    void submit(unsigned id, const Draw& draw, const glm::mat4& world, DrawMode mode,
                bool castsShadow = false, float padding = 0) {
        // The indirect pass handles its own main-view culling. Shadows and
        // secondary views can still need the same world bounds.
        if (mode == DrawMode::indirect) {
            hasIndirect = true;
            opaque.push_back(id);
            if (!candidates && (!anyShadows || !castsShadow))
                return;
        }
        auto bounds = worldBounds(draw.minimum, draw.maximum, world);
        if (padding != 0)
            bounds.half += padding;
        if (castsShadow)
            for (const auto& target : shadows)
                if (target.active && target.volume.intersects(bounds))
                    target.casters.push_back(id);
        const bool listed = mode == DrawMode::indirect || view.intersects(bounds);
        if (candidates) {
            retained[id] = bounds;
            if (authoredOrder || !listed)
                candidates->push_back(id);
        }
        if (mode == DrawMode::indirect || !listed)
            return;
        if (!kept.empty() && mode != DrawMode::transparent)
            kept[id] = bounds;
        depths[id] = glm::dot(bounds.center - eye, forward);
        (mode == DrawMode::transparent ? transparent : opaque).push_back(id);
    }

    void finish(bool sortOpaque = true) {
        if (sortOpaque && !hasIndirect)
            std::ranges::sort(opaque, [&](unsigned a, unsigned b) { return depths[a] < depths[b]; });
        std::ranges::stable_sort(transparent, [&](unsigned a, unsigned b) { return depths[a] > depths[b]; });
        if (candidates && !authoredOrder) {
            // Reuse both sorted runs and append offscreen candidates. Keep the
            // extra IDs in the same reserved vector throughout.
            const auto extra = candidates->size();
            candidates->insert(candidates->end(), opaque.begin(), opaque.end());
            candidates->insert(candidates->end(), transparent.begin(), transparent.end());
            std::rotate(candidates->begin(), candidates->begin() + extra, candidates->end());
        }
    }
};
} // namespace raysynapse::render
