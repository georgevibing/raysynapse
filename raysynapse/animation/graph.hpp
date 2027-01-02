#pragma once

// Optional animation graph for game characters: parameters, states, 1D and 2D blend spaces,
// transitions, layers with joint masks, clip events, root motion, two-bone IK and look-at.
// It reads clips from a borrowed Rig and produces a local pose that Player::drive shows, so
// the existing CPU and GPU skinning paths, attachments and motion history all apply.
// GLM only. A host that does not include this header pays nothing for it.

#include "animation.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace raysynapse::animation {

// What the caller describes. Every name refers to a clip or joint of the rig or to an item
// declared in the same description. Graph checks them all when it is built.
namespace graph {

// number holds any finite float, flag holds 0 or 1. A trigger is set by Animator::trigger
// and cleared at the end of the update in which a transition that tests it fires, in every
// layer that tests it, or after it has waited `lasts` seconds, or by Animator::reset.
enum class Kind { number, flag, trigger };
struct Parameter {
    std::string name{};
    Kind kind = Kind::number;
    float initial = 0;
    // Triggers only: seconds a trigger waits for a transition before it clears itself, counted
    // in update time. The update in which it is set always tests it. Infinity waits until a
    // transition consumes it.
    float lasts = .25f;
};

// A blend-space sample. 1D spaces read at.x only.
struct Sample {
    std::string clip{};
    glm::vec2 at{0};
};

// A state plays one clip, or a blend space when samples is not empty. Name the parameter
// that positions a 1D space in x. Name a second one in y for a 2D space. Samples share one
// normalized phase, so clips of different lengths stay in step.
struct State {
    std::string name{};
    std::string clip{};
    std::vector<Sample> samples{};
    std::string x{}, y{};
    bool loop = true;
    float speed = 1;           // Playback rate. Negative plays backward.
    std::string speedScale{};    // Optional number parameter multiplied into speed each update.
};

enum class Is { greater, less, atLeast, atMost, set, clear };
// number: greater, less, atLeast or atMost value. flag: set or clear. trigger: set.
struct Condition {
    std::string parameter{};
    Is is = Is::set;
    float value = 0;
};

// Shape of the blend weight over a transition. smooth is smoothstep.
enum class Ease { linear, smooth, in, out };

struct Transition {
    std::string from{}; // Empty means from any state except the destination itself.
    std::string to{};
    std::vector<Condition> when{}; // All must hold. An empty list needs an exit time.
    float seconds = .2f;
    float exitTime = -1;          // Normalized time of the source state, in [0, 1]. Negative: none.
    Ease ease = Ease::smooth;
    int priority = 0;             // Higher is tested first and may interrupt a lower one.
    bool syncPhase = false;       // Start the destination at the source's normalized phase.
};

// Mask entries apply in order. With descendants the weight also covers the joint's subtree.
struct Mask {
    std::string joint{};
    float weight = 1;
    bool descendants = true;
};
enum class Blend { override, additive };
// The first layer is the base. Later layers apply in order. A layer without a mask also
// blends morph weights. A masked layer leaves morph weights alone.
struct Layer {
    std::string name{};
    std::vector<State> states{}; // The first is the entry state.
    std::vector<Transition> transitions{};
    Blend blend = Blend::override;
    float weight = 1;
    std::string weightScale{}; // Optional number parameter multiplied into weight, clamped to [0, 1].
    std::vector<Mask> mask{};  // Empty covers every joint.
};

// A named moment in a clip, in seconds within [0, duration]. In a blend space, markers with
// the same name must sit at the same fractions of every sample clip that has them, so they
// fire once from the shared phase. Graph rejects a space where they differ.
struct Marker {
    std::string clip{};
    double time = 0;
    std::string name{};
};

// Two-bone IK on three joints that form a chain, such as thigh, shin and foot.
struct Limb {
    std::string name{}, upper{}, middle{}, end{};
};
// Turn a chain toward a point, root first. forward is the aiming axis in the last joint's
// space. limits holds one maximum turn in radians for every joint, or one value for all.
struct Look {
    std::string name{};
    std::vector<std::string> chain{};
    glm::vec3 forward{0, 0, 1};
    std::vector<float> limits{glm::radians(60.f)};
};

struct Description {
    std::vector<Parameter> parameters{};
    std::vector<Layer> layers{};
    std::vector<Marker> markers{};
    std::string rootMotion{}; // Joint whose planar travel and yaw become root motion. Empty: none.
    std::vector<Limb> limbs{};
    std::vector<Look> looks{};
};
} // namespace graph

// A fired marker. name borrows from the Graph.
struct Event {
    std::string_view name;
    int layer = 0, state = 0, clip = 0;
    float weight = 0; // Weight of the state in its layer times the weight of the samples with this marker.
    double time = 0;  // Seconds into the clip, the sample with the largest weight in a blend space.
    float at = 0;     // Fraction of the update at which it fired, in [0, 1]. Events are sorted by it.
};

// Root travel since the previous update, in the actor's frame at the start of that update.
// Apply translation first, then turn by yaw (radians about +Y).
struct RootMotion {
    glm::vec3 translation{0};
    float yaw = 0;
};

// An immutable compiled description. Building it allocates and throws std::invalid_argument
// with the offending name and what exists instead. It borrows the rig: keep the rig alive
// and unchanged at a stable address while the graph and its animators exist. Animators and
// their events borrow the graph, so it cannot be copied or moved: hold it in a unique_ptr or
// another stable place. A Graph may be shared by animators on several threads.
class Graph {
  public:
    Graph(const Rig& rig, const graph::Description& description);
    Graph(Rig&&, const graph::Description&) = delete;
    Graph(const Rig&&, const graph::Description&) = delete;
    Graph(const Graph&) = delete;
    Graph& operator=(const Graph&) = delete;

    [[nodiscard]] const Rig& rig() const { return *rig_; }
    // Indices for the per-frame calls. Each throws std::invalid_argument naming the miss.
    [[nodiscard]] int parameter(std::string_view name) const;
    [[nodiscard]] int layer(std::string_view name) const;
    [[nodiscard]] int state(int layer, std::string_view name) const;
    [[nodiscard]] int limb(std::string_view name) const;
    [[nodiscard]] int look(std::string_view name) const;
    [[nodiscard]] std::size_t layers() const { return layers_.size(); }
    [[nodiscard]] std::size_t limbs() const { return limbs_.size(); }
    [[nodiscard]] std::size_t looks() const { return looks_.size(); }
    [[nodiscard]] std::string_view stateName(int layer, int state) const;

    // Blend-space weights at a point, one per sample in declaration order. They sum to 1.
    // Points outside a 1D range or a 2D hull clamp to the nearest edge. For tests and tools.
    void weights(int layer, int state, glm::vec2 at, std::span<float> out) const;

  private:
    friend class Animator;
    struct Param {
        std::string name;
        graph::Kind kind;
        float initial;
        float lasts;
    };
    struct Sample {
        int clip;
        glm::vec2 at;
        float duration;
    };
    // A marker of a state at a normalized phase. carriers lists (sample, seconds) for each
    // sample clip with it, or one entry for a single-clip state.
    struct StateMark {
        double phase;
        std::string_view name;
        std::vector<std::pair<int, double>> carriers;
    };
    struct State {
        std::string name;
        int clip = -1; // Single-clip state.
        std::vector<Sample> samples;
        std::vector<std::array<int, 3>> triangles; // 2D only.
        std::vector<int> sorted;                   // 1D only: samples in increasing x.
        int x = -1, y = -1;
        int dimensions = 0;
        bool loop = true;
        float speed = 1;
        int speedScale = -1;
        std::vector<StateMark> marks; // Sorted by phase.
    };
    struct Condition {
        int parameter;
        graph::Is is;
        float value;
    };
    struct Transition {
        int from, to;
        std::vector<Condition> when;
        float seconds, exitTime;
        graph::Ease ease;
        int priority;
        bool syncPhase;
    };
    struct Layer {
        std::string name;
        std::vector<State> states;
        std::vector<Transition> transitions; // Sorted by priority, then declaration.
        graph::Blend blend;
        float weight;
        int weightScale;
        std::vector<float> mask; // Per joint. Empty covers all.
    };
    struct Mark {
        double time;
        std::string name;
    };
    struct Root {
        int joint = -1;
        glm::mat4 parent{1}, inverseParent{1};
        glm::quat parentRotation{1, 0, 0, 0};
    };
    struct RootClip {
        const Track* translation = nullptr;
        const Track* rotation = nullptr;
        glm::vec3 start{0}; // Actor-space root position at time zero.
        float startYaw = 0;
        std::vector<float> keyYaw, keyRaw; // Unwrapped and raw yaw at rotation keys.
    };
    struct Limb {
        std::string name;
        int upper, middle, end;
    };
    struct Look {
        std::string name;
        std::vector<int> chain;
        glm::vec3 forward;
        std::vector<float> limits;
    };

    const Rig* rig_;
    std::vector<Param> params_;
    std::vector<Layer> layers_;
    std::vector<std::vector<Mark>> marks_; // Per clip, sorted by time.
    Root root_;
    std::vector<RootClip> rootClips_; // Per clip when root motion is on.
    std::vector<Limb> limbs_;
    std::vector<Look> looks_;
    std::size_t mostMarks_ = 0;   // Most markers of any state.
    std::size_t mostSamples_ = 1; // Most samples of any state, and 1 for a clip.

    void blendWeights(const State& state, glm::vec2 at, std::span<float> out) const;
    float rootYaw(int clip, float seconds) const;
    glm::vec3 rootPosition(int clip, float seconds) const;
};

// One character's playback of a Graph. Construction and bind allocate every buffer it uses.
// Parameter edits, update, solve and apply never allocate. The graph must outlive the
// animator at the same address. Use an animator from one thread at a time.
class Animator {
  public:
    explicit Animator(const Graph& graph);
    Animator(Graph&&) = delete;
    Animator(const Graph&&) = delete;

    // Switch to another graph, for example after a live reload. Parameters, states and
    // targets with the same names keep their values and phases. Each layer blends from the
    // last pose over blendSeconds. The new graph must use the same rig.
    void bind(const Graph& graph, float blendSeconds = .2f);
    void bind(Graph&&, float = 0) = delete;
    void bind(const Graph&&, float = 0) = delete;
    [[nodiscard]] const Graph& graph() const { return *graph_; }

    // Throw std::invalid_argument on an unknown index or name, a wrong kind or a nonfinite value.
    void set(int parameter, float value);
    void set(std::string_view parameter, float value) { set(graph_->parameter(parameter), value); }
    void set(int parameter, bool value) { set(parameter, value ? 1.f : 0.f); }
    void set(std::string_view parameter, bool value) { set(graph_->parameter(parameter), value); }
    // Double and integer values convert to float, so set(speed, 1.5) and set(flag, 1) work.
    void set(int parameter, double value) { set(parameter, static_cast<float>(value)); }
    void set(int parameter, int value) { set(parameter, static_cast<float>(value)); }
    void set(std::string_view parameter, double value) { set(graph_->parameter(parameter), value); }
    void set(std::string_view parameter, int value) { set(graph_->parameter(parameter), value); }
    void trigger(int parameter);
    void trigger(std::string_view parameter) { trigger(graph_->parameter(parameter)); }
    // Clear a trigger that has not fired, for example when the action it asked for is no
    // longer possible.
    void reset(int trigger);
    void reset(std::string_view trigger) { reset(graph_->parameter(trigger)); }
    [[nodiscard]] float get(int parameter) const;
    // Fire markers when a state plays backward. Off by default.
    void reverseEvents(bool on) { reverse_ = on; }

    // IK goals in actor space. They persist until changed and start with weight 0.
    void reach(int limb, glm::vec3 target, glm::vec3 pole, float weight);
    void look(int look, glm::vec3 target, float weight);

    // Advance by seconds (finite, nonnegative), run transitions and blend every layer.
    // Returns false and changes nothing for an invalid time.
    bool update(double seconds);
    // Apply limbs, then looks, on top of the last update. Call after update and before apply.
    void solve();
    // Show the result on a player bound to the graph's rig. False for another rig.
    bool apply(Player& player) const;

    [[nodiscard]] std::span<const Transform> locals() const { return final_.local; }
    [[nodiscard]] std::span<const float> weights() const { return final_.weights; }
    [[nodiscard]] RootMotion rootMotion() const { return motion_; }
    [[nodiscard]] std::span<const Event> events() const { return events_; }
    // Markers that the last update() passed and left out of events(), because it reports at most five passes over a loop.
    [[nodiscard]] std::uint64_t droppedEvents() const { return dropped_; }
    [[nodiscard]] int state(int layer) const;
    [[nodiscard]] double phase(int layer) const; // Normalized, in [0, 1).
    [[nodiscard]] bool transitioning(int layer) const;

  private:
    struct Pose {
        std::vector<Transform> local;
        std::vector<float> weights;
    };
    struct Playing {
        int state = -1;
        double phase = 0;
        bool fresh = true; // Include markers exactly at the start on the next advance.
    };
    struct Run {
        Playing current, source;
        bool blending = false, frozen = false;
        double elapsed = 0, seconds = 0;
        graph::Ease ease = graph::Ease::linear;
        int priority = 0;
        Pose snapshot, out;
        std::vector<float> currentWeights, sourceWeights; // One per sample of the largest blend space.
        // Root travel per second shown last update, and the rate the frozen snapshot keeps.
        RootMotion velocity, frozenVelocity;
    };
    struct Reach {
        glm::vec3 target{0}, pole{0, 0, 1};
        float weight = 0;
    };
    struct Aim {
        glm::vec3 target{0};
        float weight = 0;
    };

    const Graph* graph_;
    std::vector<float> values_;
    std::vector<double> waited_;    // Seconds each set trigger has waited.
    std::vector<char> consumed_;    // Triggers a transition fired on this update.
    std::vector<Run> runs_;
    std::vector<Reach> reaches_;
    std::vector<Aim> aims_;
    Pose scratch_, other_, final_;
    std::vector<glm::mat4> world_;
    std::vector<Transform> original_;
    std::vector<Event> events_;
    std::uint64_t dropped_ = 0;
    RootMotion motion_;
    bool reverse_ = false, solved_ = false;

    // Loops of one clip whose markers a single update fires, after the first.
    static constexpr double eventLoops = 4;

    void allocate();
    void reserveEvents();
    float rate(const Graph::State& state) const;
    float duration(const Graph::State& state, std::span<const float> weights) const;
    void stateWeights(const Graph::State& state, std::span<float> weights) const;
    void sampleClip(int clip, double seconds, Pose& out) const;
    void sampleState(const Graph::State& state, std::span<const float> weights, double phase, Pose& out);
    void layerPose(std::size_t layer, Run& run);
    [[nodiscard]] float layerWeight(std::size_t layer) const;
    static void blendInto(const Pose& from, Pose& to, float f);
    void advance(int layer, Playing& playing, std::span<const float> weights, double seconds, float weight,
                 RootMotion* motion, double& before, double& after);
    RootMotion clipMotion(int clip, double from, double to, bool loop) const;
    bool passes(const Graph::Transition& transition, double before, double after, bool loop, bool backward) const;
    double entry(const Graph::State& state, std::span<const float> values) const;
    void computeWorld(std::size_t from = 0);
    bool alignJoint(int joint, glm::vec3 from, glm::vec3 to, float maxRadians);
    void solveLimb(const Graph::Limb& limb, const Reach& goal);
    void solveLook(const Graph::Look& look, const Aim& goal);
};

} // namespace raysynapse::animation
