#pragma once
// Navigation mesh and path search, built from the triangles of a level.
//
//     raysynapse::navigation::Map map;
//     map.add({.points = level.points, .indices = level.indices});
//     map.finish();                                     // Builds everything now, while the level loads.
//     const auto path = map.path(guard, gate);          // path.corners to walk along, or path.is says why not.
//
// Metres, seconds and radians, with y up. Wrong settings throw std::invalid_argument where they are given. Nothing
// throws while the game plays. Call update() once in every step of the game: new ground, obstacles and paths appear
// there and nowhere else, in the same step on every computer. Queries are safe from several threads at once, but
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

namespace raysynapse::render {
class DebugLines;
}
namespace raysynapse::navigation {
inline constexpr std::size_t kinds = 32; // Number of kinds of ground. 0 is ordinary ground, the others are defined by the caller.
inline constexpr float never = std::numeric_limits<float>::infinity();

// Dimensions and abilities of an agent. Use the values of its raysynapse::physics::Character, so that paths fit the body.
struct Body {
    float radius = .3f, height = 1.8f;
    float step = .4f;   // Highest step without a jump, in metres.
    float slope = .87f; // Radians. Steeper surfaces are not walkable.
    float crouched = 0; // Height when crouched, in metres, for passages under low ceilings. 0 never crouches.
    // Jump range, in metres. The map finds the possible jumps, and tests the whole curve of each against the level. With all
    // of them 0 it never jumps.
    float jumpAcross = 0; // Over a gap, from edge to edge.
    float jumpDown = 0;   // From a ledge.
    float jumpUp = 0;     // Onto an obstacle, or over it.
    float runUp = 5;      // Metres per second. Maximum horizontal speed of a jump: a wider one goes higher instead.
    float walking = 3.5f; // Metres per second. A jump is left out where walking between its ends takes no longer.
};
// A rectangle in x and z. A tile belongs to the area that contains its centre, so adjacent areas share none.
// Extend the outer areas a few metres beyond the world, or the tiles on its edge belong to none.
struct Area {
    glm::vec2 low{-never}, high{never};
};
struct Settings {
    Body body{};
    std::vector<Body> others{}; // Up to 255 more sizes of body, the range of Who::body. Each has its own ground in the same world.
    float cell = 0;          // Metres. Horizontal size of a voxel. 0 is a third of the smallest radius, or less when a low step and a steep slope need it.
    float rise = 0;          // Metres. Vertical size of a voxel. 0 is half a cell.
    int tile = 64;           // Cells per side of a tile, the unit of building and streaming. 16 to 96. Ground and obstacles can be 2,097,136 tiles from the origin in x and z, and at most 1,000 km.
    float smallest = .64f;   // Square metres. Smaller islands are left out.
    unsigned searched = 2000; // Maximum number of polygons searched per update(), for find() and for crowds.
    unsigned threads = 2;    // Worker threads that build tiles. With 0, and in a browser, every update() builds a part on its own thread.
};
struct Pose {
    glm::vec3 at{0};
    glm::quat turn{1, 0, 0, 0};
};
struct Triangles {
    std::span<const glm::vec3> points;
    std::span<const std::uint32_t> indices; // Three per triangle. Without any, every three points are one. Seen from above, the triangles of ground are counterclockwise.
    std::uint8_t kind = 0;                  // Of ground, below `kinds`.
    bool walkable = true;                   // False for geometry that only blocks, such as a statue.
};
// Upright volume of an obstacle, a door or a zone. Its centre is at the pose, as in RaySynapse::physics.
struct Shape {
    std::vector<glm::vec3> points; // Of a convex hull. Empty for a cylinder.
    float radius = 0, height = 0;  // Of a cylinder, in metres.
};
[[nodiscard]] Shape box(glm::vec3 size);
[[nodiscard]] Shape cylinder(float height, float radius);
[[nodiscard]] Shape hull(std::span<const glm::vec3> points);

// Identifies an object of the map. The same sequence of calls gives the same numbers, so a save can store them.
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

// Permissions and preferences of an agent in a search.
struct Who {
    std::uint8_t body = 0; // 0 is Settings::body, and 1 the first of Settings::others.
    // Cost per metre on each kind of ground. Higher values are avoided, and `never` is not entered.
    std::array<float, kinds> price = [] { std::array<float, kinds> all; all.fill(1); return all; }();
    // Cost factor per metre where it has to crouch. `never` excludes those passages.
    float crouching = 2;
    // Cost factor per second of a jump. `never` excludes jumps. See Body::jumpDown.
    float jumping = 2;
    std::uint32_t keys = 0;    // One bit per key. A closed door with one of these keys can be passed.
    std::uint32_t links = ~0u; // One bit per kind of link that it can use. All by default.
    float speed = 3.5f;        // Metres per second. Weighs the seconds of a link against a detour on foot.
    bool operator==(const Who&) const = default;
};
// A place on the ground.
struct Spot {
    glm::vec3 at{0};
    std::uint32_t polygon = 0; // For calls that take a Spot. Valid until the ground there changes or moves.
    std::uint8_t kind = 0;
    bool low = false;          // Crouching is required there.
    Platform on{};             // Empty on static ground.
};
// Search range from a point to its ground.
struct Reach {
    float side = 1; // Metres, horizontally.
    float up = 1;   // Metres. A floor more than a step above the point is only taken when there is none below.
    float down = 3; // Metres.
};
enum class Is : std::uint8_t {
    complete,
    ends, // There is no route, or no ground at the goal. The path leads to the nearest point that can be reached.
    notLoaded, // The route leads over ground that is not loaded. The path ends in front of it. Search again when more is loaded.
    none, // No ground at the start.
};
[[nodiscard]] const char* name(Is is);
struct Corner {
    glm::vec3 at{0}; // World position at the time of the search.
    Link link{};     // The link from here to the next corner.
    Platform on{};   // The platform that it is on.
    glm::vec3 local{0}; // Position in the space of the platform. It stays valid while the platform moves. See Map::now().
    bool jumps = false; // A jump leads from here to the next corner. Its curve rises `top` metres above the higher end.
    float top = 0;
    [[nodiscard]] bool leaves() const { return jumps || link; } // Leaves the ground until the next corner.
};
struct Path {
    Is is = Is::none;
    std::vector<Corner> corners; // From the start to the end.
    std::vector<std::uint32_t> polygons;
    float length = 0;  // Metres on the ground, without links.
    float seconds = 0; // At Who::speed, with links and the queues in front of them.
    // For Is::notLoaded: a point in the ground that has to be loaded, and the approximate metres from the
    // end of the path to the goal.
    glm::vec3 missing{0};
    float rest = 0;
    unsigned searched = 0; // Polygons visited by the search.
    std::uint64_t version = 0; // Of the ground. See Map::fresh().
    [[nodiscard]] explicit operator bool() const { return is == Is::complete; }
};
struct Hit {
    bool wall = false;
    glm::vec3 at{0};     // Where the wall is, or the end of the line.
    glm::vec3 normal{0}; // Of the wall, pointing away from it.
    float distance = 0;
};
struct Refused {
    int x = 0, z = 0; // The tile.
    std::string why;
};
struct Report {
    unsigned tiles = 0;
    std::vector<Refused> refused;
    std::string why; // The reason when nothing could be read.
    [[nodiscard]] explicit operator bool() const { return why.empty() && refused.empty(); }
};
struct Stats {
    unsigned tiles = 0;     // Tiles with ground, of all bodies.
    unsigned polygons = 0;  // Of all tiles.
    unsigned islands = 0;   // Unconnected parts of the ground.
    unsigned jumps = 0;     // Segments of edges with a possible jump, of all bodies.
    unsigned waiting = 0;   // Tiles that are not built or streamed yet.
    unsigned searched = 0;  // Polygons searched in the last update().
    std::uint64_t step = 0; // Number of calls of update().
    std::size_t bytes = 0;  // Memory for the ground.
};

// A connection that is not ground, such as a ladder, a jump or a lift. It can join any two points.
struct LinkSettings {
    glm::vec3 from{0}, to{0};
    float seconds = 1;     // Duration of the crossing. The search weighs it against walking.
    std::uint8_t kind = 0; // Defined by the caller, below 32. For Who::links.
    bool both = true;     // Also from `to` to `from`.
    unsigned room = 1;    // Maximum number of crowd members on it at once, all in one direction.
    float reach = .5f;    // How far its ends may be from the ground, in metres.
    // Platforms of the ends, which are then given in the space of the platform. Paths can use such a link at any time, but
    // agents cross it only while its ends are no further apart than `gap`, for example when a lift has arrived.
    Platform fromOn{}, toOn{};
    float gap = 2;  // Metres.
    float wait = 0; // Typical waiting time in front of it, in seconds, for a lift or a ship. Only the search uses it.
};

// What Map::draw() shows.
struct Picture {
    glm::vec3 eye{0};
    float distance = 40; // Metres from the eye.
    bool ground = true, links = true, obstacles = true;
    std::uint8_t body = 0; // Body whose ground is drawn. See Who::body.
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
    void finish(); // Completes all pending work at once, for loading.
    [[nodiscard]] std::vector<std::byte> bake(const Area& area = {}, Platform on = {}) const; // The built tiles of the area, for load() and stream().
    Report load(std::span<const std::byte> bytes, Platform on = {}); // Loads all tiles at once, in addition to those that exist.

    // ---- Ground that moves ----
    // Ground with its own space, such as a ship, a train or a lift. Its origin is at the pose. Objects `on` it are given in
    // that space. Queries use world coordinates and its current pose. Moving it does not build any tiles.
    Platform platform(const Pose& pose = {});
    void drive(Platform platform, const Pose& pose); // In every step in which it moves, before update().
    [[nodiscard]] Pose pose(Platform platform) const;
    void remove(Platform platform); // With all that is on it.
    [[nodiscard]] glm::vec3 now(const Corner& corner) const; // Current world position of a corner of a path.

    // ---- A world that is loaded in parts ----
    // Bake each part by itself, and one overview while the whole world is loaded. The game loads the overview once, and keeps
    // the parts around the player with stream() and unload(). A path that needs other parts is Is::notLoaded.
    Report stream(std::vector<std::byte> bytes); // As load(), but a few tiles in every update(). Damaged tiles are in problems().
    void unload(const Area& area); // Removes the loaded tiles there, a few in every update(). Obstacles, doors and links there apply again when it returns.
    [[nodiscard]] bool loaded(glm::vec3 point, float side = 1) const; // False if ground that the map knows of is missing around it.
    // Regions of about `side` metres and the routes between them for `who`. Without an overview the map only
    // knows the tiles that it once had.
    [[nodiscard]] std::vector<std::byte> bakeOverview(float side = 100, const Who& who = {}) const;
    Report loadOverview(std::span<const std::byte> bytes);

    // ---- Changes ----
    // remove() with an empty handle does nothing.
    // Blocks the shape, and a margin of the radius of each body around it. With `saved` false it is left out of save(), for
    // obstacles that the game adds again after a load.
    Obstacle block(const Shape& shape, const Pose& pose, bool saved = true, Platform on = {});
    void remove(Obstacle obstacle);
    Zone mark(const Shape& shape, const Pose& pose, std::uint8_t kind, Platform on = {}); // Ground of another kind, such as mud.
    void remove(Zone zone);
    Door door(const Shape& shape, const Pose& pose, std::uint32_t keys = 0, Platform on = {}); // Opening and closing takes effect at once.
    void open(Door door, bool open);
    [[nodiscard]] bool isOpen(Door door) const;
    void remove(Door door);
    Link link(const LinkSettings& settings);
    void open(Link link, bool open);
    void remove(Link link);

    // Obstacles, zones, doors and links with their numbers, for a saved game. The ground itself comes from the level.
    [[nodiscard]] std::vector<std::byte> save() const;
    bool restore(std::span<const std::byte> bytes); // False if they are damaged or reach too far for the tiles of this map, and then nothing changes.

    // ---- Queries ----
    [[nodiscard]] std::optional<Spot> nearest(glm::vec3 point, const Reach& reach = {}, const Who& who = {}) const;
    [[nodiscard]] Path path(glm::vec3 from, glm::vec3 to, const Who& who = {}, const Reach& reach = {}) const;
    // A queued path(). update() searches up to Settings::searched polygons per step. A long search continues over several
    // steps and does not hold up short ones. Many requests with goals close together share one search.
    Ticket find(glm::vec3 from, glm::vec3 to, const Who& who = {}, const Reach& reach = {});
    [[nodiscard]] std::optional<Path> take(Ticket ticket); // Returns the result once. Empty until it is ready.
    void forget(Ticket ticket);
    [[nodiscard]] bool fresh(const Path& path, const Who& who = {}) const; // False when something on its way has changed.
    [[nodiscard]] bool reaches(glm::vec3 from, glm::vec3 to, const Who& who = {}, const Reach& reach = {}) const;
    [[nodiscard]] Hit line(const Spot& from, glm::vec3 to, const Who& who = {}) const; // In a straight line on the ground.
    [[nodiscard]] Hit wall(const Spot& at, float within, const Who& who = {}) const;   // The nearest wall.
    [[nodiscard]] Spot slide(const Spot& from, glm::vec3 to, const Who& who = {}) const; // As far as walls allow.
    // Uniformly distributed over the ground. `roll` returns numbers from 0 up to 1.
    [[nodiscard]] std::optional<Spot> random(const std::function<float()>& roll, const Who& who = {}) const;
    // The same, limited to ground that can be reached from `from` and is no further than `within` metres away.
    [[nodiscard]] std::optional<Spot> random(const std::function<float()>& roll, glm::vec3 from, float within, const Who& who = {}) const;

    [[nodiscard]] const Settings& settings() const;
    [[nodiscard]] std::uint32_t id() const; // To make a handle again from a number that was saved: Door{number, map.id()}.
    [[nodiscard]] Stats stats() const;
    [[nodiscard]] std::span<const std::string> problems() const; // Messages, each once. Those of path() are added by the next update() or finish().
    // Edges of the ground are bright, and lines inside it are faint. Tiles that wait to be built are red.
    void draw(render::DebugLines& lines, const Picture& picture = {}) const;

  private:
    std::unique_ptr<detail::World> world;
    friend struct Access;
    friend class Bodies;
    Obstacle settle(const Shape& shape, const Pose& pose); // block() for Bodies. What it refuses goes to problems(), because a body can come to rest anywhere.
};
} // namespace raysynapse::navigation
