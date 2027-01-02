#pragma once

#include "dynamic-range.hpp"
#include "rig-stamp.hpp"
#include "scene_view.hpp"
#include <raysynapse/animation/import.hpp>
#include <raysynapse/animation/surface.hpp>
#include <raysynapse/render/renderer.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace model_viewer {

struct ClipOptions {
    raysynapse::animation::ReadOptions readOptions{};
    int initialClipIndex = 0;       // Ignored when initialClipName is nonempty or rig has no clips.
    std::string initialClipName{};  // Optional clip name override; throws if nonempty and not found.
    bool loop = true;
    bool autoplay = true;
    double speed = 1.0;
    bool packedMotion = false;      // Opt-in only; default preserves authored vertex RGBA colour.
    DynamicRange prefix{};         // Optional dynamic RGBA draws preceding the final actor.
    int surfaceDraw = -1;          // Optional actor-local draw with independent vertex indices.
    double initialPhase = 0;      // Fraction of the selected clip, independent of its new duration.
    std::optional<RigStamp> stamp{};
};

// Opt-in rigged-model playback adapter for the model viewer.
// Default-constructed instances are inactive and leave the static .pack / rest-pose .glb path unaffected.
class ClipPlayer {
  public:
    [[nodiscard]] size_t surfaceSpan() const noexcept { return surfaceCount_; }

    void clear() noexcept { *this = ClipPlayer{}; }

    // Load a compiled .rig (from offline glTF rig compiler or ribbon.rig) into a fresh Scene.
    // Strong exception guarantee: on failure, this ClipPlayer remains unchanged.
    // A prior player is borrowed only during attachment. Its playback overrides the initial
    // clip, loop, speed and autoplay options. All geometry and packing options remain local.
    [[nodiscard]] raysynapse::render::Scene loadRig(const std::filesystem::path& rigPath,
                                                const ClipOptions& options = {}, const ClipPlayer* prior = nullptr) {
        raysynapse::render::Scene scene;
        attachRig(scene, rigPath, options, prior);
        return scene;
    }

    // Stage both changes so an unknown clip or invalid rig leaves the old scene and player intact.
    // Append only before renderer creation. Use attachActor for a stage already under construction.
    void attachRig(raysynapse::render::Scene& scene, const std::filesystem::path& rigPath,
                   const ClipOptions& options = {}, const ClipPlayer* prior = nullptr) {
        if (rigPath.empty())
            throw std::invalid_argument("Rig path must not be empty");
        auto staged = scene;
        auto actor = raysynapse::animation::appendActor(staged, rigPath, options.readOptions);
        attachActor(staged, std::move(actor), options, prior);
        scene = std::move(staged);
    }

    // Attach an already-appended Actor (whose ranges live in scene) to this player.
    void attachActor(raysynapse::render::Scene& scene, raysynapse::animation::Actor actor,
                     const ClipOptions& options = {}, const ClipPlayer* prior = nullptr) {
        if (!std::isfinite(options.speed) || options.speed <= 0.0)
            throw std::invalid_argument("Playback speed must be finite and positive");
        ClipPlayer next;
        next.actor_ = std::make_unique<raysynapse::animation::Actor>(std::move(actor));
        const auto& mesh = *next.actor_;
        const auto& rig = mesh.rig;
        if (!next.player_.bind(rig))
            throw std::invalid_argument("Cannot bind an invalid rig");

        next.looping_ = prior ? prior->looping_ : options.loop;
        next.speed_ = prior ? prior->speed_ : options.speed;
        if (prior) {
            if (!next.player_.resumeFrom(prior->player_)) {
                // Preserve the more specific missing/ambiguous action errors on a refused reload.
                (void)uniqueClip(rig, prior->reloadOptions().initialClipName);
                throw std::invalid_argument("Keep both action names. Resume with P if paused, let the blend "
                                            "finish and retry Shift+U, or press U to start the first clip");
            }
            next.clipIndex_ = next.player_.clip();
            next.fadeRemaining_ = prior->fadeRemaining_;
            next.playing_ = prior->playing_;
        } else if (!options.initialClipName.empty() || !rig.clips.empty()) {
            const int index = options.initialClipName.empty() ? options.initialClipIndex
                                                              : uniqueClip(rig, options.initialClipName);
            if (!next.selectClip(index))
                throw std::invalid_argument("Unknown initial clip");
            if (options.initialPhase != 0 && !next.scrubNormalized(options.initialPhase))
                throw std::invalid_argument("Expected a clip phase between 0 and 1");
            next.playing_ = options.autoplay;
        }
        next.prefix_ = options.prefix;
        next.range_ = DynamicRange(scene, mesh.firstDraw, mesh.drawCount, mesh.firstVertex, rig.vertices.size());
        if (!next.matches(scene))
            throw std::invalid_argument("Expected disjoint dynamic RGBA draws followed by one rig");
        next.canPack_ = next.range_.opaque() &&
                        std::ranges::all_of(rig.vertices, [](const auto& v) { return v.color.w == 1.0f; });
        if (!next.setPackedMotion(options.packedMotion))
            throw std::invalid_argument("Packed motion requires an opaque rig with opaque vertex colours");
        if (options.surfaceDraw < -1)
            throw std::invalid_argument("Invalid surface draw");
        if (options.stamp && options.surfaceDraw < 0)
            throw std::invalid_argument("rig-stamp requires rig-surface");
        if (options.surfaceDraw >= 0) {
            const auto part = static_cast<uint32_t>(options.surfaceDraw);
            if (part >= mesh.drawCount)
                throw std::invalid_argument("rig-surface index exceeds actor draw count");
            const auto& draw = scene.draws[mesh.firstDraw + part];
            if (!draw.indexCount || draw.firstIndex > scene.indices.size() ||
                draw.indexCount > scene.indices.size() - draw.firstIndex)
                throw std::invalid_argument("Invalid surface drawing range");
            auto indices = std::span(scene.indices).subspan(draw.firstIndex, draw.indexCount);
            const auto [low, high] = std::minmax_element(indices.begin(), indices.end());
            if (*low < mesh.firstVertex || *high - mesh.firstVertex >= rig.vertices.size())
                throw std::invalid_argument("Surface spans another actor");
            next.surfaceStart_ = *low;
            next.surfaceCount_ = size_t(*high) - *low + 1;
            std::vector<uint8_t> used(next.surfaceCount_);
            for (auto i : indices)
                used[i - *low] = 1;
            for (const auto& other : std::span(scene.draws).subspan(mesh.firstDraw, mesh.drawCount)) {
                if (&other == &draw)
                    continue;
                for (auto i : std::span(scene.indices).subspan(other.firstIndex, other.indexCount))
                    if (i >= *low && i <= *high && used[i - *low])
                        throw std::invalid_argument("Split rig-surface vertices shared with other draws");
            }
            const auto rest = std::span(rig.vertices).subspan(*low - mesh.firstVertex, next.surfaceCount_);
            if (!next.frames_.bind(rest, indices, *low))
                throw std::invalid_argument("Cannot prepare surface triangles");
            if (options.stamp) {
                next.stamp_ = std::make_unique<BoundStamp>(scene, *options.stamp, draw.node, rest, indices, *low);
                next.stampLift_ = options.stamp->lift;
                next.range_ = DynamicRange(scene, mesh.firstDraw, scene.draws.size() - mesh.firstDraw,
                                           mesh.firstVertex, scene.vertices.size() - mesh.firstVertex);
            }
        }
        scene.updateWorld();
        next.dirty_ = true;
        next.pendingCut_ = true;
        if (!next.publish(scene))
            throw std::invalid_argument("Actor range does not match target scene");
        next.restBounds_ = computeModelBounds(scene);
        *this = std::move(next);
    }

    [[nodiscard]] bool active() const noexcept { return actor_ != nullptr && player_.bound(); }
    [[nodiscard]] const raysynapse::animation::Actor* actor() const noexcept { return actor_.get(); }
    [[nodiscard]] const raysynapse::animation::Player& player() const noexcept { return player_; }

    [[nodiscard]] int clipCount() const noexcept {
        return active() ? static_cast<int>(actor_->rig.clips.size()) : 0;
    }
    [[nodiscard]] int clipIndex() const noexcept { return active() ? clipIndex_ : -1; }
    [[nodiscard]] std::string_view clipName() const noexcept {
        return (active() && clipIndex_ >= 0 && static_cast<size_t>(clipIndex_) < actor_->rig.clips.size())
                   ? std::string_view(actor_->rig.clips[static_cast<size_t>(clipIndex_)].name)
                   : std::string_view{};
    }
    [[nodiscard]] std::string_view clipName(int index) const noexcept {
        if (!active() || index < 0 || static_cast<size_t>(index) >= actor_->rig.clips.size())
            return {};
        return actor_->rig.clips[static_cast<size_t>(index)].name;
    }
    [[nodiscard]] double clipDuration(int index) const noexcept {
        if (!active() || index < 0 || static_cast<size_t>(index) >= actor_->rig.clips.size())
            return 0.0;
        return static_cast<double>(actor_->rig.clips[static_cast<size_t>(index)].duration);
    }
    [[nodiscard]] double duration() const noexcept { return clipDuration(clipIndex_); }
    [[nodiscard]] double time() const noexcept { return active() ? player_.time() : 0.0; }
    [[nodiscard]] double normalizedTime() const noexcept {
        const double dur = duration();
        return dur > 0.0 ? std::clamp(time() / dur, 0.0, 1.0) : 0.0;
    }

    [[nodiscard]] bool playing() const noexcept { return active() && playing_; }
    // Value snapshot of the selected clip alone. Pass a prior player at attachment to keep a live fade.
    [[nodiscard]] ClipOptions reloadOptions() const {
        const auto name = clipName();
        if (!active() || clipIndex_ < 0)
            throw std::invalid_argument("Select an animation first or press U to reload normally");
        if (name.find_first_not_of(" \t\r\n") == std::string_view::npos ||
            name.find('\0') != std::string_view::npos)
            throw std::invalid_argument("Name the current action in Blender and press U to load it");
        (void)uniqueClip(actor_->rig, name);
        return {.initialClipName = std::string(name), .loop = looping_, .autoplay = playing_, .speed = speed_,
                .initialPhase = normalizedTime()};
    }
    [[nodiscard]] bool looping() const noexcept { return looping_; }
    [[nodiscard]] bool finished() const noexcept { return active() && fadeRemaining_ == 0.0 && player_.finished(); }
    [[nodiscard]] double speed() const noexcept { return speed_; }
    [[nodiscard]] bool packedMotion() const noexcept { return packedMotion_; }
    [[nodiscard]] unsigned firstPackedDraw() const noexcept {
        return active() && packedMotion_ ? range_.firstDraw() : UINT32_MAX;
    }
    [[nodiscard]] bool matches(const raysynapse::render::Scene& scene) const {
        if (!active() || !range_.endsAt(scene.draws.size(), scene.vertices.size()) || !range_.matches(scene))
            return false;
        if (prefix_.empty())
            return range_.startsTail(scene);
        return prefix_.startsTail(scene) && prefix_.endsAt(range_.firstDraw(), range_.firstVertex()) &&
               prefix_.matches(scene);
    }

    // Hide the actor and restore its vertex colours without relocating the shared tail.
    [[nodiscard]] bool detach(raysynapse::render::Scene& scene) {
        if (!matches(scene) || !setPackedMotion(false) || !publish(scene))
            return false;
        scene.nodes[actor_->node].visible = false;
        clear();
        pendingCut_ = true;
        return true;
    }
    [[nodiscard]] bool dirty() const noexcept { return active() && dirty_; }
    [[nodiscard]] bool pendingCut() const noexcept { return active() && pendingCut_; }
    [[nodiscard]] uint64_t publishedRevision() const noexcept { return publishedRevision_; }
    [[nodiscard]] float stampLift() const noexcept { return stampLift_; }

    [[nodiscard]] glm::vec3 actorLocalMinimum() const noexcept {
        if (stamp_)
            return dirty_ ? player_.minimum() - glm::vec3(stampLift_)
                          : glm::min(player_.minimum(), stamp_->minimum());
        return active() ? player_.minimum() : glm::vec3(0.0f);
    }
    [[nodiscard]] glm::vec3 actorLocalMaximum() const noexcept {
        if (stamp_)
            return dirty_ ? player_.maximum() + glm::vec3(stampLift_)
                          : glm::max(player_.maximum(), stamp_->maximum());
        return active() ? player_.maximum() : glm::vec3(0.0f);
    }
    [[nodiscard]] const ModelBounds& restBounds() const noexcept { return restBounds_; }

    // World-space bounds of the animated actor from its latest skinned pose.
    [[nodiscard]] ModelBounds actorWorldBounds(const raysynapse::render::Scene& scene) const {
        if (!active() || actor_->node >= scene.nodes.size())
            throw std::logic_error("No active animated actor in scene");
        const glm::mat4& world = scene.nodes[actor_->node].world;
        const glm::vec3 localLo = actorLocalMinimum();
        const glm::vec3 localHi = actorLocalMaximum();
        glm::vec3 lo(std::numeric_limits<float>::infinity());
        glm::vec3 hi(-std::numeric_limits<float>::infinity());
        for (int c = 0; c < 8; ++c) {
            const glm::vec3 corner{
                (c & 1) ? localHi.x : localLo.x,
                (c & 2) ? localHi.y : localLo.y,
                (c & 4) ? localHi.z : localLo.z,
            };
            const glm::vec3 p = glm::vec3(world * glm::vec4(corner, 1.0f));
            if (!isFiniteVec3(p))
                throw std::invalid_argument("Actor world bounds are not finite");
            lo = glm::min(lo, p);
            hi = glm::max(hi, p);
        }
        const glm::vec3 center = 0.5f * (lo + hi);
        const float radius = std::max(0.5f * glm::length(hi - lo), kMinRadius);
        return {lo, hi, center, radius};
    }

    // World-space bounds of the full scene (including deformed actor vertices).
    [[nodiscard]] static ModelBounds sceneBounds(const raysynapse::render::Scene& scene) {
        return computeModelBounds(scene);
    }

    // Switch active clip by index. fadeSeconds == 0 performs an instant cut with motion reset.
    [[nodiscard]] bool selectClip(int index, float fadeSeconds = 0.0f) {
        if (!active() || index < 0 || static_cast<size_t>(index) >= actor_->rig.clips.size() ||
            !std::isfinite(fadeSeconds) || fadeSeconds < 0.0f)
            return false;
        if (!player_.play(index, looping_, fadeSeconds))
            return false;
        clipIndex_ = index;
        dirty_ = true;
        fadeRemaining_ = fadeSeconds;
        if (fadeSeconds == 0.0f) {
            motionReset_ = true;
            pendingCut_ = true;
        }
        return true;
    }

    // Switch active clip by name. Returns false without modifying state if name is not found.
    [[nodiscard]] bool selectClip(std::string_view name, float fadeSeconds = 0.0f) {
        if (!active() || name.empty())
            return false;
        const int idx = actor_->rig.clip(name);
        if (idx < 0)
            return false;
        return selectClip(idx, fadeSeconds);
    }

    [[nodiscard]] bool setPlaying(bool play) noexcept {
        if (!active())
            return false;
        if (play && clipIndex_ < 0)
            return false;
        if (playing_ == play)
            return true;
        playing_ = play;
        if (!playing_ && packedMotion_) {
            // Seed zero local motion on pause so temporal resolve does not streak.
            motionReset_ = true;
            dirty_ = true;
        }
        return true;
    }

    [[nodiscard]] bool togglePlaying() noexcept { return setPlaying(!playing_); }

    [[nodiscard]] bool setLooping(bool loop) {
        if (!active())
            return false;
        if (looping_ == loop)
            return true;
        if (clipIndex_ >= 0) {
            const double prevTime = player_.time();
            if (!player_.play(clipIndex_, loop, 0.0f) || !player_.seek(prevTime))
                return false;
            looping_ = loop;
            dirty_ = true;
            if (player_.time() != prevTime || fadeRemaining_ > 0.0)
                notifyCut();
            fadeRemaining_ = 0.0;
        } else {
            looping_ = loop;
        }
        return true;
    }

    [[nodiscard]] bool setSpeed(double rate) noexcept {
        if (!std::isfinite(rate) || rate <= 0.0)
            return false;
        speed_ = rate;
        return true;
    }

    [[nodiscard]] bool setPackedMotion(bool enabled) noexcept {
        if (enabled && (!active() || !canPack_))
            return false;
        if (packedMotion_ == enabled)
            return true;
        packedMotion_ = enabled;
        if (active()) {
            motionReset_ = enabled;
            pendingCut_ = true;
            dirty_ = true;
        }
        return true;
    }

    // Seek to an absolute time in seconds. Discards any active crossfade and triggers motion reset.
    [[nodiscard]] bool seek(double seconds) {
        if (clipIndex() < 0 || !std::isfinite(seconds) || seconds < 0.0)
            return false;
        if (!player_.seek(seconds))
            return false;
        dirty_ = true;
        motionReset_ = true;
        pendingCut_ = true;
        fadeRemaining_ = 0.0;
        return true;
    }

    // Scrub using a normalized timeline fraction in [0, 1].
    [[nodiscard]] bool scrubNormalized(double fraction) {
        if (!active() || !std::isfinite(fraction) || fraction < 0.0 || fraction > 1.0)
            return false;
        const double dur = duration();
        if (dur <= 0.0)
            return seek(0.0);
        // The end point wraps for a looping clip and holds for a one-shot.
        return seek(fraction * dur);
    }

    // Notify the player of an external camera cut or discontinuity.
    void notifyCut() noexcept {
        if (!active())
            return;
        pendingCut_ = true;
        if (packedMotion_) {
            motionReset_ = true;
            dirty_ = true;
        }
    }

    // Read and clear the pending temporal history cut flag.
    [[nodiscard]] bool consumeCut() noexcept {
        const bool wasCut = pendingCut_;
        pendingCut_ = false;
        return wasCut;
    }

    // Advance the playback clock by dt seconds (scaled by speed) when playing.
    // Does not write to Scene; call publish(scene) or submit(...) to deform vertices.
    [[nodiscard]] bool advance(double dt, bool drivenByTake = false) {
        if (!active() || !std::isfinite(dt) || dt < 0.0)
            return false;
        // A short one-shot may reach the end before its incoming blend is complete.
        if ((!playing_ && !drivenByTake) || dt == 0.0 || finished() || (duration() == 0.0 && fadeRemaining_ == 0.0)) {
            if (motionLive_)
                dirty_ = motionReset_ = true;
            return true;
        }
        const double scaledDt = dt * speed_;
        if (!std::isfinite(scaledDt) || !player_.advance(scaledDt))
            return false;
        fadeRemaining_ = std::max(0.0, fadeRemaining_ - scaledDt);
        dirty_ = true;
        return true;
    }

    // Skin the current pose into Scene vertices, update draw bounds, and bump scene.deform.revision.
    // Avoids publishing unchanged poses. On seek/cut with packedMotion enabled, publishes twice to
    // seed zero local motion (previous position == current position).
    [[nodiscard]] bool publish(raysynapse::render::Scene& scene) {
        if (!matches(scene))
            return false;
        if (!dirty_)
            return true;
        if (!actor_->skin(scene, player_, packedMotion_))
            return false;
        if (packedMotion_ && motionReset_) {
            if (!actor_->skin(scene, player_, true))
                return false;
        }
        if (surfaceCount_) {
            const auto surface = std::span(scene.vertices).subspan(surfaceStart_, surfaceCount_);
            if (!frames_.update(surface))
                return false;
            if (stamp_)
                stamp_->update(scene, surface, packedMotion_, motionReset_);
        }
        publishedRevision_ = scene.deform.revision;
        motionLive_ = packedMotion_ && !motionReset_;
        dirty_ = false;
        motionReset_ = false;
        return true;
    }

    // Convenience: advance playback clock and publish dynamic vertex changes to Scene.
    [[nodiscard]] bool step(raysynapse::render::Scene& scene, double dt) {
        if (!advance(dt))
            return false;
        return publish(scene);
    }

    // Submit dynamic vertex changes through raysynapse::gpu::Pipeline (or a compatible test double).
    // When inactive, forwards pipeline.draw(...) directly with default static behavior untouched.
    template <class PipelineT, class LightingT, class EffectsT, class PolicyT = raysynapse::render::ScenePolicy>
    void submit(PipelineT& pipeline, raysynapse::render::Scene& scene, raysynapse::render::ViewInput view,
                const LightingT& lighting, EffectsT effects, PolicyT&& policy = PolicyT{}) {
        if (active()) {
            if (view.cut)
                notifyCut();
            if (!publish(scene))
                throw std::runtime_error("Failed to publish animated pose to scene");
            effects.packedMotion = packedMotion_;
            effects.firstPackedDraw = firstPackedDraw();
        }
        view.cut |= pendingCut_;
        pipeline.draw(view, lighting, effects, std::forward<PolicyT>(policy));
        pendingCut_ = false;
    }

  private:
    static int uniqueClip(const raysynapse::animation::Rig& rig, std::string_view name) {
        const int index = rig.clip(name);
        if (index < 0)
            throw std::invalid_argument("Action missing. Restore its exact name or press U for the first clip");
        if (std::ranges::count_if(rig.clips, [&](const auto& clip) { return clip.name == name; }) != 1)
            throw std::invalid_argument("Duplicate action name. Give actions unique names and re-export");
        return index;
    }

    // Player borrows its rig. Preserve the address when a successful load replaces the viewer state.
    std::unique_ptr<raysynapse::animation::Actor> actor_;
    DynamicRange prefix_, range_;
    raysynapse::animation::Player player_;
    raysynapse::animation::SurfaceFrames frames_;
    std::unique_ptr<BoundStamp> stamp_;
    float stampLift_ = 0;
    size_t surfaceStart_ = 0, surfaceCount_ = 0;
    int clipIndex_ = -1;
    bool looping_ = true;
    bool playing_ = false;
    double speed_ = 1.0;
    bool packedMotion_ = false;
    bool dirty_ = false;
    bool motionReset_ = false;
    bool pendingCut_ = false;
    bool canPack_ = false;
    bool motionLive_ = false;
    double fadeRemaining_ = 0.0;
    uint64_t publishedRevision_ = 0;
    ModelBounds restBounds_{};
};

} // namespace model_viewer
