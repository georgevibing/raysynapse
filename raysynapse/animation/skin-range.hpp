#pragma once

#include "import.hpp"
#include <cstdint>
#include <utility>

namespace raysynapse::animation {
// Publish one actor's pose and record only its vertex range for incremental device
// uploads. A failed skin does not publish a revision or a range. A late error can
// leave partial vertex writes. Restore a valid pose before drawing or uploading.
// Hosts that write vertices directly should increment
// scene.deform.revision once and call scene.deform.record(first, count) per range;
// an unrecorded increment remains valid and uploads the whole deformation tail.
template <std::derived_from<Rig> Skeleton>
[[nodiscard]] bool skinRange(render::Scene& scene, const SkinnedMesh<Skeleton>& actor, Player& player,
                             bool motion = false) {
    const auto before = scene.deform.revision;
    if (!actor.skin(scene, player, motion))
        return false;
    // actor.skin validated the range. A count overflow or a foreign increment leaves
    // this revision unrecorded, so devices upload the whole tail and the next
    // record() clears the ring.
    const auto count = actor.rig.vertices.size();
    if (scene.deform.revision == before + 1 && std::in_range<std::uint32_t>(count))
        (void)scene.deform.record(actor.firstVertex, static_cast<std::uint32_t>(count));
    return true;
}
} // namespace raysynapse::animation
