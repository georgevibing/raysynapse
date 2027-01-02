#pragma once
// Internal: one tile of the ground, how it is built from triangles, and its file format.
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

namespace raysynapse::navigation::detail {
inline constexpr int corners = 6;              // Maximum number per polygon.
inline constexpr unsigned tilePolygons = 4096; // Maximum number per tile: 12 bits of the number of a polygon.
inline constexpr std::uint16_t wall = 0xffff, border = 0x8000;

// The settings in cells and voxels, the same for every tile of a map.
struct Recipe {
    float cell = .1f, rise = .05f;
    int side = 64, edge = 6;               // Cells per side of a tile, and of the border around it that is also read.
    int radius = 3, height = 36, step = 8; // Of the body.
    float steep = .642788f;                // The least y of the normal of walkable ground.
    float outline = 1.3f, outlineHeight = 4; // Maximum distance of an edge from the outline of the voxels. Cells and voxels.
    int longest = 0;                       // Maximum cells of an edge at a wall, or 0 for no limit.
    int smallest = 64;                     // Minimum area of an island, in cells.
    float samples = 6, sampleError = 1;    // Spacing and maximum error of the heights inside a polygon. Cells and voxels.
    int low = 0;                           // Voxels of the body when it crouches, or 0.
    int across = 0, down = 0, up = 0;      // Range of its jumps. Cells, and voxels.
    int farthest = 0;                      // Cells from an edge to where a jump can end, or 0 if it never jumps.
    // Body::runUp and Body::walking, m/s. At the end, because older files do not have them: these values then apply. They
    // also stand here for a body that never jumps.
    float run = 5, walk = 3.5f;
    bool operator==(const Recipe&) const = default;
};
inline constexpr std::uint8_t crouch = 32; // Offset of the kinds of ground where a body has to crouch. Internally there are twice as many kinds.
struct Triangle {
    std::array<glm::vec3, 3> points; // World.
    std::uint8_t area = 1;           // From 1. 0 is not walkable.
};
// An upright prism or cylinder that changes the ground. World.
struct Mark {
    std::vector<glm::vec2> outline; // Convex, x and z, turning from x to z. Or empty for a circle.
    glm::vec2 centre{0};
    float radius = 0, low = 0, high = 0;
    std::uint8_t area = 0;  // From 1, or 0 for a door. With neither it removes the ground, and the radius of the body around it.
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
// Take-off segment of an edge, and the landing segment. Metres, as in Tile::extras. The curve is ballistic, with its highest
// point `top` metres above the higher end.
struct Jump {
    std::array<glm::vec3, 2> from{}, to{};
    float top = 0;
};
// Position on the curve of a jump for `t` from 0 to 1. Not inline: MSVC 19.52 combines it with surrounding
// loops, which changes the heights.
glm::vec3 thrown(glm::vec3 from, glm::vec3 to, float top, float t);
float secondsOf(glm::vec3 from, glm::vec3 to, float top); // Duration of the jump, under standard gravity.
// Never changes after it is built, so threads can share it.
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
// Null with a reason in `why`. Untrusted bytes are safe.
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
} // namespace raysynapse::navigation::detail
