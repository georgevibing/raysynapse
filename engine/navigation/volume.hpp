#pragma once
// Ways through the air or through water, for birds, drones and fish. A Volume reads the triangles, obstacles and doors of
// a Map, so the level is given once.
//
//     engine::navigation::Volume air(map, {.radius = .4f, .rooms = {{.low = {0, 0, 0}, .high = {200, 60, 200}}}});
//     map.finish();                               // Builds the ground and the air.
//     const auto route = air.path(roof, yard);    // route.corners to fly along, or route.is says why not.
//
// Water is a room whose top is its surface: whoever swims there stays below. Air and water are two volumes, so nobody
// gets from one into the other by accident. Map::update() builds what has changed and answers find(), in the same step on
// every computer. Many who fly at once are in flock.hpp. A map without a volume pays nothing for this.

#include "navigation.hpp"

namespace engine::navigation {
struct Room { // A box of air or water. Rooms that touch are one.
    glm::vec3 low{0}, high{0};
};
struct VolumeSettings {
    float radius = .5f;       // Of a ball around the whole body. It nowhere touches the level, nor leaves the rooms.
    std::vector<Room> rooms{};
    float cell = 0;           // Metres. How finely the level is measured. 0 is half the radius. Gaps of two radii and four cells are always found, and of two cells if they lie along x, y and z.
    bool built = true;        // From the triangles of the map. Without it, the volume has only what load() and stream() bring.
    unsigned searched = 500;  // Places that one Map::update() goes through for find() and for flocks.
};
struct Route {
    Is is = Is::none;
    std::vector<glm::vec3> corners; // From the start to the end, with a straight and free line from each to the next.
    float length = 0;
    unsigned searched = 0; // Places that it took.
    [[nodiscard]] explicit operator bool() const { return is == Is::complete; }
};
struct VolumeStats {
    unsigned cubes = 0;     // Of 64 cells on a side, that are there.
    unsigned islands = 0;   // Parts with no way between them. The inside of a closed house or rock is one too.
    unsigned waiting = 0;   // Cubes that are not built or streamed yet.
    unsigned searched = 0;  // Places that the last update went through for routes.
    std::size_t bytes = 0;
};

namespace detail {
struct Air;
}
class Volume {
  public:
    explicit Volume(Map& map, const VolumeSettings& settings); // The map can move, but has to live as long.
    ~Volume();
    Volume(Volume&&) noexcept;
    Volume& operator=(Volume&&) noexcept;

    // ---- Questions. `within` is how far from a point its free place may be, in metres ----
    [[nodiscard]] Route path(glm::vec3 from, glm::vec3 to, float within = 2) const;
    Ticket find(glm::vec3 from, glm::vec3 to, float within = 2); // The same for later: it waits its turn in Map::update().
    [[nodiscard]] std::optional<Route> take(Ticket ticket);      // Once, when it is there. Nothing before.
    void forget(Ticket ticket);
    [[nodiscard]] bool fresh(const Route& route) const; // False when something is in its way now.
    [[nodiscard]] bool reaches(glm::vec3 from, glm::vec3 to, float within = 2) const;
    [[nodiscard]] std::optional<glm::vec3> nearest(glm::vec3 point, float within = 2) const;
    [[nodiscard]] Hit line(glm::vec3 from, glm::vec3 to) const;        // Straight, for the whole body.
    [[nodiscard]] glm::vec3 slide(glm::vec3 from, glm::vec3 to) const; // As far as walls allow.
    // `roll` gives numbers from 0 up to 1. Everywhere that can be reached from a place, and no further away than so many metres.
    [[nodiscard]] std::optional<glm::vec3> random(const std::function<float()>& roll, glm::vec3 from, float within) const;

    // ---- Files and worlds that are loaded in parts, as in Map ----
    [[nodiscard]] std::vector<std::byte> bake(const Area& area = {}) const;
    Report load(std::span<const std::byte> bytes);  // At once, and beside what is there.
    Report stream(std::vector<std::byte> bytes);    // A few cubes in every Map::update().
    void unload(const Area& area);

    [[nodiscard]] const VolumeSettings& settings() const;
    [[nodiscard]] std::uint32_t id() const;
    [[nodiscard]] VolumeStats stats() const;
    // The edges of what is in the way for the middle of a body: the level, grown by the radius.
    void draw(render::DebugLines& lines, glm::vec3 eye, float distance = 15) const;

  private:
    std::unique_ptr<detail::Air> air;
    friend struct VolumeAccess;
};
} // namespace engine::navigation
