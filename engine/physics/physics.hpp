#pragma once
// Bodies that fall, roll, stack and hit each other, on Windows and in the browser with the same result.
//
//     engine::physics::World world;
//     world.add(box({40, 1, 40}), {.at = {0, -.5f, 0}, .motion = Motion::still});
//     const auto crate = world.add(box({1, 1, 1}), {.at = {0, 5, 0}, .mass = 20});
//
//     world.update(seconds);                        // Once a frame.
//     draw(world.where(crate).matrix());
//
// The world moves in steps of one length, whatever the frame rate is, and where() gives a smooth place in between.
// Units are metres, kilograms, seconds and radians. Y is up.
//
// Wrong settings throw where they are given and say what to change. Nothing throws while the game plays: a call with a
// body that is gone returns false and does nothing. Call everything from one thread. Questions about the world (ray,
// sweep, overlap) can come from any thread at any time.

#include "shapes.hpp"

#include <concepts>
#include <cstddef>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace engine::render {
class DebugLines;
class DebugDraw;
enum class DebugDepth : std::uint8_t;
}

namespace engine::physics {
struct Material {
    Id id{};
    std::string name{};     // For files and tools.
    float friction = .6f;   // 0 is ice, 1 is rubber. Two materials meet at the root of their product.
    float bounce = 0;       // From 0 to 1. The larger of the two counts.
    float density = 1000;   // Kilograms in a cubic metre. Water has 1000, wood 600 and steel 7800.
};
// What touches what. Two layers pass through each other when either one ignores the other.
struct Layer {
    Id id{}; // Up to 31.
    std::string name{};
    std::vector<Id> ignores{};
};
struct Settings {
    glm::vec3 gravity{0, -9.81f, 0};
    float tick = 1.f / 60;   // Seconds of one step.
    unsigned mostSteps = 4;  // In one update. A computer that is too slow plays slower instead of stopping for good.
    std::vector<Material> materials{};
    std::vector<Layer> layers{};
    std::uint32_t bodies = 16384;     // The most at once. Smaller games save memory with less.
    std::uint32_t contacts = 0;       // The most pairs that touch at once, or 0 for four for each body, up to 16384.
    int threads = -1;                 // Beside the caller. -1 is what suits the computer. A page has none by default.
    bool urgent = false;              // Windows runs a step before other programs: those threads, and the caller until it is done.
    int solver = 10, correct = 2;     // Rounds for speeds and for places. More of them for taller stacks and longer chains.
};
class Full : public std::length_error {
  public:
    using std::length_error::length_error;
};

// A body in one world. It stays invalid after the body was removed.
struct Body {
    std::uint32_t slot = UINT32_MAX, version = 0, owner = 0;
    bool operator==(const Body&) const = default;
    [[nodiscard]] explicit operator bool() const noexcept { return version != 0; }
};
enum class Motion : std::uint8_t {
    still,  // Never moves: walls, ground.
    moving, // Falls and is pushed.
    driven, // Goes where the game says with drive() and pushes what is in the way: lifts, doors.
};
struct BodySettings {
    glm::vec3 at{0};
    glm::quat turn{1, 0, 0, 0};
    Motion motion = Motion::moving;
    Id layer{};
    Id material{};
    float mass = 0;          // Kilograms. 0 takes the volume and the density of the material.
    float inertia = 1;       // Factor. With more of it, thin parts of a chain turn less wildly.
    glm::vec3 velocity{0};   // Metres a second.
    glm::vec3 spin{0};       // Radians a second around each axis.
    float gravity = 1;       // Factor. 0 floats.
    float drag = .05f, spinDrag = .05f; // The part of the speed that is lost in a second.
    bool trigger = false;    // Stops nothing and tells who is inside. See visits().
    bool sweep = true;       // Tests its whole way in each step, so no speed takes it through a wall.
    bool canSleep = true;    // Costs nothing while it rests.
    bool asleep = false;     // Rests until something touches it. For piles that are placed with care.
    glm::bvec3 moves{true}, turns{true}; // Along and around each axis of the world.
    glm::vec3 belt{0};       // The speed of its surface, for conveyor belts.
    std::uint32_t group = 0; // Bodies of the same group pass through each other. 0 is no group.
    std::uint64_t tag = 0;   // Yours.
};

// For add() with many at once.
struct New {
    Shape shape{};
    BodySettings body{};
};

// Two bodies began to touch, hit again while they touched, or came apart, since the last update.
struct Contact {
    enum class Type : std::uint8_t {
        began,
        hit,   // Faster than 1 metre a second: the other edge of a crate that lands.
        ended,
    };
    Type type = Type::began;
    Body a{}, b{};
    std::uint64_t tagA = 0, tagB = 0;
    // The rest is for `began` and `hit`.
    Id materialA{}, materialB{};
    glm::vec3 at{0}, normal{0, 1, 0}; // Where, and the way from a to b.
    float speed = 0;   // How fast they came together, in metres a second.
    float slide = 0;   // How fast one moved along the other.
    float impulse = 0; // How hard, in newton seconds: 10 kg that stop from 3 m/s make 30.
};
// Somebody went into a trigger or left it, since the last update.
struct Visit {
    Body trigger{}, body{};
    std::uint64_t triggerTag = 0, bodyTag = 0;
    bool entered = true;
};
// A body that moved since the last update, where it is now.
struct Moved {
    Body body{};
    std::uint64_t tag = 0;
    Pose pose{};
    bool placed = false; // place() put it there, so nothing should blur or slide on the way.
};

// Which layers a question asks. All of them by default.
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
    Body ignore{};         // The one who asks.
    bool triggers = false; // Triggers count too.
};
struct Hit {
    Body body{};
    std::uint64_t tag = 0;
    float distance = 0;       // Along the way.
    glm::vec3 at{0}, normal{0, 1, 0}; // On the surface, facing the one who asks.
    Id material{};
    std::uint32_t part = 0;   // Of a compound, in the order of its list.
};

// ---- Joints ----

struct Joint {
    std::uint32_t slot = UINT32_MAX, version = 0, owner = 0;
    bool operator==(const Joint&) const = default;
    [[nodiscard]] explicit operator bool() const noexcept { return version != 0; }
};
// A soft limit or a soft goal. `speed` is how often it swings in a second, `damping` 1 stops without a swing.
struct Spring {
    float speed = 0; // 0 is stiff.
    float damping = 1;
};
// Places and directions are in the world, at the moment when the joint is made.
struct JointSettings {
    float force = 0, torque = 0; // Breaks above so many newtons or newton metres. 0 never breaks.
    bool touch = false;          // The two bodies also hit each other.
    int rounds = 0;              // Settings::solver for all that hangs together with it, when that is more. For long chains.
    std::uint64_t tag = 0;
};
struct Weld {}; // Stiff.
struct Pin {    // Turns freely around a point.
    glm::vec3 at{0};
};
struct Hinge { // A door, a wheel, a lever.
    glm::vec3 at{0}, axis{0, 1, 0};
    float lowest = -10, highest = 10; // Radians from where it is now. More than half a turn is no limit.
    Spring spring{};    // At the limits.
    float friction = 0; // Newton metres.
};
struct Slider { // A drawer, a lift, a piston.
    glm::vec3 axis{0, 1, 0};
    float lowest = -1e6f, highest = 1e6f; // Metres from where it is now.
    Spring spring{};
    float friction = 0; // Newtons.
};
struct Rope { // Holds two points at a distance.
    glm::vec3 a{0}, b{0};
    float shortest = 0, longest = -1; // Metres. -1 is as long as it is now.
    Spring spring{};
};
struct Limb { // A shoulder, a neck: swings in a cone and twists along the bone.
    glm::vec3 at{0}, axis{0, -1, 0}; // The axis runs along the bone, from a to b.
    float swing = .8f, twist = .4f;  // Radians to each side.
    float friction = 0;              // Newton metres.
    // For a knee, which swings far to one side and hardly across: `side` is the way in which `swing` goes, `aside` is
    // the angle across, and `middle` turns b from where it is now to the middle of its range, in the world.
    glm::vec3 side{0};
    float aside = -1; // The same as `swing`.
    glm::quat middle{1, 0, 0, 0};
};

struct Stats {
    std::uint32_t bodies = 0, awake = 0, joints = 0;
    std::uint32_t touching = 0;  // Pairs of bodies.
    std::uint32_t steps = 0;     // In the last update.
    float milliseconds = 0;      // Of the last step.
    std::uint32_t threads = 0;   // Beside the caller.
    std::uint32_t urgent = 0;    // Of them, how many go before other programs. 0 without Settings::urgent, and where the system does not allow it.
};
// What draw() shows, near the eye.
struct Picture {
    glm::vec3 eye{0};
    float distance = 30;  // From the eye. Meshes have many lines.
    bool shapes = true, contacts = true, joints = true; // Contacts need watch().
    // The rest is for render::DebugDraw.

    // What the colour of a body says.
    enum class Paint : std::uint8_t { state, layer, material };
    Paint paint = Paint::state;
    bool questions = true; // What ray(), through(), sweep() and overlap() asked since the last draw(), up to 512. Needs watch().
    bool centres = false;  // Of the mass, with the three axes.
    bool speeds = false;   // An arrow as far as a body goes in a quarter of a second.
    bool bounds = false;   // The box that Jolt keeps around each body to find it fast.
    Body chosen{};         // In white, with what it is and what it does in words.
    float fill = .12f;     // How solid the faces are, 0 to 1.
    float width = 1.5f;    // Of the lines, in pixels.
    render::DebugDepth depth{}; // Dimmed behind walls.
    unsigned channel = 0;  // Of the DebugDraw.
};

namespace detail {
struct WorldData;
struct Access;
}

// All that moves in a world and how, at one moment. Cheap to copy. See World::save().
class Save {
  public:
    Save() = default;
    explicit Save(std::span<const std::byte> bytes); // From a file. load() refuses a damaged one.
    // For a file. The same bytes on Windows and in the browser. Shapes are not in them.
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
    bool remove(Body body); // With its joints. What lay on it wakes up.
    // Many at once, for a part of a level. Faster than one by one, and questions stay fast afterwards. When one is wrong
    // or there is no room, none is added.
    std::vector<Body> add(std::span<const New> bodies);
    unsigned remove(std::span<const Body> bodies);
    [[nodiscard]] bool alive(Body body) const;
    [[nodiscard]] std::uint64_t tag(Body body) const;
    [[nodiscard]] Shape shape(Body body) const;
    [[nodiscard]] Motion motion(Body body) const;
    [[nodiscard]] float mass(Body body) const; // 0 for a body that does not fall.

    // Where to draw it, between the last two steps. The one in exact() is that of the last step.
    [[nodiscard]] Pose where(Body body) const;
    [[nodiscard]] Pose exact(Body body) const;
    [[nodiscard]] glm::vec3 velocity(Body body) const;
    [[nodiscard]] glm::vec3 velocityAt(Body body, glm::vec3 at) const; // Of a point of it, given in the world.
    [[nodiscard]] glm::vec3 spin(Body body) const;
    [[nodiscard]] glm::vec3 centre(Body body) const; // Of its mass, in the world.
    [[nodiscard]] bool awake(Body body) const;

    bool place(Body body, const Pose& pose);  // Puts it there at once. It hits nothing on the way.
    bool drive(Body body, const Pose& pose);  // Moves a driven body there within the next step and carries who stands on it.
    bool velocity(Body body, glm::vec3 value);
    bool spin(Body body, glm::vec3 value);
    bool push(Body body, glm::vec3 impulse);  // Newton seconds, at once: a kick, an explosion.
    bool push(Body body, glm::vec3 impulse, glm::vec3 at);
    bool force(Body body, glm::vec3 newtons); // During the next step. Call it before each one: wind, a rocket.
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
    void wake(glm::vec3 minimum, glm::vec3 maximum); // All in this box.
    // Pushes everything within `radius` away. In the middle it gives `impulse` newton seconds to each square metre that
    // faces it, so a pebble does not fly faster than a crate for being small. Returns how many bodies it moved.
    unsigned blast(glm::vec3 at, float radius, float impulse, const Filter& filter = {});

    void gravity(glm::vec3 value);
    [[nodiscard]] glm::vec3 gravity() const;
    // Moves everything there is by so much, at once and without a trace: nothing wakes up, hits or lets go. Places get
    // less exact with the distance from 0, so a very large world calls this now and then to have the player near it. Whole
    // metres stay exact. Your camera, lamps and other places have to move by the same.
    void shift(glm::vec3 by);
    [[nodiscard]] glm::vec3 origin() const; // Where 0 of the beginning is now: the sum of all shifts.

    // ---- Time ----
    // Once a frame. Takes as many steps as fit in, and keeps the rest for the next time. `each` is called with the length
    // of the step before every one, for what must act in all of them: forces, a character, input::Actions::step.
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
    void step(); // One step, for a game that counts the time itself. Then where() and exact() are the same.
    [[nodiscard]] float tick() const;
    [[nodiscard]] std::uint64_t steps() const; // Since the world began.

    // ---- Save and go back ----
    // Between two updates. After a load, the world goes on exactly as it did after the save when the game does the same.
    [[nodiscard]] Save save() const;
    // Bodies and joints that were made since go, and those that are gone are back with their old handles. Characters,
    // vehicles and ragdolls belong to the game: one that is gone stays away, and new characters have to go first.
    // A save from a file has no shapes. For a body that this world lacks, `shape` gives the one for its tag.
    // moved() names all bodies then, so that pictures follow at once.
    // False for a damaged save or a missing shape. Then the world stays as it is, and problems() says why.
    bool load(const Save& save, const std::function<Shape(std::uint64_t tag)>& shape = {});
    [[nodiscard]] std::vector<Body> bodies() const; // All of them. After a load, their tags say who is who.
    // A handle that the game wrote into its own file, as slot and version, for this world.
    [[nodiscard]] Body mine(Body body) const;
    [[nodiscard]] Joint mine(Joint joint) const;

    // ---- What happened since the last update ----
    [[nodiscard]] std::span<const Moved> moved() const;
    [[nodiscard]] std::span<const Contact> contacts() const;
    [[nodiscard]] std::span<const Visit> visits() const;
    [[nodiscard]] std::span<const Joint> broken() const;
    [[nodiscard]] std::vector<Body> inside(Body trigger) const;  // Who is in it now.
    [[nodiscard]] std::vector<Body> touching(Body body) const;   // Who touches it now.

    // ---- Questions, from any thread ----
    // The first thing on the way from `from`. The way has the length.
    [[nodiscard]] std::optional<Hit> ray(glm::vec3 from, glm::vec3 way, const Filter& filter = {}) const;
    [[nodiscard]] std::vector<Hit> through(glm::vec3 from, glm::vec3 way, const Filter& filter = {}) const; // All, nearest first.
    // The same with a shape, for thick bullets and to see if something fits.
    [[nodiscard]] std::optional<Hit> sweep(const Shape& shape, const Pose& from, glm::vec3 way, const Filter& filter = {}) const;
    [[nodiscard]] std::vector<Body> overlap(const Shape& shape, const Pose& pose, const Filter& filter = {}) const;

    // ---- Joints ----
    // `b` can be empty. Then `a` hangs on the world. Neither has to move.
    Joint join(Body a, Body b, const Weld& joint, const JointSettings& settings = {});
    Joint join(Body a, Body b, const Pin& joint, const JointSettings& settings = {});
    Joint join(Body a, Body b, const Hinge& joint, const JointSettings& settings = {});
    Joint join(Body a, Body b, const Slider& joint, const JointSettings& settings = {});
    Joint join(Body a, Body b, const Rope& joint, const JointSettings& settings = {});
    Joint join(Body a, Body b, const Limb& joint, const JointSettings& settings = {});
    bool remove(Joint joint);
    [[nodiscard]] bool alive(Joint joint) const;
    // Lets two bodies pass through each other, or no longer: a grenade and the one who throws it. Each `true` needs a
    // `false`. A joint does it by itself.
    bool ignore(Body a, Body b, bool on = true);
    [[nodiscard]] std::uint64_t tag(Joint joint) const;
    // Of a hinge in radians, of a slider in metres, from where it was made.
    [[nodiscard]] float value(Joint joint) const;
    // Turns a hinge or moves a slider with this speed, with at most this torque or force. 0 of it lets go.
    bool motor(Joint joint, float speed, float most);
    // Goes to a value and stays there, as a spring does.
    bool aim(Joint joint, float value, float most, Spring spring = {2, 1});
    // Holds b of a limb in this turn, as a sees it: inverse(turn of a) * turn of b. `most` 0 lets go.
    bool aim(Joint joint, glm::quat turn, float most, Spring spring = {4, 1});

    // ---- Look inside ----
    // Grey bodies stand, yellow ones move, blue ones rest, purple ones are driven and green ones are triggers.
    void draw(render::DebugDraw& draws, const Picture& picture = {}) const;
    void draw(render::DebugLines& lines, const Picture& picture = {}) const;
    void watch(bool contacts, bool questions = false); // Keeps them for draw(). Off by default.
    [[nodiscard]] Stats stats() const;
    [[nodiscard]] std::span<const std::string> problems() const; // Each once.
    [[nodiscard]] const Settings& settings() const;
    [[nodiscard]] std::optional<Id> material(std::string_view name) const;
    [[nodiscard]] std::optional<Id> layer(std::string_view name) const;

  private:
    std::unique_ptr<detail::WorldData> data;
    unsigned begin(float seconds);
    void finish();
    friend struct detail::Access;
};
} // namespace engine::physics
