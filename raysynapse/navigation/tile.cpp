#include "tile.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace raysynapse::navigation::detail {
namespace {
constexpr std::uint32_t version = 2;
// Values are stored as they are in memory. All supported platforms are little-endian.
static_assert(std::endian::native == std::endian::little);
struct Head {
    std::uint32_t version, points, polygons, extras, triangles, jumps, pieces;
    std::int32_t x, z, base;
};
struct Edge {
    std::uint16_t points[corners], beside[corners];
    std::uint8_t count, area;
    std::uint16_t door, piece, extras, triangles;
};
template <class T> void put(std::vector<std::byte>& out, const T* from, std::size_t count) {
    const auto at = out.size();
    out.resize(at + count * sizeof(T));
    if (count)
        std::memcpy(out.data() + at, from, count * sizeof(T));
}
} // namespace

glm::vec3 thrown(glm::vec3 from, glm::vec3 to, float top, float t) {
    const float up = std::max(from.y, to.y) + top - from.y, by = to.y - from.y, b = 2 * (up + std::sqrt(std::max(up * (up - by), 0.f)));
    auto at = from + (to - from) * t;
    at.y = from.y + (b - (b - by) * t) * t;
    return at;
}
float secondsOf(glm::vec3 from, glm::vec3 to, float top) {
    const float up = std::max(to.y - from.y, 0.f) + top, down = std::max(from.y - to.y, 0.f) + top;
    return (std::sqrt(up) + std::sqrt(down)) * std::sqrt(2 / 9.81f);
}
std::uint64_t hash(std::span<const std::byte> bytes, std::uint64_t seed) {
    constexpr std::uint64_t a = 0x9e3779b185ebca87, b = 0xc2b2ae3d27d4eb4f;
    std::uint64_t h = seed ^ (bytes.size() * a);
    const auto mix = [&](std::uint64_t word) { h = std::rotl(h ^ (word * b), 31) * a, h ^= h >> 29; };
    std::size_t at = 0;
    for (std::uint64_t word; at + 8 <= bytes.size(); at += 8)
        std::memcpy(&word, bytes.data() + at, 8), mix(word);
    if (at < bytes.size()) {
        std::uint64_t word = 0;
        std::memcpy(&word, bytes.data() + at, bytes.size() - at), mix(word);
    }
    h = (h ^ (h >> 33)) * b;
    return h ^ (h >> 32);
}

std::vector<std::byte> bytesOf(const Tile& tile) {
    std::vector<std::byte> out;
    const Head head{version, std::uint32_t(tile.points.size()), std::uint32_t(tile.polygons.size()), std::uint32_t(tile.extras.size()), std::uint32_t(tile.triangles.size()), std::uint32_t(tile.jumps.size()), tile.pieces, tile.x, tile.z, tile.base};
    put(out, &head, 1), put(out, tile.points.data(), tile.points.size());
    for (const auto& p : tile.polygons) {
        Edge edge{{}, {}, p.count, p.area, p.door, p.piece, p.extras, p.triangles};
        std::copy(p.points.begin(), p.points.end(), edge.points), std::copy(p.beside.begin(), p.beside.end(), edge.beside);
        put(out, &edge, 1);
    }
    put(out, tile.extras.data(), tile.extras.size()), put(out, tile.triangles.data(), tile.triangles.size()), put(out, tile.jumps.data(), tile.jumps.size());
    return out;
}

std::shared_ptr<const Tile> tileOf(std::span<const std::byte> bytes, const Recipe& recipe, std::string& why) {
    const auto refuse = [&](const char* text) { return why = text, nullptr; };
    Head head;
    if (bytes.size() < sizeof head)
        return refuse("it is cut off");
    std::memcpy(&head, bytes.data(), sizeof head);
    if (head.version != version)
        return refuse("it was made by another version of the library");
    if (head.polygons > tilePolygons || head.points > 0xfffe || head.pieces > head.polygons || std::uint64_t(head.points) * sizeof(Point) + std::uint64_t(head.polygons) * sizeof(Edge) + std::uint64_t(head.extras) * sizeof(glm::vec3) + std::uint64_t(head.triangles) * 4 + std::uint64_t(head.jumps) * sizeof(Jump) + sizeof head != bytes.size())
        return refuse("its length does not fit its contents");
    auto out = std::make_shared<Tile>();
    out->x = head.x, out->z = head.z, out->base = head.base, out->pieces = std::uint16_t(head.pieces);
    std::size_t at = sizeof head;
    const auto take = [&]<class T>(std::vector<T>& to, std::uint32_t count) {
        to.resize(count);
        if (count)
            std::memcpy(static_cast<void*>(to.data()), bytes.data() + at, count * sizeof(T));
        at += count * sizeof(T);
    };
    std::vector<Edge> edges;
    take(out->points, head.points), take(edges, head.polygons), take(out->extras, head.extras), take(out->triangles, head.triangles), take(out->jumps, head.jumps);
    if (std::abs(double(head.x)) > 1 << 24 || std::abs(double(head.z)) > 1 << 24 || std::abs(double(head.base)) > 1e9)
        return refuse("its position is out of range");
    for (const auto& p : out->points)
        if (p.x > recipe.side || p.z > recipe.side || p.y > 0x3fff)
            return refuse("a corner lies outside the tile");
    for (const auto& p : out->extras)
        if (!(std::abs(p.x) < 1e5f && std::abs(p.y) < 1e5f && std::abs(p.z) < 1e5f))
            return refuse("a height is out of range");
    for (const auto& jump : out->jumps) { // No further from the tile than World::jumpers() looks.
        const auto within = [&](glm::vec3 p, int beside) {
            const float low = -float(beside) * recipe.cell, high = float(recipe.side + beside) * recipe.cell;
            return p.x >= low && p.x <= high && p.z >= low && p.z <= high && std::abs(p.y) < 1e5f;
        };
        for (std::size_t end = 0; end < 2; ++end)
            if (!recipe.farthest || !within(jump.from[end], std::min(2 * recipe.radius, recipe.farthest) + 1) || !within(jump.to[end], recipe.farthest + 1) || !(jump.top >= 0 && jump.top < 1e4f))
                return refuse("a jump is damaged");
    }
    std::uint32_t extras = 0, triangles = 0;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        const auto& e = edges[i];
        Polygon p{{}, {}, e.count, e.area, e.door, e.piece, extras, triangles, e.extras, e.triangles};
        if (e.count < 3 || e.count > corners || e.area > 2 * crouch - 1 || e.piece >= head.pieces || e.count + e.extras > 255)
            return refuse("a polygon is damaged");
        extras += e.extras, triangles += e.triangles;
        if (extras > head.extras || triangles > head.triangles)
            return refuse("the heights of a polygon are damaged");
        for (std::size_t k = 0; k < e.count; ++k) {
            const auto beside = e.beside[k];
            const auto from = e.points[k], to = e.points[(k + 1) % e.count];
            if (from >= head.points || to >= head.points)
                return refuse("a polygon uses a corner that does not exist");
            const auto &a = out->points[from], &b = out->points[to], &c = out->points[e.points[(k + 2) % e.count] < head.points ? e.points[(k + 2) % e.count] : 0];
            if ((int(b.x) - a.x) * (int(c.z) - b.z) - (int(b.z) - a.z) * (int(c.x) - b.x) < 0)
                return refuse("a polygon is not convex");
            if (beside != wall && beside >= border) { // On the side it says.
                const int side = beside & 0x7fff, limit = side == 1 || side == 2 ? recipe.side : 0;
                if (side > 3 || (side & 1 ? a.z != limit || b.z != limit : a.x != limit || b.x != limit))
                    return refuse("an edge is marked as a border and does not lie on it");
            } else if (beside != wall) {
                if (beside >= edges.size() || beside == i)
                    return refuse("a polygon has a neighbour that does not exist");
                const auto& other = edges[beside];
                bool back = false;
                for (std::size_t n = 0; n < std::min<std::size_t>(other.count, corners); ++n)
                    back |= other.beside[n] == i && other.points[n] == to && other.points[(n + 1) % std::min<std::size_t>(other.count, corners)] == from;
                if (!back)
                    return refuse("two neighbours do not share their edge");
            }
            p.points[k] = from, p.beside[k] = beside;
        }
        for (std::uint32_t t = p.firstTriangle; t < triangles; ++t)
            for (int c = 0; c < 3; ++c)
                if (out->triangles[t][std::size_t(c)] >= e.count + e.extras)
                    return refuse("the heights of a polygon are damaged");
        out->polygons.push_back(p);
    }
    if (extras != head.extras || triangles != head.triangles)
        return refuse("the heights of a polygon are damaged");
    return out;
}
} // namespace raysynapse::navigation::detail
