// SPDX-License-Identifier: MIT
#pragma once
#include "skin-range.hpp"
#include <algorithm>

namespace raysynapse::animation {

// Opt-in for ordinary, current-pose skinning. The scene, fixed actor and bound
// player must outlive the cache and stay at stable addresses. One writer owns
// this output. Recreate on replacement. Never use to skip a previous-position
// (motion) update.
template <class Skeleton> class SkinCache {
  public:
    SkinCache(render::Scene& scene, SkinnedMesh<Skeleton>& actor, Player& player)
        : scene_(scene), actor_(actor), player_(player), joints_(actor.rig.bones.size()),
          weights_(actor.rig.morphs.size()) {}
    SkinCache(const SkinCache&) = delete;
    SkinCache& operator=(const SkinCache&) = delete;

    void reset() noexcept { valid_ = false; }

    // Sample animation and apply layers, IK and morph edits before calling.
    // Success includes an exact repeat. Only a fresh skin advances
    // scene.deform.revision and records this actor's vertex range.
    [[nodiscard]] bool publish() {
        const auto joints = player_.joints();
        const auto weights = player_.weights();
        if (!actor_.matches(scene_, actor_.rig, player_) || joints.size() != joints_.size() ||
            weights.size() != weights_.size()) {
            reset();
            return false;
        }
        if (valid_ && revision_ == scene_.deform.revision && player_.minimum() == lower_ &&
            player_.maximum() == upper_ && equal(joints, joints_) && equal(weights, weights_))
            return true;
        reset();
        if (!skinRange(scene_, actor_, player_))
            return false;
        std::ranges::copy(joints, joints_.begin());
        std::ranges::copy(weights, weights_.begin());
        revision_ = scene_.deform.revision;
        lower_ = player_.minimum();
        upper_ = player_.maximum();
        valid_ = true;
        return true;
    }

  private:
    // Compare the evaluated inputs, including signed zeros. No quantization or
    // hashes.
    template <class T> static bool equal(std::span<const T> current, const std::vector<T>& saved) {
        return std::ranges::equal(std::as_bytes(current), std::as_bytes(std::span(saved)));
    }

    render::Scene& scene_;
    const SkinnedMesh<Skeleton>& actor_;
    Player& player_;
    std::vector<glm::mat4> joints_;
    std::vector<float> weights_;
    glm::vec3 lower_{}, upper_{};
    uint64_t revision_{};
    bool valid_{};
};

} // namespace raysynapse::animation
