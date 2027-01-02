#pragma once

#include "../render/scene.hpp"
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>
#include <array>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace raysynapse::animation {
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

// A facial expression: shape keys by name, with their weights.
struct ExpressionPart {
    std::string shape;
    float weight = 1;
};
struct Expression {
    std::string name; // Such as "happy".
    std::vector<ExpressionPart> shapes;
    // Share of blinks, gaze and speech that remains at full weight: 1 leaves them as they are, 0 suppresses them.
    float blink = 1, gaze = 1, speech = 1;
};
// Turn of an eye for the angle to its target, in radians. It grows linearly, up to `turn` at `most`.
struct GazeRange {
    float most = glm::radians(35.f), turn = glm::radians(35.f);
};
// Data about the face from a model file. See face.hpp.
struct FaceNotes {
    std::vector<Expression> expressions;
    // Joints by their usual names, such as "head", "leftEye" or "hips", where the file names them.
    std::vector<std::pair<std::string, uint32_t>> joints;
    std::array<GazeRange, 4> gaze{}; // Toward the nose, away from it, up and down.
    bool ranged = false;             // The file set `gaze`.
};

// Parameters of a joint in a swinging chain. See swing.hpp.
struct SwingJoint {
    uint32_t bone = 0;
    float stiffness = .6f; // Pull back to its pose, in multiples of its weight. 0 hangs freely, 5 hardly moves.
    float drag = .12f;     // Fraction of its velocity that it loses in 1/60 s, 0 to 1. See SwingChain::anchored.
    float gravity = 1;     // Multiple of 9.81 m/s^2.
    float radius = .015f;  // Distance that it keeps from the bodies, in metres.
    float limit = glm::pi<float>(); // Maximum angle to its pose, in radians.
    glm::vec3 down{0, -1, 0};       // Direction of gravity, in world space.
    bool operator==(const SwingJoint&) const = default;
};
// Collision capsule on a joint. A sphere if both ends are equal.
struct SwingBody {
    uint32_t bone = 0;
    glm::vec3 a{0}, b{0}; // In the space of the joint.
    float radius = 0;     // In the scale of the model.
    bool operator==(const SwingBody&) const = default;
};
struct SwingChain {
    std::string name;
    std::vector<SwingJoint> joints; // From the root to the tip. Each is a descendant of the one before it.
    std::vector<uint32_t> bodies;   // Of SwingSetup::bodies.
    glm::vec3 tip{0}; // The end of the last joint, in its space. 0: that joint does not turn and only marks the end.
    bool shaped = true;   // Upright and at rest it keeps the modelled shape. False: gravity bends it from there.
    bool anchored = true; // Drag acts on the velocity relative to the body. False: relative to the world.
    bool operator==(const SwingChain&) const = default;
};
struct SwingSetup {
    std::vector<SwingBody> bodies;
    std::vector<SwingChain> chains;
    bool operator==(const SwingSetup&) const = default;
};

struct Rig {
    std::vector<Bone> bones; // Parent precedes child. Includes unskinned ancestors.
    std::vector<Binding> bindings;
    std::vector<Vertex> vertices;
    std::vector<Influence> influences;
    std::vector<Morph> morphs;
    std::vector<Clip> clips;
    FaceNotes face{};   // Empty where the file says nothing, as for swing.
    SwingSetup swing{};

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
    // Sample the same rig and write palettes without allocating per-vertex CPU skinning
    // data. The rig must stay alive and unchanged. skin() returns false and its bounds
    // stay zero until a normal bind. A failed validation preserves the previous binding.
    bool bindPose(const Rig& rig);
    bool bindPose(Rig&&) = delete;
    bool bindPose(const Rig&&) = delete;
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
    // Edit the pose in place: edit(std::span<Transform> locals, std::span<float> weights). One call for many joints
    // costs less than one rotate() for each. It lasts until the next sample, like the calls above.
    // False, without calling edit, for a player that is not bound.
    template <class Edit> bool amend(Edit&& edit) {
        if (!bound())
            return false;
        edit(std::span<Transform>(pose.local), std::span<float>(pose.weights));
        updateWorld();
        return true;
    }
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
    struct Tables;
    const Rig* rig = nullptr;
    Cursor current, outgoing;
    Pose pose, source;
    double fade = 0, elapsed = 0;
    bool frozen = false, held = false;
    std::vector<glm::mat4> world, palette;
    std::shared_ptr<const Tables> tables;
    std::vector<uint8_t> layerMask;
    size_t morphBegin = 0, morphEnd = 0;
    glm::vec3 lower{0}, upperBound{0};
    bool prepare(const Rig& asset, bool cpuSkin);
    void tick(Cursor& cursor, double dt) const;
    void sample(const Cursor& cursor, Pose& dst) const;
    void updateWorld(size_t from = 0);
    bool align(int bone, glm::vec3 from, glm::vec3 to, float maxRadians, float weight);
};

// Changes a pose after its clip or graph and before it is drawn, for example a face or swinging hair. Stage::finish
// keeps one for a copy and calls it in every update.
class Finish {
  public:
    struct Frame {
        glm::mat4 at{1};      // World matrix of the character.
        float seconds = 0;    // Since the last call.
        bool jumped = false;  // It was moved to another place or not shown for a while: reset all motion.
        float pixels = std::numeric_limits<float>::infinity(); // Maximum pixels per metre at the character, to skip detail that is too small to see.
    };
    Finish() = default;
    Finish(const Finish&) = delete;
    Finish& operator=(const Finish&) = delete;
    virtual ~Finish() = default;
    virtual void apply(Player& player, const Frame& frame) = 0;
};

} // namespace raysynapse::animation
