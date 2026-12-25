#pragma once

#include "../render/scene.hpp"
#include <glm/gtc/quaternion.hpp>
#include <array>
#include <span>
#include <string_view>

namespace engine::animation {
using render::Vertex;

struct Transform {
    glm::vec3 translation{0};
    glm::quat rotation{1, 0, 0, 0};
    glm::vec3 scale{1};
};
struct Bone {
    std::string name;
    int parent = -1;
    Transform rest{};
};
// A joint can appear in more than one skin, each with a distinct bind space.
struct Binding {
    uint32_t bone = 0;
    glm::mat4 inverseBind{1};
};
struct Influence {
    std::array<uint32_t, 8> bindings{};
    std::array<float, 8> weights{}; // Sum to 1. Zero-weight entries need no valid binding.
};
struct Delta {
    uint32_t vertex = 0;
    glm::vec3 position{0}, normal{0}, tangent{0};
};
struct Morph {
    std::string name;
    float rest = 0;
    std::vector<Delta> deltas;
};
enum class Channel { translation, rotation, scale, weight };
enum class Interpolation { step, linear, cubic };
struct Track {
    Channel channel = Channel::translation;
    uint32_t target = 0; // Bone, or morph for a weight channel.
    Interpolation interpolation = Interpolation::linear;
    std::vector<float> times;
    // xyzw rotations, xyz translations/scales, x weights. Cubic keys store in, value, out.
    std::vector<glm::vec4> values;
};
struct Clip {
    std::string name;
    float duration = 0;
    std::vector<Track> tracks;
};
// Value of a valid track at a time in seconds, clamped to its first and last key. Rotations
// come back as xyzw and are not normalized. The player and the animation graph share it.
glm::vec4 sampleTrack(const Track& track, float seconds);
struct Cue {
    double time;
    std::string_view name;
};
// Ordered source times in [0, loopDuration), or nonnegative for a one-shot (duration 0).
// Writes absolute occurrences in (from, to]. Use from < 0 to include an initial cue at 0.
// Names are borrowed, input and output must not alias. Rejects more than 4096 hits per call.
bool sampleCues(std::span<const Cue> cues, double from, double to, double loopDuration,
                std::vector<Cue>& out);

struct Rig {
    std::vector<Bone> bones; // Parent precedes child. Includes unskinned ancestors.
    std::vector<Binding> bindings;
    std::vector<Vertex> vertices;
    std::vector<Influence> influences;
    std::vector<Morph> morphs;
    std::vector<Clip> clips;

    bool validate(std::string& error) const;
    int clip(std::string_view name) const;
    int bone(std::string_view name) const;
};

// Append the clips of a rig with the same skeleton, so many characters can play one library of
// motions. Bones and morphs match by name. Rotations and scales carry over as they are, so the
// rest rotation of a keyed bone may differ by at most one degree between the rigs. A
// translation keeps its offset from the rest position, times travelScale: pass the hip height
// of this character over that of the library to keep its feet on the ground. Its pace then
// scales alike. Tracks for bones and morphs that the rig lacks are left out and counted in the
// result. Throws std::invalid_argument naming the clip or bone and leaves the rig unchanged
// when a clip name is taken, a rest rotation differs, no track of a clip fits or travelScale
// is not positive and finite. Call it before binding a Player or building a Graph.
size_t shareClips(Rig& rig, const Rig& library, float travelScale = 1);

// Each instance borrows an immutable Rig. Allocate working storage only at bind time.
// Times are seconds. The caller owns the clock, pause and simulation cadence.
class Player {
  public:
    bool bind(const Rig& rig);
    bool bind(Rig&&) = delete;
    bool bind(const Rig&&) = delete;
    // A moved-from player can be rebound without retaining a usable borrowed pose.
    [[nodiscard]] bool bound() const { return rig && !world.empty(); }
    [[nodiscard]] bool boundTo(const Rig& asset) const { return bound() && rig == &asset; }
    bool play(int clip, bool loop = true, float fadeSeconds = 0);
    // Resume on this player's bound rig, matching both live cursors by exact, unique clip names.
    // Retain normalized times, loop modes and fade timing. A zero-length loop starts at zero,
    // a completed one-shot stays at the end. Frozen pose fades cannot be transferred.
    // Refusal leaves this player untouched. The host owns speed, pause and motion history.
    // Reapply layers, morph overrides and IK, then skin to refresh bounds and seed new history.
    bool resumeFrom(const Player& prior);
    bool advance(double dt);
    // Show a pose computed elsewhere, for example by an Animator, instead of clip playback.
    // locals holds one transform per bone and weights one value per morph, or none to keep the
    // rest weights. Until the next play, seek, resumeFrom or bind, advance keeps showing this
    // pose instead of a clip, so Stage::update skins it. Layers, rotate, aim, reach and morph
    // apply on top and expire at the next advance, as with clip playback: with Stage, put IK in
    // the Animator before drive. A wrong count or a nonfinite value returns false and changes nothing.
    bool drive(std::span<const Transform> locals, std::span<const float> weights = {});
    [[nodiscard]] bool driven() const { return bound() && held; }
    // Sample a clip absolutely, discarding fades. Looping samples wrap at the end.
    bool seek(double seconds);
    double time() const { return bound() ? current.time : 0; }
    int clip() const { return bound() ? current.id : -1; }
    bool looping() const { return bound() && current.loop; }
    bool finished() const;

    // Pose layers expire on the next sample. Targets and poles are actor-space points.
    // Sample only keyed channels. Restrict bones to a subtree and always include keyed
    // morphs. Additive layers apply the clip's local change from the rig's rest pose.
    bool layer(int clip, double seconds, float weight = 1, bool additive = false, int rootBone = -1,
               bool loop = false);
    bool rotate(int bone, glm::quat localDelta, float weight = 1);
    bool morph(std::string_view name, float value, float weight = 1);
    // Resample matching tracks across meshes, preserving the original per-mesh curves.
    bool retimeMorph(std::string_view name, double seconds);
    bool aim(int bone, glm::vec3 localForward, glm::vec3 target, float maxRadians, float weight = 1);
    // A valid but unreachable target extends/folds the chain without stretching.
    bool reach(int upper, int middle, int end, glm::vec3 target, glm::vec3 pole, float weight = 1);
    std::span<const Transform> locals() const { return pose.local; }
    std::span<const glm::mat4> joints() const { return world; }
    std::span<const float> weights() const { return pose.weights; }

    // For custom GPU skinning. Write one joint-world * inverse-bind matrix per binding.
    [[nodiscard]] bool writePalette(std::span<glm::mat4> matrices) const;
    // Supply a distinct output with rig.vertices.size() vertices. In motion mode pass the
    // previous frame's result (or a copy of the rest vertices on the first frame).
    // COLOR.xyz carries the previous position and COLOR.w carries packed RGB8.
    bool skin(std::span<Vertex> output, bool motion = false);
    glm::vec3 minimum() const { return lower; }
    glm::vec3 maximum() const { return upperBound; }

  private:
    struct Cursor {
        int id = -1;
        bool loop = false;
        double time = 0;
    };
    struct Pose {
        std::vector<Transform> local;
        std::vector<float> weights;
    };
    struct Weight {
        uint32_t binding;
        float factor;
    };
    struct SkinRun {
        size_t end;
        uint8_t count;
    };
    const Rig* rig = nullptr;
    Cursor current, outgoing;
    Pose pose, source;
    double fade = 0, elapsed = 0;
    bool frozen = false, held = false;
    std::vector<glm::mat4> world, palette;
    std::vector<Vertex> morphed;
    std::vector<float> packed;
    std::vector<Weight> active;
    std::vector<SkinRun> runs;
    std::vector<uint8_t> layerMask;
    size_t morphBegin = 0, morphEnd = 0;
    glm::vec3 lower{0}, upperBound{0};
    void tick(Cursor& cursor, double dt) const;
    void sample(const Cursor& cursor, Pose& dst) const;
    void updateWorld(size_t from = 0);
    bool align(int bone, glm::vec3 from, glm::vec3 to, float maxRadians, float weight);
};

} // namespace engine::animation
