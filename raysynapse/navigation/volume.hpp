#pragma once
// Path search through air or water, for birds, drones and fish. A Volume reads the triangles, obstacles and doors of a
// Map, so the level is given once.
//
//     raysynapse::navigation::Volume air(map, {.radius = .4f, .rooms = {{.low = {0, 0, 0}, .high = {200, 60, 200}}}});
//     map.finish();                               // Builds the ground and the air.
//     const auto route = air.path(roof, yard);    // route.corners to fly along, or route.is says why not.
//
// Water is a room whose top is its surface. Use separate volumes for air and water, so that no route leads from one into
// the other. Map::update() builds what has changed and answers find(), in the same step on every computer. flock.hpp moves
// many agents at once. A map without a volume has no cost from this.

#include "navigation.hpp"

namespace raysynapse::navigation {
struct Room { // A box of air or water. Rooms that touch are one.
    glm::vec3 low{0}, high{0};
};
struct VolumeSettings {
    float radius = .5f;       // Metres. Bounding sphere of the body. Routes keep it clear of the level and inside the rooms.
    std::vector<Room> rooms{};
    float cell = 0;           // Metres. Size of a voxel. 0 is half the radius. Gaps of two radii and four cells are always found, and of two radii and two cells if they lie along x, y and z.
    bool built = true;        // From the triangles of the map. Without it, the volume has only what load() and stream() bring.
    unsigned searched = 500;  // Maximum number of nodes searched per Map::update(), for find() and for flocks.
};
struct Route {
    Is is = Is::none;
    std::vector<glm::vec3> corners; // From the start to the end, with a straight and free line from each to the next.
    float length = 0;
    unsigned searched = 0; // Nodes visited by the search.
    [[nodiscard]] explicit operator bool() const { return is == Is::complete; }
};
struct VolumeStats {
    unsigned cubes = 0;     // Loaded cubes, of 64 cells per side.
    unsigned islands = 0;   // Unconnected parts, including closed interiors.
    unsigned waiting = 0;   // Cubes that are not built or streamed yet.
    unsigned searched = 0;  // Nodes searched in the last update.
    std::size_t bytes = 0;
};

namespace detail {
struct Air;
}
class Volume {
  public:
    explicit Volume(Map& map, const VolumeSettings& settings); // The map can be moved, but must outlive the volume.
    ~Volume();
    Volume(Volume&&) noexcept;
    Volume& operator=(Volume&&) noexcept;

    // ---- Queries. `within` is the maximum distance from a point to free space, in metres ----
    [[nodiscard]] Route path(glm::vec3 from, glm::vec3 to, float within = 2) const;
    Ticket find(glm::vec3 from, glm::vec3 to, float within = 2); // A queued path(), answered in Map::update().
    [[nodiscard]] std::optional<Route> take(Ticket ticket);      // Returns the result once. Empty until it is ready.
    void forget(Ticket ticket);
    [[nodiscard]] bool fresh(const Route& route) const; // False when it is blocked now.
    [[nodiscard]] bool reaches(glm::vec3 from, glm::vec3 to, float within = 2) const;
    [[nodiscard]] std::optional<glm::vec3> nearest(glm::vec3 point, float within = 2) const;
    [[nodiscard]] Hit line(glm::vec3 from, glm::vec3 to) const;        // In a straight line, for the whole body.
    [[nodiscard]] glm::vec3 slide(glm::vec3 from, glm::vec3 to) const; // As far as walls allow.
    // A point that can be reached from `from` and is no further than `within` metres away, uniformly
    // distributed. `roll` returns numbers from 0 up to 1.
    [[nodiscard]] std::optional<glm::vec3> random(const std::function<float()>& roll, glm::vec3 from, float within) const;

    // ---- Files and worlds that are loaded in parts, as in Map ----
    [[nodiscard]] std::vector<std::byte> bake(const Area& area = {}) const;
    Report load(std::span<const std::byte> bytes);  // Loads all cubes at once, in addition to those that exist.
    Report stream(std::vector<std::byte> bytes);    // A few cubes in every Map::update().
    void unload(const Area& area);

    [[nodiscard]] const VolumeSettings& settings() const;
    [[nodiscard]] std::uint32_t id() const;
    [[nodiscard]] VolumeStats stats() const;
    // Edges of the space that is blocked for the centre of a body: the level, grown by the radius.
    void draw(render::DebugLines& lines, glm::vec3 eye, float distance = 15) const;

  private:
    std::unique_ptr<detail::Air> air;
    friend struct VolumeAccess;
};
} // namespace raysynapse::navigation
