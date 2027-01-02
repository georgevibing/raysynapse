#pragma once
// Rigid bodies with collision, joints and queries. The result is the same on Windows and in the browser.
//
//     raysynapse::physics::World world;
//     world.add(box({40, 1, 40}), {.at = {0, -.5f, 0}, .motion = Motion::still});
//     const auto crate = world.add(box({1, 1, 1}), {.at = {0, 5, 0}, .mass = 20});
//
//     world.update(seconds);                        // Once a frame.
//     draw(world.where(crate).matrix());
//
// The world advances in steps of a fixed length, independent of the frame rate. where() interpolates between two steps.
// Units are metres, kilograms, seconds and radians. Y is up.
//
// Invalid settings throw where they are given, with a message that says what to change. Calls during the game do not
// throw: a call with the handle of a removed body returns false and has no effect. Changes have to come from one
// thread. Queries (ray, sweep, overlap) can run on any thread at any time.

#include "shapes.hpp"

#include <concepts>
#include <cstddef>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace raysynapse::render {
class DebugLines;
class DebugDraw;
enum class DebugDepth : std::uint8_t;
}

namespace raysynapse::physics {
struct Material {
    Id id{};
    std::string name{};     // For files and tools.
    float friction = .6f;   // Coulomb coefficient. A contact uses the geometric mean of both.
    float bounce = 0;       // Restitution, 0 to 1. A contact uses the larger of the two.
    float density = 1000;   // Kilograms per cubic metre. Wood has about 600, water 1000, steel 7800.
};
// Collision layers. Two layers do not collide when either one ignores the other.
struct Layer {
    Id id{}; // Up to 31.
    std::string name{};
    std::vector<Id> ignores{};
};
struct Settings {
    glm::vec3 gravity{0, -9.81f, 0};
    float tick = 1.f / 60;   // Length of a step, s.
    unsigned mostSteps = 4;  // Maximum per update. Time beyond it is dropped, so the simulation slows down when steps cost more than they cover.
    std::vector<Material> materials{};
    std::vector<Layer> layers{};
    std::uint32_t bodies = 16384;     // Capacity. A smaller value uses less memory.
    std::uint32_t contacts = 0;       // Capacity for touching pairs, about 1.3 KB each. 0 is four for each body, at most 32768, which takes 43 MB.
    int threads = -1;                 // Worker threads besides the calling thread. -1 chooses by the number of cores. Browser builds without threads use none.
    bool urgent = false;              // Windows: raises the priority of the worker threads, and of the calling thread during a step.
    int solver = 10, correct = 2;     // Velocity and position iterations. Tall stacks and long chains need more.
    float hitSpeed = 1;      // Approach speed at which a pair that already touches reports Contact::Type::hit, m/s.
    // Typical size of the moving bodies, m, from 0.01 to 100. Sets the length tolerances of the contacts: at 1 two bodies
    // may overlap by 5 mm. Use about 0.02 for dice and coins.
    float scale = 1;
};
class Full : public std::length_error {
  public:
    using std::length_error::length_error;
};

// Handle of a body in one world. It stays invalid after the body was removed.
struct Body {
    std::uint32_t slot = UINT32_MAX, version = 0, owner = 0;
    bool operator==(const Body&) const = default;
    [[nodiscard]] explicit operator bool() const noexcept { return version != 0; }
};
enum class Motion : std::uint8_t {
    still,  // Never moves: walls, ground.
    moving, // Falls and is pushed.
    driven, // Kinematic: follows drive() and pushes moving bodies.
};
struct BodySettings {
    glm::vec3 at{0};
    glm::quat turn{1, 0, 0, 0};
    Motion motion = Motion::moving;
    Id layer{};
    Id material{};
    float mass = 0;          // Kilograms. 0 derives it from the volume and the density of the material.
    float inertia = 1;       // Factor on the moment of inertia. Values above 1 stabilize thin bodies in chains.
    glm::vec3 velocity{0};   // Metres a second.
    glm::vec3 spin{0};       // Radians a second around each axis. At most a quarter turn per step, 94 rad/s at 60 Hz, because collisions are tested for smaller rotations only.
    float gravity = 1;       // Factor on the gravity of the world.
    float drag = .05f, spinDrag = .05f; // Damping rate of the velocity, 1/s.
    bool trigger = false;    // Has no collision response. Overlaps are reported by visits().
    bool sweep = true;       // Continuous collision detection: the whole motion of a step is tested, so fast bodies do not tunnel through walls.
    bool canSleep = true;    // Bodies at rest are not simulated until something wakes them.
    bool asleep = false;     // Starts asleep.
    glm::bvec3 moves{true}, turns{true}; // Free axes of translation and rotation, in world space.
    glm::vec3 belt{0};       // Surface velocity for conveyor belts, in the space of the body, m/s.
    std::uint32_t group = 0; // Bodies with the same group do not collide. 0 is no group.
    std::uint64_t tag = 0;   // User data.
};

// One entry of add() for several bodies.
struct New {
    Shape shape{};
    BodySettings body{};
};

// A pair of bodies that began to touch, hit again while touching, or separated since the last update.
struct Contact {
    enum class Type : std::uint8_t {
        began,
        hit,   // Approach speed above Settings::hitSpeed while already touching.
        ended,
    };
    Type type = Type::began;
    Body a{}, b{};
    std::uint64_t tagA = 0, tagB = 0;
    // The members below are set for `began` and `hit`.
    Id materialA{}, materialB{};
    glm::vec3 at{0}, normal{0, 1, 0}; // Position, and the normal from a to b.
    float speed = 0;   // Approach speed along the normal, m/s.
    float slide = 0;   // Relative speed along the surface, m/s.
    float impulse = 0; // Estimated contact impulse, N s.
};
// A body that entered or left a trigger since the last update.
struct Visit {
    Body trigger{}, body{};
    std::uint64_t triggerTag = 0, bodyTag = 0;
    bool entered = true;
};
// A body that moved since the last update, with its current pose.
struct Moved {
    Body body{};
    std::uint64_t tag = 0;
    Pose pose{};
    bool placed = false; // Moved by place() or World::shift. Do not interpolate or derive motion vectors across it.
};

// Restricts a query. The default accepts all layers.
struct Layers {
    std::uint32_t bits = UINT32_MAX;
    constexpr Layers() = default;
    constexpr Layers(std::initializer_list<Id> only) : bits(0) {
        for (const auto id : only)
            bits |= id.value < 32 ? 1u << id.value : 0;
    }
};
struct Filter {
    Layers layers{};
    Body ignore{};         // Body to leave out, usually the one that asks.
    bool triggers = false; // Include triggers.
};
struct Hit {
    Body body{};
    std::uint64_t tag = 0;
    float distance = 0;       // Distance along the ray, m.
    glm::vec3 at{0}, normal{0, 1, 0}; // Position on the surface, and the normal on the side that the query came from.
    Id material{};
    std::uint32_t part = 0;   // Index of the part of a compound.
};

// ---- Joints ----

struct Joint {
    std::uint32_t slot = UINT32_MAX, version = 0, owner = 0;
    bool operator==(const Joint&) const = default;
    [[nodiscard]] explicit operator bool() const noexcept { return version != 0; }
};
// Spring of a limit or a target. `speed` is the natural frequency in Hz, `damping` the damping ratio. 1 is critically
// damped.
struct Spring {
    float speed = 0; // 0 is rigid.
    float damping = 1;
};
// Positions and directions are in world space at the time of creation.
struct JointSettings {
    float force = 0, torque = 0; // The joint breaks above this force (N) or torque (N m). 0 never breaks.
    bool touch = false;          // Collision between the two bodies stays enabled.
    int rounds = 0;              // Minimum number of solver iterations for the connected bodies. 0 uses Settings::solver.
    std::uint64_t tag = 0;
};
struct Weld {}; // Fixes all six degrees of freedom.
struct Pin {    // Ball joint.
    glm::vec3 at{0};
};
struct Hinge { // Rotation around one axis.
    glm::vec3 at{0}, axis{0, 1, 0};
    float lowest = -10, highest = 10; // Radians relative to the pose at creation. A range beyond half a turn to each side is unlimited.
    Spring spring{};    // Spring of the limits.
    float friction = 0; // Maximum friction torque, N m.
};
struct Slider { // Translation along one axis.
    glm::vec3 axis{0, 1, 0};
    float lowest = -1e6f, highest = 1e6f; // Metres relative to the pose at creation.
    Spring spring{};
    float friction = 0; // Maximum friction force, N.
};
struct Rope { // Limits the distance between two points.
    glm::vec3 a{0}, b{0};
    float shortest = 0, longest = -1; // Metres. -1 is the distance at creation.
    Spring spring{};
};
struct Limb { // Cone and twist limits, for shoulders, hips and necks.
    glm::vec3 at{0}, axis{0, -1, 0}; // The axis points along the bone, from a to b.
    float swing = .8f, twist = .4f;  // Half angles, radians.
    float friction = 0;              // Maximum friction torque, N m.
    // For an elliptic cone, `side` is the direction of the half angle `swing` and `aside` is the half angle across it.
    // `middle` rotates b, in world space, from its orientation at creation to the centre of the range.
    glm::vec3 side{0};
    float aside = -1; // -1 is the same as `swing`.
    glm::quat middle{1, 0, 0, 0};
};

struct Stats {
    std::uint32_t bodies = 0, awake = 0, joints = 0;
    std::uint32_t touching = 0;  // Pairs of bodies in contact.
    std::uint32_t steps = 0;     // Steps of the last update.
    float milliseconds = 0;      // Duration of the last step.
    std::uint32_t threads = 0;   // Worker threads besides the calling thread.
    std::uint32_t urgent = 0;    // Worker threads with raised priority. 0 without Settings::urgent or when the system refuses it.
};
// Options of World::draw().
struct Picture {
    glm::vec3 eye{0};
    float distance = 30;  // Maximum distance from `eye`, m. Limits the number of lines of meshes.
    bool shapes = true, contacts = true, joints = true; // Contacts need watch().
    // The options below need render::DebugDraw.

    // Meaning of the colour of a body.
    enum class Paint : std::uint8_t { state, layer, material };
    Paint paint = Paint::state;
    bool questions = true; // Queries since the last draw(), at most the newest 512. Needs watch().
    bool centres = false;  // Centres of mass with the axes of the body.
    bool speeds = false;   // Velocity arrows, scaled to 0.25 s of motion.
    bool bounds = false;   // Bounding boxes of the broad phase.
    Body chosen{};         // Highlighted in white, with a label.
    float fill = .12f;     // Opacity of the faces, 0 to 1.
    float width = 1.5f;    // Line width, pixels.
    render::DebugDepth depth{}; // How lines behind other geometry are drawn.
    unsigned channel = 0;  // Channel of the DebugDraw.
};

namespace detail {
struct WorldData;
struct Access;
}

// The state of a world at one moment. Cheap to copy. See World::save().
class Save {
  public:
    Save() = default;
    explicit Save(std::span<const std::byte> bytes); // From a file. load() rejects damaged data.
    // For a file. Identical on all platforms. Shapes are not included.
    [[nodiscard]] std::vector<std::byte> bytes() const;
    [[nodiscard]] explicit operator bool() const noexcept { return data != nullptr; }

  private:
    struct Data;
    std::shared_ptr<const Data> data;
    friend class World;
    friend struct detail::Access;
    friend struct detail::WorldData;
};

class World {
  public:
    explicit World(const Settings& settings = {});
    ~World();
    World(World&&) noexcept;
    World& operator=(World&&) noexcept;

    // ---- Bodies ----
    Body add(const Shape& shape, const BodySettings& settings = {});
    bool remove(Body body); // Also removes its joints and wakes the bodies in contact.
    // Adds several bodies at once. Faster than single calls, and it keeps the broad phase balanced. Throws and adds none
    // when one of them is invalid or the capacity is exceeded.
    std::vector<Body> add(std::span<const New> bodies);
    unsigned remove(std::span<const Body> bodies);
    [[nodiscard]] bool alive(Body body) const;
    [[nodiscard]] std::uint64_t tag(Body body) const;
    [[nodiscard]] Shape shape(Body body) const;
    [[nodiscard]] Motion motion(Body body) const;
    [[nodiscard]] float mass(Body body) const; // 0 for a body that is not Motion::moving.

    // Interpolated between the last two steps, for drawing. exact() is the pose of the last step.
    [[nodiscard]] Pose where(Body body) const;
    [[nodiscard]] Pose exact(Body body) const;
    [[nodiscard]] glm::vec3 velocity(Body body) const;
    [[nodiscard]] glm::vec3 velocityAt(Body body, glm::vec3 at) const; // Velocity of a point of the body, given in world space.
    [[nodiscard]] glm::vec3 spin(Body body) const;
    [[nodiscard]] glm::vec3 centre(Body body) const; // Centre of mass in world space.
    [[nodiscard]] bool awake(Body body) const;

    bool place(Body body, const Pose& pose);  // Sets the pose without collision tests on the way.
    bool drive(Body body, const Pose& pose);  // Moves a driven body to the pose over the steps of the next update. Bodies on top of it are carried along.
    bool velocity(Body body, glm::vec3 value);
    bool spin(Body body, glm::vec3 value);
    bool push(Body body, glm::vec3 impulse);  // Impulse in N s, applied immediately.
    bool push(Body body, glm::vec3 impulse, glm::vec3 at);
    bool force(Body body, glm::vec3 newtons); // Applied during the next step only. Call it before each step for a continuous force.
    bool force(Body body, glm::vec3 newtons, glm::vec3 at);
    bool torque(Body body, glm::vec3 newtonMetres);
    bool gravity(Body body, float factor);
    bool layer(Body body, Id layer);
    bool material(Body body, Id material);
    bool motion(Body body, Motion motion);
    bool shape(Body body, const Shape& shape);
    bool belt(Body body, glm::vec3 velocity);
    bool wake(Body body);
    bool sleep(Body body);
    void wake(glm::vec3 minimum, glm::vec3 maximum); // All bodies that overlap this box.
    // Applies a radial impulse within `radius`. `impulse` is in N s per square metre of projected area at the centre
    // and falls off linearly to 0. Returns the number of bodies affected.
    unsigned blast(glm::vec3 at, float radius, float impulse, const Filter& filter = {});

    void gravity(glm::vec3 value);
    [[nodiscard]] glm::vec3 gravity() const;
    // Moves the origin: adds `by` to all positions, without contacts, wakeups or velocities. Use it in large worlds to
    // keep the player near 0, where floats are precise. Whole metres avoid rounding. Positions outside of the world,
    // such as cameras and lights, have to be shifted by the caller.
    void shift(glm::vec3 by);
    [[nodiscard]] glm::vec3 origin() const; // The sum of all shifts.

    // ---- Time ----
    // Call once per frame. Runs as many steps as fit into the time and keeps the remainder. `each` is called before
    // every step with its length, for what acts per step: forces, characters, input::Actions::step.
    unsigned update(float seconds) {
        return update(seconds, [](float) {});
    }
    template <std::invocable<float> Each> unsigned update(float seconds, Each&& each) {
        const unsigned count = begin(seconds);
        for (unsigned i = 0; i < count; ++i) {
            each(tick());
            step();
        }
        finish();
        return count;
    }
    void step(); // Runs one step, for a caller with its own clock. where() equals exact() afterwards.
    [[nodiscard]] float tick() const;
    [[nodiscard]] std::uint64_t steps() const; // Number of steps since the creation of the world.

    // ---- Save and load ----
    // Call between two updates. After a load the simulation continues exactly as after the save, given the same calls.
    [[nodiscard]] Save save() const;
    // Restores bodies and joints with their old handles and removes those created since. Characters, vehicles and
    // ragdolls are owned by the caller: destroyed ones are not restored, and characters created since the save have to
    // be destroyed first. A save from a file has no shapes; `shape` returns the shape for the tag of a body that this
    // world does not have. Afterwards moved() contains all bodies. Returns false for damaged data, a missing shape or a
    // character created since. The world is then unchanged and problems() has the reason.
    bool load(const Save& save, const std::function<Shape(std::uint64_t tag)>& shape = {});
    [[nodiscard]] std::vector<Body> bodies() const; // All bodies. Use the tags to identify them after a load.
    // Converts a handle whose slot and version come from a file into a handle of this world.
    [[nodiscard]] Body mine(Body body) const;
    [[nodiscard]] Joint mine(Joint joint) const;

    // ---- Events since the last update ----
    [[nodiscard]] std::span<const Moved> moved() const;
    [[nodiscard]] std::span<const Contact> contacts() const;
    [[nodiscard]] std::span<const Visit> visits() const;
    [[nodiscard]] std::span<const Joint> broken() const;
    [[nodiscard]] std::vector<Body> inside(Body trigger) const;  // Bodies in the trigger now.
    [[nodiscard]] std::vector<Body> touching(Body body) const;   // Bodies in contact now.

    // ---- Queries, from any thread ----
    // The nearest hit. `way` is the direction multiplied by the length of the ray.
    [[nodiscard]] std::optional<Hit> ray(glm::vec3 from, glm::vec3 way, const Filter& filter = {}) const;
    [[nodiscard]] std::vector<Hit> through(glm::vec3 from, glm::vec3 way, const Filter& filter = {}) const; // The nearest hit of each body, sorted by distance.
    // The same with a shape instead of a ray.
    [[nodiscard]] std::optional<Hit> sweep(const Shape& shape, const Pose& from, glm::vec3 way, const Filter& filter = {}) const;
    [[nodiscard]] std::vector<Body> overlap(const Shape& shape, const Pose& pose, const Filter& filter = {}) const;

    // ---- Joints ----
    // An empty `b` attaches `a` to the world.
    Joint join(Body a, Body b, const Weld& joint, const JointSettings& settings = {});
    Joint join(Body a, Body b, const Pin& joint, const JointSettings& settings = {});
    Joint join(Body a, Body b, const Hinge& joint, const JointSettings& settings = {});
    Joint join(Body a, Body b, const Slider& joint, const JointSettings& settings = {});
    Joint join(Body a, Body b, const Rope& joint, const JointSettings& settings = {});
    Joint join(Body a, Body b, const Limb& joint, const JointSettings& settings = {});
    bool remove(Joint joint);
    [[nodiscard]] bool alive(Joint joint) const;
    // Disables or enables collision between two bodies. Calls are counted: each `true` needs a `false`. Bodies
    // connected by a joint ignore each other already.
    bool ignore(Body a, Body b, bool on = true);
    [[nodiscard]] std::uint64_t tag(Joint joint) const;
    // Angle of a hinge (radians) or position of a slider (metres), relative to its creation.
    [[nodiscard]] float value(Joint joint) const;
    // Drives a hinge or a slider at this speed, limited to the torque or force `most`. 0 turns the motor off.
    bool motor(Joint joint, float speed, float most);
    // Drives the joint to a value with a spring.
    bool aim(Joint joint, float value, float most, Spring spring = {2, 1});
    // Drives a limb to the orientation inverse(turn of a) * turn of b. A `most` of 0 turns the motor off.
    bool aim(Joint joint, glm::quat turn, float most, Spring spring = {4, 1});

    // ---- Debug drawing ----
    // Colours of Paint::state: still is grey, moving yellow, asleep blue, driven purple, trigger green.
    void draw(render::DebugDraw& draws, const Picture& picture = {}) const;
    void draw(render::DebugLines& lines, const Picture& picture = {}) const;
    void watch(bool contacts, bool questions = false); // Records contacts and queries for draw(). Off by default.
    [[nodiscard]] Stats stats() const;
    [[nodiscard]] std::span<const std::string> problems() const; // Each message is listed once.
    [[nodiscard]] const Settings& settings() const;
    [[nodiscard]] std::optional<Id> material(std::string_view name) const;
    [[nodiscard]] std::optional<Id> layer(std::string_view name) const;

  private:
    std::unique_ptr<detail::WorldData> data;
    unsigned begin(float seconds);
    void finish();
    friend struct detail::Access;
};
} // namespace raysynapse::physics
