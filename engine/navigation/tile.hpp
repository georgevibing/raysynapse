#pragma once
// Inside the module: one square of ground, how it is made from triangles, and its bytes.
#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace engine::navigation::detail {
inline constexpr int corners = 6;              // The most a polygon has.
inline constexpr unsigned tilePolygons = 4096; // The most a tile has: 12 bits of the number of a polygon.
inline constexpr std::uint16_t wall = 0xffff, border = 0x8000;

// The settings in cells and voxels, the same for every tile of a map.
struct Recipe {
    float cell = .1f, rise = .05f;
    int side = 64, edge = 6;               // Cells of a tile, and of the ground around it that is looked at too.
    int radius = 3, height = 36, step = 8; // Of the body.
    float steep = .642788f;                // The least y of the normal of walkable ground.
    float outline = 1.3f, outlineHeight = 4; // How far an edge may be from the voxels. Cells and voxels.
    int longest = 0;                       // Cells of an edge at a wall, or 0 for no limit.
    int smallest = 64;                     // Cells of an island that is kept.
    float samples = 6, sampleError = 1;    // Of the heights inside a polygon. Cells and voxels.
    int low = 0;                           // Voxels of the body when it crouches, or 0.
    int across = 0, down = 0, up = 0;      // How far it jumps. Cells, and voxels.
    int farthest = 0;                      // Cells from an edge to where a jump can end, or 0 if it never jumps.
    bool operator==(const Recipe&) const = default;
};
inline constexpr std::uint8_t crouch = 32; // Added to the kind of ground where a body has to crouch. There are twice as many inside.
struct Triangle {
    std::array<glm::vec3, 3> points; // World.
    std::uint8_t area = 1;           // From 1. 0 is ground that nobody walks on.
};
// An upright prism or cylinder that changes the ground. World.
struct Mark {
    std::vector<glm::vec2> outline; // Convex, x and z, turning from x to z. Or empty for a circle.
    glm::vec2 centre{0};
    float radius = 0, low = 0, high = 0;
    std::uint8_t area = 0;  // From 1, or for a door 0. Without both it takes the ground away, and the room of the body around it.
    std::uint16_t door = 0; // From 1.
    bool operator==(const Mark&) const = default;
};
struct Polygon {
    std::array<std::uint16_t, corners> points{};     // Turning from x to z.
    std::array<std::uint16_t, corners> beside{};     // The polygon at the edge that starts there, `wall`, or `border` + side.
    std::uint8_t count = 0, area = 0;
    std::uint16_t door = 0, piece = 0;               // Pieces hang together, with one area and one door.
    std::uint32_t firstExtra = 0, firstTriangle = 0; // Heights inside.
    std::uint16_t extras = 0, triangles = 0;
};
struct Point {
    std::uint16_t x = 0, y = 0, z = 0; // Cells from the corner of the tile, and voxels from its base.
    bool operator==(const Point&) const = default;
};
// Never changes after it was made, so threads can share it.
// A stretch of an edge from which the body can jump, and the line where it lands. Metres, as in Tile::extras. The curve
// is that of something thrown, with its highest point `top` metres above the higher end.
struct Jump {
    std::array<glm::vec3, 2> from{}, to{};
    float top = 0;
};
// The place on the curve of a jump, from 0 to 1.
inline glm::vec3 thrown(glm::vec3 from, glm::vec3 to, float top, float t) {
    const float up = std::max(from.y, to.y) + top - from.y, by = to.y - from.y, b = 2 * (up + std::sqrt(std::max(up * (up - by), 0.f)));
    auto at = from + (to - from) * t;
    at.y = from.y + (b - (b - by) * t) * t;
    return at;
}
inline float secondsOf(glm::vec3 from, glm::vec3 to, float top) { // Until it has fallen from there, for the usual gravity.
    const float up = std::max(to.y - from.y, 0.f) + top, down = std::max(from.y - to.y, 0.f) + top;
    return (std::sqrt(up) + std::sqrt(down)) * std::sqrt(2 / 9.81f);
}
struct Tile {
    int x = 0, z = 0, base = 0; // In tiles, and in voxels above 0.
    std::vector<Point> points;
    std::vector<Polygon> polygons;
    std::vector<glm::vec3> extras; // Metres from the corner of the tile and from its base.
    std::vector<std::array<std::uint8_t, 4>> triangles; // Corners of the polygon first, then its extras.
    std::vector<Jump> jumps;
    std::uint16_t pieces = 0;
};
[[nodiscard]] std::vector<std::byte> bytesOf(const Tile& tile);
// Null with a reason in `why`. Bytes from anywhere are safe.
[[nodiscard]] std::shared_ptr<const Tile> tileOf(std::span<const std::byte> bytes, const Recipe& recipe, std::string& why);
[[nodiscard]] std::uint64_t hash(std::span<const std::byte> bytes, std::uint64_t seed = 0);

// Makes a tile, piece by piece. The same triangles in any order give the same bytes on every platform.
class Builder {
  public:
    // `ground` is what an earlier Builder kept, or empty. The triangles are added to it.
    Builder(const Recipe& recipe, int x, int z, std::vector<Triangle> triangles, std::vector<Mark> marks, std::vector<std::byte> ground = {}, bool keep = false);
    ~Builder();
    Builder(Builder&&) noexcept;
    bool step(); // The next piece. True when nothing is left.
    // Null if it failed, with `why`. A tile without polygons is fine.
    [[nodiscard]] std::shared_ptr<const Tile> result() const { return made; }
    [[nodiscard]] const std::string& why() const { return problem; }
    // The ground before obstacles, if it should keep it. A few kilobytes.
    [[nodiscard]] const std::vector<std::byte>& ground() const { return kept; }

  private:
    struct Work;
    std::unique_ptr<Work> work;
    std::shared_ptr<const Tile> made;
    std::string problem;
    std::vector<std::byte> kept;
};
} // namespace engine::navigation::detail
