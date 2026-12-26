#pragma once
// The one place where the module and Jolt Physics meet. No public header includes this.
#include "physics.hpp"

#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <Jolt/Jolt.h>
#include <Jolt/Core/JobSystem.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/GroupFilter.h>
#include <Jolt/Physics/Collision/PhysicsMaterial.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/Constraints/TwoBodyConstraint.h>
#include <Jolt/Physics/PhysicsSystem.h>
#ifdef __clang__
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <array>
#include <atomic>
#include <cmath>
#include <mutex>
#include <shared_mutex>

namespace engine::physics::detail {
inline JPH::Vec3 to(glm::vec3 v) { return {v.x, v.y, v.z}; }
inline glm::vec3 to(JPH::Vec3 v) { return {v.GetX(), v.GetY(), v.GetZ()}; }
inline JPH::Quat to(glm::quat q) { return {q.x, q.y, q.z, q.w}; }
inline glm::quat to(JPH::Quat q) { return {q.GetW(), q.GetX(), q.GetY(), q.GetZ()}; }
inline bool finite(float v) { return std::isfinite(v); }
inline bool finite(glm::vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
inline bool finite(glm::quat q) { return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w); }
[[noreturn]] void refuse(const std::string& why); // std::invalid_argument
std::string number(float value);
// Of length 1, or nothing for a rotation that is not one. Small errors of a game's own math are put right.
std::optional<glm::quat> unit(glm::quat turn);
glm::vec3 unit(glm::vec3 way, const char* what); // Throws for one without a direction.

// The material of a shape, or `none` where the body decides.
class Stuff final : public JPH::PhysicsMaterial {
  public:
    static constexpr std::uint32_t none = UINT32_MAX;
    explicit Stuff(std::uint32_t id) : id(id) {}
    const std::uint32_t id;
};
void prepare(); // Jolt itself, once.

struct ShapeAccess {
    static const JPH::Shape* get(const Shape& shape) { return static_cast<const JPH::Shape*>(shape.held.get()); }
    static Shape make(const JPH::ShapeSettings::ShapeResult& result, const char* what);
    static Shape hold(const JPH::Shape* shape);
};

// The layer of a body in Jolt: the game's layer, and what kind it is.
enum class Kind : std::uint32_t { still, moving, trigger, count };
inline JPH::ObjectLayer layerOf(Id layer, Kind kind) { return JPH::ObjectLayer(layer.value | std::uint32_t(kind) << 5); }
inline std::uint32_t gameLayer(JPH::ObjectLayer layer) { return layer & 31; }
inline JPH::EMotionType type(Motion motion) {
    return motion == Motion::still ? JPH::EMotionType::Static : motion == Motion::moving ? JPH::EMotionType::Dynamic : JPH::EMotionType::Kinematic;
}
inline Kind kindOf(JPH::ObjectLayer layer) { return Kind(layer >> 5); }

struct Slot {
    std::uint32_t version = 0; // 0 while it is free.
    Motion motion = Motion::still;
    bool trigger = false, tracked = false, pending = false;
    bool placed = false, leaving = false;
    bool driven = false, listed = false; // drive() has a goal, and it is in WorldData::driven.
    bool held = false; // By a character, which made it and takes it away.
    Id layer{}, material{};
    std::uint32_t group = 0;
    std::uint32_t partners = 0; // Entries of WorldData::apart with it.
    std::uint64_t tag = 0;
    float inertia = 1;
    Shape shape;
    Pose before{}, now{};
    Pose goal{};             // Where drive() wants it.
    glm::vec3 belt{0};
    JPH::Body* body = nullptr;
};
struct Tie {
    std::uint32_t version = 0;
    enum class Type : std::uint8_t { weld, pin, hinge, slider, rope, limb } type = Type::weld;
    Body a, b;
    JointSettings settings;
    JPH::Ref<JPH::TwoBodyConstraintSettings> how; // From the centres of both bodies. The constraint is made of it, so another one made of it is the same.
    JPH::Ref<JPH::TwoBodyConstraint> constraint;
};
// What acts in every step: characters, vehicles, ragdolls. They live beside the world and tell it when they go.
struct Actor {
    virtual ~Actor() = default;
    virtual void open() {}        // An update begins.
    virtual void act(float) {}    // Before the step of the bodies.
    virtual void after(float) {}  // And after it.
    virtual void leave() = 0;     // The world ends first.
    virtual void lose() {}        // Bodies are about to go, with Slot::leaving.
    virtual void shift(glm::vec3) {} // Everything moves.
    [[nodiscard]] virtual JPH::Constraint* tie() const { return nullptr; } // That it put into the world.
    virtual void save(JPH::StateRecorder&) const {}
    virtual void load(JPH::StateRecorder&) {}
    std::uint32_t order = 0;      // In which they were made.
};

struct Seat { // The number of a body.
    std::uint32_t slot, version;
    std::uint8_t sequence; // Tells bodies in the same slot apart for Jolt.
};
struct Roster;

struct Raw { // From the threads of a step.
    std::uint32_t a, b, subA, subB; // Numbers of Jolt.
    enum class Type : std::uint8_t { added, hit, removed } type;
    std::uint32_t materialA, materialB;
    glm::vec3 at, normal;
    float speed, slide, impulse;
};
struct Pair {
    std::uint32_t a, b;
    auto operator<=>(const Pair&) const = default;
};
struct Touch { // Two bodies that touch.
    Pair pair;
    std::uint32_t count; // Of places. 0 while both rest: Jolt forgets those, but they still lie on each other.
};

struct WorldData final : JPH::ContactListener, JPH::BroadPhaseLayerInterface, JPH::ObjectVsBroadPhaseLayerFilter, JPH::ObjectLayerPairFilter {
    Settings settings;
    std::uint32_t owner = 0;
    std::uint32_t ignores[32]{}; // One bit for each layer, both ways.
    struct Surface {
        float friction = .6f, bounce = 0, density = 1000;
    };
    std::vector<Surface> surfaces; // By id.
    JPH::PhysicsSystem system;
    std::unique_ptr<JPH::TempAllocator> scratch;
    std::atomic<std::uint32_t> urgent{0}; // Threads that go first. They write it, so it has to outlive them.
    std::unique_ptr<JPH::JobSystem> jobs;
    JPH::Ref<JPH::GroupFilter> groups;
    std::vector<Slot> slots;
    std::vector<Tie> ties;
    std::vector<std::uint32_t> freeTies;
    std::vector<Pair> apart; // Slots that pass through each other because of a joint, in order, once for each reason.
    std::uint32_t versions = 0;
    std::uint32_t used = 0;               // Slots that ever had a body. Jolt could number bodies too, but would not go back.
    std::vector<std::uint32_t> freeSlots; // Of those. The last one is taken next.
    std::vector<std::uint8_t> sequences;
    std::shared_ptr<const Roster> made;     // For save(), until a body or a joint changes.
    std::vector<Actor*> actors;
    std::uint32_t actorsMade = 0;

    glm::vec3 origin{0}; // The sum of all shifts.
    double behind = 0;  // Seconds that no step has taken yet.
    float blend = 1;    // Between the last two steps.
    std::uint64_t stepCount = 0;
    unsigned planned = 1; // Steps that are still to come in this update.
    std::vector<std::uint32_t> tracked, pending; // Bodies that move, and those that moved() has yet to name.
    std::vector<std::uint32_t> driven, put, reshaped; // By drive(), place() and shape() since the last step.
    JPH::BodyIDVector active;
    std::vector<Moved> moved;
    std::vector<Contact> contacts;
    std::vector<Visit> visits;
    std::vector<Joint> broken;
    std::vector<Touch> touches; // In the order of their pair.
    bool resting = false;       // Some of them have the count 0.
    std::uint32_t stepsNow = 0, stepsLast = 0;
    float milliseconds = 0;
    std::vector<Contact> laterContacts; // Of bodies that were removed between two updates.
    std::vector<Visit> laterVisits;
    bool updating = false; // Inside of World::update.
    std::vector<std::string> problemList;

    std::mutex rawGuard;
    std::vector<Raw> raw;
    bool watching = false;
    struct Dot {
        glm::vec3 at, normal;
    };
    std::vector<Dot> dots;
    // What the game asked since the last draw(), from any thread. The oldest go first.
    struct Question {
        glm::vec3 from{0}, way{0};
        glm::quat turn{1, 0, 0, 0};
        Shape shape{}; // None for a ray.
        std::vector<Dot> found{};
        bool overlap = false;
    };
    static constexpr std::size_t mostQuestions = 512;
    std::atomic<bool> asking = false;
    mutable std::mutex questionGuard;
    mutable std::vector<Question> questions;
    void note(Question question) const;

    // Held by questions together, and alone by everything that changes something.
    mutable std::shared_mutex guard;

    explicit WorldData(const Settings& settings);
    ~WorldData() override;

    void report(std::string problem);
    [[nodiscard]] Slot* find(Body body);
    [[nodiscard]] const Slot* find(Body body) const { return const_cast<WorldData*>(this)->find(body); }
    [[nodiscard]] Tie* find(Joint joint);
    [[nodiscard]] Body handle(std::uint32_t slot) const { return {slot, slots[slot].version, owner}; }
    [[nodiscard]] Body handle(const JPH::Body& body) const { return handle(body.GetID().GetIndex()); }
    [[nodiscard]] JPH::BodyInterface& bodies() { return system.GetBodyInterfaceNoLock(); }
    [[nodiscard]] Pose smooth(const Slot& slot) const;
    [[nodiscard]] Kind kind(const Slot& slot) const { return slot.trigger ? Kind::trigger : slot.motion == Motion::still ? Kind::still : Kind::moving; }
    [[nodiscard]] Surface surface(std::uint32_t id, const Slot& slot) const;
    void track(std::uint32_t slot);
    void wake(Slot& slot);
    void reshape(Slot& slot, const Shape& shape, float mass = 0); // 0 keeps its weight.
    void dress(Slot& slot, const Shape& shape); // The same, without a word about its weight.
    [[nodiscard]] Slot* change(Body body, bool good, const char* what);
    void open();  // An update begins.
    void list(); // Fills `moved`.
    void close(); // It ends.
    std::uint32_t create(const Shape& shape, const BodySettings& settings, const Seat* seat = nullptr); // Not in the world yet.
    std::shared_ptr<const Roster> makeUp();
    [[nodiscard]] std::vector<std::byte> moves() const;
    bool load(const Save::Data& save, const std::function<Shape(std::uint64_t, Body)>& shape);
    std::vector<Body> add(std::span<const New> bodies);
    Body add(const Shape& shape, const BodySettings& body) { return add(std::array{New{shape, body}})[0]; }
    void removeBodies(std::span<const std::uint32_t> slots);
    void removeBody(std::uint32_t slot) { removeBodies(std::span(&slot, 1)); }
    void removeTie(std::uint32_t tie);
    static void moveTie(Tie& tie, const JPH::BodyID& body, JPH::Vec3 by); // The centre of this body went there.
    struct Effort { // Newton seconds in the last step.
        float push = 0, turn = 0;
    };
    [[nodiscard]] static Effort effort(const Tie& tie);
    [[nodiscard]] bool snapped(const Tie& tie) const;
    Joint addTie(Tie tie);
    void wakeTie(const Tie& tie);
    [[nodiscard]] bool joined(std::uint32_t a, std::uint32_t b) const; // Slots.
    void part(std::uint32_t a, std::uint32_t b, bool apart); // These two pass through each other, or no longer.
    void sortGroup(std::uint32_t slot);
    void step();
    void keep(Slot& slot);
    void sortTouches();
    void enter(Actor* actor);
    void leave(Actor* actor);

    // Jolt asks these while it steps, from its threads.
    void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold, JPH::ContactSettings& settings) override;
    void OnContactPersisted(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold, JPH::ContactSettings& settings) override;
    void OnContactRemoved(const JPH::SubShapeIDPair& pair) override;
    void meet(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold, JPH::ContactSettings& settings, Raw* raw);
    JPH::uint GetNumBroadPhaseLayers() const override { return JPH::uint(Kind::count); }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override { return JPH::BroadPhaseLayer(JPH::BroadPhaseLayer::Type(kindOf(layer))); }
    bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer other) const override;
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override;
};

// The layers and bodies that a Filter lets through.
struct Asked final : JPH::BroadPhaseLayerFilter, JPH::ObjectLayerFilter, JPH::BodyFilter {
    const WorldData& world;
    std::uint32_t layers;
    std::uint32_t ignore, group;
    bool triggers;
    Asked(const WorldData& world, const Filter& filter);
    bool ShouldCollide(JPH::BroadPhaseLayer layer) const override { return triggers || JPH::BroadPhaseLayer::Type(layer) != JPH::BroadPhaseLayer::Type(Kind::trigger); }
    bool ShouldCollide(JPH::ObjectLayer layer) const override { return layers >> gameLayer(layer) & 1; }
    bool ShouldCollide(const JPH::BodyID& body) const override;
    bool ShouldCollideLocked(const JPH::Body&) const override { return true; }
};

struct Access {
    static WorldData& data(World& world) { return *world.data; }
    static const WorldData& data(const World& world) { return *world.data; }
    static bool load(World& world, const Save& save, const std::function<Shape(std::uint64_t, Body)>& shape);
};
} // namespace engine::physics::detail
