#pragma once

#include "clip-player.hpp"
#include <raysynapse/animation/motion-bounds.hpp>

namespace model_viewer {
[[nodiscard]] inline ModelBounds motionBounds(const ClipPlayer& player,
                                              const raysynapse::render::Scene& scene) {
    const auto* actor = player.actor();
    if (!actor || !player.active() || actor->node >= scene.nodes.size())
        throw std::invalid_argument("Expected an attached actor");
    auto result = player.restBounds();
    if (!player.clipCount()) return result;
    const auto local = raysynapse::animation::clipBounds(actor->rig);
    if (!local) throw std::invalid_argument("Invalid animation bounds");
    const auto& world = scene.nodes[actor->node].world;
    for (int c = 0; c < 8; ++c) {
        const glm::vec3 p{(c & 1) ? local->maximum.x : local->minimum.x,
                          (c & 2) ? local->maximum.y : local->minimum.y,
                          (c & 4) ? local->maximum.z : local->minimum.z};
        const float lift = player.stampLift();
        const glm::vec3 margin{(c & 1) ? lift : -lift, (c & 2) ? lift : -lift, (c & 4) ? lift : -lift};
        const glm::vec3 q(world * glm::vec4(p + margin, 1));
        if (!isFiniteVec3(q)) throw std::invalid_argument("Nonfinite actor bounds");
        result.minimum = glm::min(result.minimum, q);
        result.maximum = glm::max(result.maximum, q);
    }
    result.center = .5f * (result.minimum + result.maximum);
    result.radius = std::max(kMinRadius, glm::length(result.maximum - result.center));
    if (!isFiniteVec3(result.center) || !std::isfinite(result.radius))
        throw std::invalid_argument("Invalid motion bounds");
    return result;
}
} // namespace model_viewer
