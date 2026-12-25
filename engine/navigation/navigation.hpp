#pragma once
// Where somebody can walk, and the way there. Give it the triangles of a level and ask.
//
//     engine::navigation::Map map;
//     map.add({.points = level.points, .indices = level.indices});
//     map.finish();                                     // Builds everything now, while the level loads.
//     const auto path = map.path(guard, gate);          // path.corners to walk along, or path.is says why not.
//
// Metres, seconds and radians, with y up. Wrong settings throw std::invalid_argument where they are given. Nothing
// throws while the game plays. Call update() once in every step of the game: new ground, obstacles and paths appear
// there and nowhere else, in the same step on every computer. Questions are safe from several threads at once, but
// not during a call that changes the map.

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace engine::render {
class DebugLines;
}
namespace engine::navigation {
inline constexpr std::size_t kinds = 32; // Of ground: 0 is ordinary ground, and the others are what you make them.
inline constexpr float never = std::numeric_limits<float>::infinity();

// Who walks. The same numbers as engine::physics::Character has, so that nobody is sent where the body cannot go.
struct Body {
    float radius = .3f, height = 1.8f;
    float step = .4f;   // How high it climbs without a jump.
    float slope = .87f; // Radians. Ground that is steeper is no ground.
    float crouched = 0; // Its height when it crouches, for ways under low ceilings. 0 never crouches.
    // How far it jumps, in metres. The map finds every place where that leads somewhere, and tests the whole curve
    // against the level. All of them 0 never jumps.
    float jumpAcross = 0; // Over a gap, from edge to edge.
    float jumpDown = 0;   // From a ledge.
    float jumpUp = 0;     // Onto something, or over it.
};
// A part of the world from above, in x and z. A tile belongs to the part that its middle is in, so parts that touch share none.
// Let the outer parts reach a few metres beyond the world, or the tiles on its edge are in no part.
struct Area {
    glm::vec2 low{-never}, high{never};
};
struct Settings {
    Body body{};
    std::vector<Body> others{}; // Up to 15 more, such as a dog or a giant. Each has ground of its own in the same world. See Who::body.
    float cell = 0;          // Metres. How finely the ground is measured. 0 is a third of the smallest radius, or less when a low step and a steep slope need it.
    float rise = 0;          // The same for heights. 0 is half a cell.
    int tile = 64;           // Cells on a side of the squares that are built and changed as one. 16 to 96.
    float smallest = .64f;   // Square metres. Smaller islands are left out, such as the top of a cupboard.
    unsigned searched = 2000; // Polygons that one update() goes through, for the paths of find() and of crowds.
    unsigned threads = 2;    // That build ground next to the game. A browser has none and builds a little in every update().
};
struct Pose {
    glm::vec3 at{0};
    glm::quat turn{1, 0, 0, 0};
};
struct Triangles {
    std::span<const glm::vec3> points;
    std::span<const std::uint32_t> indices; // Three for each. Without any, every three points are one. Seen from above, the corners of ground turn to the left.
    std::uint8_t kind = 0;                  // Of ground, below `kinds`.
    bool walkable = true;                   // False for what only stands in the way, such as a statue.
};
// Upright room that an obstacle, a door or a zone takes. The middle is at the pose, as in engine::physics.
struct Shape {
    std::vector<glm::vec3> points; // Of a convex body, or
    float radius = 0, height = 0;  // a cylinder.
};
[[nodiscard]] Shape box(glm::vec3 size);
[[nodiscard]] Shape cylinder(float height, float radius);
[[nodiscard]] Shape hull(std::span<const glm::vec3> points);

// What the map gave out. The number stays the same when the same calls build the map again, so a save can keep it.
template <class T> struct Handle {
    std::uint32_t number = 0, map = 0;
    [[nodiscard]] explicit operator bool() const { return number != 0; }
    bool operator==(const Handle&) const = default;
};
using Ground = Handle<struct GroundTag>;
using Obstacle = Handle<struct ObstacleTag>;
using Zone = Handle<struct ZoneTag>;
using Door = Handle<struct DoorTag>;
using Link = Handle<struct LinkTag>;
using Ticket = Handle<struct TicketTag>;
using Platform = Handle<struct PlatformTag>;

// What different walkers may do and like.
struct Who {
    std::uint8_t body = 0; // 0 is Settings::body, and 1 the first of Settings::others.
    // Of a metre on each kind of ground. 2 is avoided, and `never` is not entered.
    std::array<float, kinds> price = [] { std::array<float, kinds> all; all.fill(1); return all; }();
    // The price of a metre where it has to crouch, times that of the ground. `never` stays out of there.
    float crouching = 2;
    // The price of a jump, times the seconds that it takes. `never` does not jump. See Body::jumpDown.
    float jumping = 2;
    std::uint32_t keys = 0;    // One bit for each key. Doors that are closed open for these.
    std::uint32_t links = ~0u; // One bit for each kind of link that it can use. All of them, if you do not say.
    float speed = 3.5f;        // Metres in a second, to weigh the seconds of a link against a walk around.
    bool operator==(const Who&) const = default;
};
// A place on the ground.
struct Spot {
    glm::vec3 at{0};
    std::uint32_t polygon = 0; // For the calls that take a Spot. Only until the ground there changes or moves.
    std::uint8_t kind = 0;
    bool low = false;          // One has to crouch there.
    Platform on{};             // None on ground that stays.
};
// How far from a point its ground may be.
struct Reach {
    float side = 1; // Metres to any side.
    float up = 1;   // Metres. A floor more than a step above the point is only taken when there is none below.
    float down = 3; // Metres.
};
enum class Is : std::uint8_t {
    complete,
    ends, // There is no way, or no ground at the goal. The path goes to the nearest place that can be reached.
    notLoaded, // The way leads over ground that is not loaded, as far as the map knows. The path goes to the last place before it. Ask again later.
    none, // No ground at the start.
};
[[nodiscard]] const char* name(Is is);
struct Corner {
    glm::vec3 at{0}; // In the world, when the path was given out.
    Link link{};     // Goes from here to the next corner over this link.
    Platform on{};   // The platform that it is on.
    glm::vec3 local{0}; // Its place on that, which stays the same while it moves. See Map::now().
    bool jumps = false; // Goes from here to the next corner with a jump, whose curve is `top` metres above the higher end.
    float top = 0;
    [[nodiscard]] bool leaves() const { return jumps || link; } // The ground, until the next corner.
};
struct Path {
    Is is = Is::none;
    std::vector<Corner> corners; // From the start to the end.
    std::vector<std::uint32_t> polygons;
    float length = 0;  // Metres on the ground, without links.
    float seconds = 0; // At Who::speed, with links and the queues in front of them.
    // For Is::notLoaded: what has to be loaded for it to go on, and the metres from its end to the goal, roughly.
    glm::vec3 missing{0};
    float rest = 0;
    unsigned searched = 0; // Polygons that it took.
    std::uint64_t version = 0; // Of the ground. See Map::fresh().
    [[nodiscard]] explicit operator bool() const { return is == Is::complete; }
};
struct Hit {
    bool wall = false;
    glm::vec3 at{0};     // Where the wall is, or the end of the line.
    glm::vec3 normal{0}; // Of the wall, away from it.
    float distance = 0;
};
struct Refused {
    int x = 0, z = 0; // The tile.
    std::string why;
};
struct Report {
    unsigned tiles = 0;
    std::vector<Refused> refused;
    std::string why; // When nothing could be read.
    [[nodiscard]] explicit operator bool() const { return why.empty() && refused.empty(); }
};
struct Stats {
    unsigned tiles = 0;     // Squares with ground, of all bodies.
    unsigned polygons = 0;  // Of all tiles.
    unsigned islands = 0;   // Parts of the ground with no way between them.
    unsigned jumps = 0;     // Stretches of an edge from which somebody can jump, of all bodies.
    unsigned waiting = 0;   // Tiles that are not built or streamed yet.
    unsigned searched = 0;  // Polygons that the last update() went through for paths.
    std::uint64_t step = 0; // How often update() ran.
    std::size_t bytes = 0;  // Memory for the ground.
};

// A way that is no ground: a jump, a ladder, a lift. It can join any two places.
struct LinkSettings {
    glm::vec3 from{0}, to{0};
    float seconds = 1;     // How long it takes. The search weighs it against walking.
    std::uint8_t kind = 0; // Your number below 32, for Who::links.
    bool both = true;     // Also from `to` to `from`.
    unsigned room = 1;    // How many of a crowd can be on it at once, all in one direction.
    float reach = .5f;    // How far its ends may be from the ground, in metres.
    // Ends that are on a platform, in its own space. Ways lead over such a link at any time, but one crosses it only while
    // its ends are no further apart than `gap`, and waits for that. So people wait for a lift, and step off where it stops.
    Platform fromOn{}, toOn{};
    float gap = 2;  // Metres.
    float wait = 0; // Seconds that one usually stands there first, for a lift or a ship. Only the search counts them.
};

// What Map::draw() shows.
struct Picture {
    glm::vec3 eye{0};
    float distance = 40; // From the eye.
    bool ground = true, links = true, obstacles = true;
    std::uint8_t body = 0; // Whose ground. See Who::body.
};

namespace detail {
struct World;
}
class Map {
  public:
    explicit Map(const Settings& settings = {});
    ~Map();
    Map(Map&&) noexcept;
    Map& operator=(Map&&) noexcept;

    // ---- The ground ----
    Ground add(const Triangles& triangles, const Pose& pose = {}, float scale = 1, Platform on = {});
    void remove(Ground ground);
    void update(); // Once in every step of the game.
    void finish(); // Everything that waits, now. For loading.
    [[nodiscard]] std::vector<std::byte> bake(const Area& area = {}, Platform on = {}) const; // Its tiles, to load them next time.
    Report load(std::span<const std::byte> bytes, Platform on = {}); // At once, and beside what is there.

    // ---- Ground that moves ----
    // A ship, a train or a lift: ground with its own space, whose origin is at the pose. What is put `on` it is given in
    // that space. Questions are in the world, and find it where it is now. Moving costs nothing.
    Platform platform(const Pose& pose = {});
    void drive(Platform platform, const Pose& pose); // In every step in which it moves, before update().
    [[nodiscard]] Pose pose(Platform platform) const;
    void remove(Platform platform); // With all that is on it.
    [[nodiscard]] glm::vec3 now(const Corner& corner) const; // Where the corner of a path is now.

    // ---- A world that is loaded in parts ----
    // Bake each part by itself, and an overview of all of them while the whole world is there. The game loads the
    // overview once. It keeps the parts around the player with stream() and unload(). A path that needs more says notLoaded.
    Report stream(std::vector<std::byte> bytes); // As load(), but a few tiles in every update(). Damaged tiles are in problems().
    void unload(const Area& area); // What was loaded there, a few tiles in every update(). Obstacles, doors and links there wait for its return.
    [[nodiscard]] bool loaded(glm::vec3 point, float side = 1) const; // False if ground that the map knows of is missing around it.
    // Regions of about `side` metres and the ways between them for `who`. Without it, the map knows only what it had once.
    [[nodiscard]] std::vector<std::byte> bakeOverview(float side = 100, const Who& who = {}) const;
    Report loadOverview(std::span<const std::byte> bytes);

    // ---- Changes ----
    // remove() with an empty handle does nothing.
    // Nobody walks there, and in the room of a body around it. With `saved` false it is left out of save(), for what the
    // game puts there again by itself after a load.
    Obstacle block(const Shape& shape, const Pose& pose, bool saved = true, Platform on = {});
    void remove(Obstacle obstacle);
    Zone mark(const Shape& shape, const Pose& pose, std::uint8_t kind, Platform on = {}); // Ground of another kind, such as mud.
    void remove(Zone zone);
    Door door(const Shape& shape, const Pose& pose, std::uint32_t keys = 0, Platform on = {}); // Its ground opens and closes at once.
    void open(Door door, bool open);
    [[nodiscard]] bool isOpen(Door door) const;
    void remove(Door door);
    Link link(const LinkSettings& settings);
    void open(Link link, bool open);
    void remove(Link link);

    // Obstacles, zones, doors and links with their numbers, for a saved game. The ground itself comes from the level.
    [[nodiscard]] std::vector<std::byte> save() const;
    bool restore(std::span<const std::byte> bytes); // False if they are damaged, and then nothing changes.

    // ---- Questions ----
    [[nodiscard]] std::optional<Spot> nearest(glm::vec3 point, const Reach& reach = {}, const Who& who = {}) const;
    [[nodiscard]] Path path(glm::vec3 from, glm::vec3 to, const Who& who = {}, const Reach& reach = {}) const;
    // The same for later: it waits its turn in update(), where Settings::searched says how much is done in one step. A
    // long search goes on over several steps, and short ones do not wait for it. Hundreds with goals close together share one.
    Ticket find(glm::vec3 from, glm::vec3 to, const Who& who = {}, const Reach& reach = {});
    [[nodiscard]] std::optional<Path> take(Ticket ticket); // Once, when it is there. Nothing before.
    void forget(Ticket ticket);
    [[nodiscard]] bool fresh(const Path& path, const Who& who = {}) const; // False when something on its way has changed.
    [[nodiscard]] bool reaches(glm::vec3 from, glm::vec3 to, const Who& who = {}, const Reach& reach = {}) const;
    [[nodiscard]] Hit line(const Spot& from, glm::vec3 to, const Who& who = {}) const; // Straight on the ground.
    [[nodiscard]] Hit wall(const Spot& at, float within, const Who& who = {}) const;   // The nearest one.
    [[nodiscard]] Spot slide(const Spot& from, glm::vec3 to, const Who& who = {}) const; // As far as walls allow.
    // `roll` gives numbers from 0 up to 1. Everywhere is equally likely.
    [[nodiscard]] std::optional<Spot> random(const std::function<float()>& roll, const Who& who = {}) const;
    // The same where it can get to from here, and no further away than so many metres. For who wanders about or patrols.
    [[nodiscard]] std::optional<Spot> random(const std::function<float()>& roll, glm::vec3 from, float within, const Who& who = {}) const;

    [[nodiscard]] const Settings& settings() const;
    [[nodiscard]] std::uint32_t id() const; // To make a handle again from a number that was saved: Door{number, map.id()}.
    [[nodiscard]] Stats stats() const;
    [[nodiscard]] std::span<const std::string> problems() const; // Each once, in words.
    // The edge of the ground is bright, and lines inside it are faint. What waits to be built is red.
    void draw(render::DebugLines& lines, const Picture& picture = {}) const;

  private:
    std::unique_ptr<detail::World> world;
    friend struct Access;
};
} // namespace engine::navigation
