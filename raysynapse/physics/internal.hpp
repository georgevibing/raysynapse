#pragma once
// Shared declarations of the module that use Jolt types. Not included by any public header.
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

namespace raysynapse::physics::detail {
inline JPH::Vec3 to(glm::vec3 v) { return {v.x, v.y, v.z}; }
inline glm::vec3 to(JPH::Vec3 v) { return {v.GetX(), v.GetY(), v.GetZ()}; }
inline JPH::Quat to(glm::quat q) { return {q.x, q.y, q.z, q.w}; }
inline glm::quat to(JPH::Quat q) { return {q.GetW(), q.GetX(), q.GetY(), q.GetZ()}; }
inline bool finite(float v) { return std::isfinite(v); }
inline bool finite(glm::vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
inline bool finite(glm::quat q) { return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w); }
[[noreturn]] void refuse(const std::string& why); // std::invalid_argument
std::string number(float value);
// Returns the normalized rotation, or nothing when it is not finite or has no length.
std::optional<glm::quat> unit(glm::quat turn);
glm::vec3 unit(glm::vec3 way, const char* what); // Throws for a vector without a direction.

// Material of a shape. `none` selects the material of the body.
class Stuff final : public JPH::PhysicsMaterial {
  public:
    static constexpr std::uint32_t none = UINT32_MAX;
    explicit Stuff(std::uint32_t id) : id(id) {}
    const std::uint32_t id;
};
void prepare(); // Initializes Jolt once.

struct ShapeAccess {
    static const JPH::Shape* get(const Shape& shape) { return static_cast<const JPH::Shape*>(shape.held.get()); }
    static Shape make(const JPH::ShapeSettings::ShapeResult& result, const char* what);
    static Shape hold(const JPH::Shape* shape);
};

// A Jolt object layer packs the game's layer in bits 0 to 4 and the kind from bit 5.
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
    bool driven = false, listed = false; // drive() has a goal; the slot is in WorldData::driven.
    bool held = false; // Owned by a character.
    Id layer{}, material{};
    std::uint32_t group = 0;
    std::uint32_t partners = 0; // Number of entries in WorldData::apart with this slot.
    std::uint64_t tag = 0;
    float inertia = 1;
    Shape shape;
    Pose before{}, now{};
    Pose goal{};             // Target of drive().
    glm::vec3 belt{0};
    JPH::Body* body = nullptr;
};
struct Tie {
    std::uint32_t version = 0;
    enum class Type : std::uint8_t { weld, pin, hinge, slider, rope, limb } type = Type::weld;
    Body a, b;
    JointSettings settings;
    JPH::Ref<JPH::TwoBodyConstraintSettings> how; // Relative to the centres of mass of both bodies. Kept to create the constraint again.
    JPH::Ref<JPH::TwoBodyConstraint> constraint;
};
// Base of characters, vehicles, ragdolls and water, which take part in every step. An actor and its world can be
// destroyed in either order.
struct Actor {
    virtual ~Actor() = default;
    virtual void open() {}        // At the start of an update.
    virtual void act(float) {}    // Before the simulation step.
    virtual void resist(float) {} // After act() of every actor, when all applied forces are known.
    virtual void after(float) {}  // After the simulation step.
    virtual void leave() = 0;     // The world is being destroyed.
    virtual void lose() {}        // Before bodies with Slot::leaving are removed.
    virtual void shift(glm::vec3) {} // All positions change by this offset.
    [[nodiscard]] virtual JPH::Constraint* tie() const { return nullptr; } // The constraint that the actor added to the world.
    virtual void save(JPH::StateRecorder&) const {}
    virtual void load(JPH::StateRecorder&) {}
    std::uint32_t order = 0;      // Order of creation.
};

struct Seat { // Identity of a body.
    std::uint32_t slot, version;
    std::uint8_t sequence; // Jolt's sequence number, which distinguishes bodies in the same slot.
};
struct Roster;

struct Raw { // A contact event, recorded by the threads of a step.
    std::uint32_t a, b, subA, subB; // Jolt's body and sub-shape IDs.
    enum class Type : std::uint8_t { added, hit, removed } type;
    std::uint32_t materialA, materialB;
    glm::vec3 at, normal;
    float speed, slide, impulse;
};
struct Pair {
    std::uint32_t a, b;
    auto operator<=>(const Pair&) const = default;
};
struct Touch { // A pair of bodies in contact.
    Pair pair;
    std::uint32_t count; // Number of sub-shape contacts. 0 while both bodies sleep: Jolt drops those contacts, but the pair is still reported as touching.
};

struct WorldData final : JPH::ContactListener, JPH::BroadPhaseLayerInterface, JPH::ObjectVsBroadPhaseLayerFilter, JPH::ObjectLayerPairFilter {
    Settings settings;
    std::uint32_t owner = 0;
    std::uint32_t ignores[32]{}; // Bit mask of ignored layers for each layer. Symmetric.
    struct Surface {
        float friction = .6f, bounce = 0, density = 1000;
    };
    std::vector<Surface> surfaces; // Indexed by material ID.
    JPH::PhysicsSystem system;
    std::unique_ptr<JPH::TempAllocator> scratch;
    std::atomic<std::uint32_t> urgent{0}; // Number of threads with raised priority. Written by the worker threads, so it is declared before `jobs`.
    std::unique_ptr<JPH::JobSystem> jobs;
    JPH::Ref<JPH::GroupFilter> groups;
    std::vector<Slot> slots;
    std::vector<Tie> ties;
    std::vector<std::uint32_t> freeTies;
    std::vector<Pair> apart; // Slots that do not collide because of a joint or World::ignore. Sorted, one entry for each reason.
    std::uint32_t versions = 0;
    std::uint32_t used = 0;               // Slots used so far. Slots are assigned here because Jolt's own numbering cannot be restored from a save.
    std::vector<std::uint32_t> freeSlots; // Free slots below `used`, taken from the back.
    std::vector<std::uint8_t> sequences;
    std::shared_ptr<const Roster> made;     // Cache for save(), reset when a body or a joint changes.
    std::vector<Actor*> actors;
    struct Load { // Inverse mass and inertia of a body, to restore after the step.
        std::uint32_t slot;
        float mass;
        JPH::Vec3 inertia;
    };
    std::vector<Load> loads; // Bodies to which water adds mass for this step, in the order of the changes.
    std::uint32_t actorsMade = 0;

    glm::vec3 origin{0}; // Sum of all shifts.
    double behind = 0;  // Simulation time not covered by a step yet, s.
    float blend = 1;    // Interpolation factor between the last two steps.
    std::uint64_t stepCount = 0;
    unsigned planned = 1; // Steps left in the current update.
    std::vector<std::uint32_t> tracked, pending; // Bodies in motion, and bodies that moved() has to report.
    std::vector<std::uint32_t> driven, put, reshaped; // Slots changed by drive(), place() and shape() since the last step.
    JPH::BodyIDVector active;
    std::vector<Moved> moved;
    std::vector<Contact> contacts;
    std::vector<Visit> visits;
    std::vector<Joint> broken;
    std::vector<Touch> touches; // Sorted by pair.
    bool resting = false;       // At least one entry has count 0.
    std::uint32_t stepsNow = 0, stepsLast = 0;
    float milliseconds = 0;
    std::vector<Contact> laterContacts; // Events of bodies removed between two updates.
    std::vector<Visit> laterVisits;
    bool updating = false; // True during World::update.
    std::vector<std::string> problemList;

    std::mutex rawGuard;
    std::vector<Raw> raw;
    bool watching = false;
    struct Dot {
        glm::vec3 at, normal;
    };
    std::vector<Dot> dots;
    // Queries since the last draw(), recorded from any thread. The oldest entries are dropped first.
    struct Question {
        glm::vec3 from{0}, way{0};
        glm::quat turn{1, 0, 0, 0};
        Shape shape{}; // Empty for a ray.
        std::vector<Dot> found{};
        bool overlap = false;
    };
    static constexpr std::size_t mostQuestions = 512;
    std::atomic<bool> asking = false;
    mutable std::mutex questionGuard;
    mutable std::vector<Question> questions;
    void note(Question question) const;

    // Shared by queries, exclusive for changes.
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
    void reshape(Slot& slot, const Shape& shape, float mass = 0); // Mass 0 keeps the current mass.
    void dress(Slot& slot, const Shape& shape); // Changes the shape without the mass properties.
    [[nodiscard]] Slot* change(Body body, bool good, const char* what);
    void open();  // Starts an update.
    void list(); // Fills `moved`.
    void close(); // Ends an update.
    std::uint32_t create(const Shape& shape, const BodySettings& settings, const Seat* seat = nullptr); // Does not add the body to the simulation yet.
    std::shared_ptr<const Roster> makeUp();
    [[nodiscard]] std::vector<std::byte> moves() const;
    bool load(const Save::Data& save, const std::function<Shape(std::uint64_t, Body)>& shape);
    std::vector<Body> add(std::span<const New> bodies);
    Body add(const Shape& shape, const BodySettings& body) { return add(std::array{New{shape, body}})[0]; }
    void removeBodies(std::span<const std::uint32_t> slots);
    void removeBody(std::uint32_t slot) { removeBodies(std::span(&slot, 1)); }
    void removeTie(std::uint32_t tie);
    static void moveTie(Tie& tie, const JPH::BodyID& body, JPH::Vec3 by); // Adjusts the joint after the centre of mass of `body` moved by `by`.
    struct Effort { // Impulses of the last step, N s and N m s.
        float push = 0, turn = 0;
    };
    [[nodiscard]] static Effort effort(const Tie& tie);
    [[nodiscard]] bool snapped(const Tie& tie) const;
    Joint addTie(Tie tie);
    void wakeTie(const Tie& tie);
    [[nodiscard]] bool joined(std::uint32_t a, std::uint32_t b) const; // Slots.
    void part(std::uint32_t a, std::uint32_t b, bool apart); // Adds or removes one reason not to collide.
    void sortGroup(std::uint32_t slot);
    void step();
    void keep(Slot& slot);
    void sortTouches();
    void enter(Actor* actor);
    void leave(Actor* actor);

    // Jolt callbacks, called from the threads of a step.
    void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold, JPH::ContactSettings& settings) override;
    void OnContactPersisted(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold, JPH::ContactSettings& settings) override;
    void OnContactRemoved(const JPH::SubShapeIDPair& pair) override;
    void meet(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold, JPH::ContactSettings& settings, Raw* raw);
    JPH::uint GetNumBroadPhaseLayers() const override { return JPH::uint(Kind::count); }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override { return JPH::BroadPhaseLayer(JPH::BroadPhaseLayer::Type(kindOf(layer))); }
    bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer other) const override;
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override;
};

// Applies a Filter to Jolt queries.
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
} // namespace raysynapse::physics::detail
