#pragma once

#include "animation.hpp"
#include "../render/skinning.hpp"
#include <cmath>
#include <vector>

// Adapters between a Player and the renderer's GPU skinning setup. The render
// core stays independent of animation; this header only converts data.
namespace raysynapse::animation {
// Same binding indices and weights, one entry per rig vertex.
[[nodiscard]] inline std::vector<render::SkinWeights> skinWeights(const Rig& rig) {
    std::vector<render::SkinWeights> out(rig.influences.size());
    for (size_t i = 0; i < out.size(); ++i) {
        out[i].joints = rig.influences[i].bindings;
        out[i].weights = rig.influences[i].weights;
    }
    return out;
}

// Borrowed description of one rig placed at `firstVertex` of the scene tail.
// Keep `weights` alive until the render::Skinning constructor returns. The
// actor is tagged with the rig's address, so keep the Rig in place while
// writePose() feeds it.
[[nodiscard]] inline render::SkinActor skinActor(const Rig& rig, std::span<const render::SkinWeights> weights,
                                                 uint32_t firstVertex) {
    return {rig.vertices, weights, static_cast<uint32_t>(rig.bindings.size()), firstVertex, &rig};
}

// True when no morph target can change the rest stream this frame. Targets
// without deltas never deform, matching Player::skin.
[[nodiscard]] inline bool morphsInactive(const Rig& rig, const Player& player) {
    const auto weights = player.weights();
    if (weights.size() != rig.morphs.size())
        return false;
    for (size_t i = 0; i < weights.size(); ++i)
        if (!std::isfinite(weights[i]) || (weights[i] != 0 && !rig.morphs[i].deltas.empty()))
            return false;
    return true;
}

// The rig's rest vertices with the player's shape keys applied, exactly as Player::skin
// applies them before it skins. Give the result to render::Skinning::reshape when the
// weights changed, then write the palette of the actor yourself: writePose refuses a
// player with active shape keys. False for another rig or a weight that is not finite.
// With `runs` only those vertices of `out` are written.
[[nodiscard]] inline bool morphRest(const Rig& rig, const Player& player, std::vector<render::Vertex>& out,
                                    std::span<const render::SkinRun> runs) {
    const auto weights = player.weights();
    if (!player.boundTo(rig) || weights.size() != rig.morphs.size())
        return false;
    for (const float w : weights)
        if (!std::isfinite(w))
            return false;
    out.resize(rig.vertices.size());
    for (const auto& run : runs)
        std::copy_n(rig.vertices.begin() + run.first, run.count, out.begin() + run.first);
    for (size_t i = 0; i < weights.size(); ++i) {
        const float w = weights[i];
        if (w == 0)
            continue;
        for (const auto& delta : rig.morphs[i].deltas) {
            auto& v = out[delta.vertex];
            v.position += delta.position * w;
            v.normal += delta.normal * w;
            v.tangent += glm::vec4(delta.tangent * w, 0);
        }
    }
    return true;
}

[[nodiscard]] inline bool morphRest(const Rig& rig, const Player& player, std::vector<render::Vertex>& out) {
    const render::SkinRun all{0, uint32_t(rig.vertices.size())};
    return morphRest(rig, player, out, std::span(&all, 1));
}

// The vertices that shape keys can move. Give them to morphRest and Skinning::reshape as well, and only they are
// written and sent. Runs with a small gap between them are joined.
[[nodiscard]] inline std::vector<render::SkinRun> morphRuns(const Rig& rig, uint32_t gap = 64) {
    std::vector<bool> moved(rig.vertices.size());
    for (const auto& morph : rig.morphs)
        for (const auto& delta : morph.deltas)
            moved[delta.vertex] = true;
    std::vector<render::SkinRun> runs;
    for (uint32_t i = 0; i < moved.size(); ++i)
        if (moved[i]) {
            if (!runs.empty() && i - runs.back().first <= runs.back().count + gap)
                runs.back().count = i + 1 - runs.back().first;
            else
                runs.push_back({i, 1});
        }
    return runs;
}

enum class GpuPose {
    posed,  // palette written for this actor
    morphs, // active morph targets: skin this actor on the CPU instead
    invalid // unbound player, mismatched actor or non-finite pose
};

// Call after sampling the pose and before Pipeline::draw. On anything but
// `posed` the previous palette remains resident. A tagged actor (see
// skinActor) accepts only its own rig. Untagged low-level actors are checked
// by size alone.
[[nodiscard]] inline GpuPose writePose(const Rig& rig, const Player& player, render::Skinning& skinning,
                                       size_t actor) {
    if (!player.boundTo(rig) || actor >= skinning.actors() || skinning.joints(actor) != rig.bindings.size() ||
        skinning.vertices(actor) != rig.vertices.size())
        return GpuPose::invalid;
    if (const auto* tag = skinning.identity(actor); tag && tag != &rig)
        return GpuPose::invalid;
    if (!morphsInactive(rig, player))
        return GpuPose::morphs;
    return skinning.writePalette(actor, [&](std::span<glm::mat4> out) { return player.writePalette(out); })
               ? GpuPose::posed
               : GpuPose::invalid;
}
} // namespace raysynapse::animation
