#include "recast/Recast.h"
#include "sort.hpp"
#include "tile.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <limits>
#include <tuple>
#include <utility>

namespace engine::navigation::detail {
using namespace recast;
namespace {
// Every line that Recast would only write into a log counts here.
struct Listener final : rcContext {
    Listener() : rcContext(true) { enableTimer(false); }
    std::string first;
    void doLog(const rcLogCategory category, const char* message, const int length) override {
        if (category == RC_LOG_ERROR && first.empty())
            first.assign(message, std::size_t(std::max(length, 0)));
    }
};
template <class T, void (*Free)(T*)> struct Held {
    T* it = nullptr;
    Held() = default;
    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;
    ~Held() { clear(); }
    void clear() {
        if (it)
            Free(it);
        it = nullptr;
    }
};
float cross(glm::vec2 a, glm::vec2 b) { return a.x * b.y - a.y * b.x; }
// The part of a triangle over a square, for its lowest and highest point there.
void reach(const std::array<glm::vec3, 3>& points, glm::vec2 low, glm::vec2 high, float& bottom, float& top) {
    std::array<glm::vec3, 8> a, b;
    std::size_t count = 3;
    std::copy(points.begin(), points.end(), a.begin());
    for (int side = 0; side < 4 && count; ++side) {
        const int axis = side & 1 ? 2 : 0;
        const float limit = side == 0 ? low.x : side == 1 ? low.y : side == 2 ? high.x : high.y, sign = side < 2 ? 1.f : -1.f;
        std::size_t kept = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const auto p = a[i], q = a[(i + 1) % count];
            const float dp = (p[axis] - limit) * sign, dq = (q[axis] - limit) * sign;
            if (dp >= 0)
                b[kept++] = p;
            if ((dp >= 0) != (dq >= 0))
                b[kept++] = p + (q - p) * (dp / (dp - dq));
        }
        std::swap(a, b), count = kept;
    }
    for (std::size_t i = 0; i < count; ++i)
        bottom = std::min(bottom, a[i].y), top = std::max(top, a[i].y);
}
} // namespace

namespace {
// The columns of a tile, each as what differs from the one before it. Small, and quick to read.
void write(std::vector<std::byte>& out, std::uint32_t value) {
    for (; value > 127; value >>= 7)
        out.push_back(std::byte(value | 128));
    out.push_back(std::byte(value));
}
bool read(std::span<const std::byte> from, std::size_t& at, std::uint32_t& value) {
    value = 0;
    for (int shift = 0; shift < 32; shift += 7) {
        if (at >= from.size())
            return false;
        const auto byte = std::uint32_t(from[at++]);
        value |= (byte & 127) << shift;
        if (byte < 128)
            return true;
    }
    return false;
}
struct Run {
    std::uint32_t low = 0, high = 0, area = 0;
    bool operator==(const Run&) const = default;
};
std::vector<std::byte> columns(const rcHeightfield& field, int base) {
    std::vector<std::byte> out;
    std::vector<Run> last, now;
    write(out, std::uint32_t(base) << 1 ^ std::uint32_t(base >> 31));
    std::uint32_t same = 0;
    const auto flush = [&] {
        if (same)
            write(out, same << 2), same = 0;
    };
    for (int i = 0; i < field.width * field.height; ++i) {
        now.clear();
        for (const auto* span = field.spans[i]; span; span = span->next)
            now.push_back({span->smin, span->smax, span->area});
        if (now == last) {
            ++same;
            continue;
        }
        flush();
        const int by = now.size() == last.size() && !now.empty() ? int(now[0].high) - int(last[0].high) : 0;
        bool moved = by != 0;
        for (std::size_t k = 0; k < now.size() && moved; ++k)
            moved = int(now[k].low) - int(last[k].low) == by && int(now[k].high) - int(last[k].high) == by && now[k].area == last[k].area;
        if (moved)
            write(out, (std::uint32_t(by) << 1 ^ std::uint32_t(by >> 31)) << 2 | 1);
        else {
            write(out, std::uint32_t(now.size()) << 2 | 2);
            std::uint32_t from = 0;
            for (const auto& run : now)
                write(out, run.low - from), write(out, run.high - run.low), write(out, run.area), from = run.high;
        }
        last = now;
    }
    flush();
    return out;
}
// Calls `each` with a column and its runs. False if the bytes are damaged.
template <class T> bool columns(std::span<const std::byte> from, int count, std::int32_t& base, T&& each) {
    std::size_t at = 0;
    std::uint32_t value = 0;
    if (!read(from, at, value))
        return false;
    base = std::int32_t(value >> 1 ^ (0 - (value & 1)));
    if (std::abs(double(base)) > 1e9)
        return false;
    std::vector<Run> runs;
    for (int column = 0; column < count;) {
        if (!read(from, at, value))
            return false;
        const auto what = value & 3;
        value >>= 2;
        if (what == 0) {
            if (!value || value > std::uint32_t(count - column))
                return false;
            for (; value; --value)
                each(column++, runs);
            continue;
        }
        if (what == 1) {
            const auto by = std::int32_t(value >> 1 ^ (0 - (value & 1)));
            for (auto& run : runs)
                run.low += std::uint32_t(by), run.high += std::uint32_t(by);
        } else {
            if (value > 1024)
                return false;
            runs.assign(value, {});
            std::uint32_t end = 0;
            for (auto& run : runs) {
                std::uint32_t gap = 0, size = 0;
                if (!read(from, at, gap) || !read(from, at, size) || !read(from, at, run.area) || gap > RC_SPAN_MAX_HEIGHT || size > RC_SPAN_MAX_HEIGHT)
                    return false;
                run.low = end + gap, run.high = end = run.low + size;
            }
        }
        for (const auto& run : runs)
            if (run.low >= run.high || run.high > RC_SPAN_MAX_HEIGHT || run.area > 32)
                return false;
        each(column++, runs);
    }
    return at == from.size();
}
} // namespace

struct Builder::Work {
    std::vector<std::byte> ground, kept;
    std::int32_t groundBase = 0;
    bool keep = false;
    Recipe recipe;
    int x, z;
    std::vector<Triangle> triangles;
    std::vector<Mark> marks;
    Listener log;
    int stage = 0, width = 0, base = 0, tries = 0;
    std::size_t drawn = 0;
    std::vector<std::pair<std::uint8_t, std::uint16_t>> areas; // What each number in the voxels means: an area and a door.
    Held<rcHeightfield, rcFreeHeightField> field;
    Held<rcCompactHeightfield, rcFreeCompactHeightfield> open;
    Held<rcContourSet, rcFreeContourSet> outlines;
    Held<rcPolyMesh, rcFreePolyMesh> mesh;
    Held<rcPolyMeshDetail, rcFreePolyMeshDetail> heights;

    [[nodiscard]] double origin(int tile) const { return double(tile) * recipe.side * double(recipe.cell); }
    // The number for an area and a door, or 0 if there are too many.
    int number(std::uint8_t area, std::uint16_t door) {
        for (std::size_t i = 0; i < areas.size(); ++i)
            if (areas[i] == std::pair(area, door))
                return int(i) + 1;
        if (areas.size() >= 63)
            return 0;
        areas.emplace_back(area, door);
        return int(areas.size());
    }
    std::string gather() {
        // Metres from the corner of the tile, so that far away is as exact as near. In one order, whatever the caller's was.
        const float low = -float(recipe.edge) * recipe.cell, high = float(recipe.side + recipe.edge) * recipe.cell;
        float bottom = std::numeric_limits<float>::max(), top = -bottom;
        std::erase_if(triangles, [&](Triangle& t) {
            for (auto& p : t.points)
                p.x = float(double(p.x) - origin(x)), p.z = float(double(p.z) - origin(z));
            const auto& [a, b, c] = t.points;
            if (std::max({a.x, b.x, c.x}) < low || std::min({a.x, b.x, c.x}) > high || std::max({a.z, b.z, c.z}) < low || std::min({a.z, b.z, c.z}) > high)
                return true;
            if (std::min({a.x, b.x, c.x}) >= low && std::max({a.x, b.x, c.x}) <= high && std::min({a.z, b.z, c.z}) >= low && std::max({a.z, b.z, c.z}) <= high)
                bottom = std::min({bottom, a.y, b.y, c.y}), top = std::max({top, a.y, b.y, c.y});
            else
                reach(t.points, {low, low}, {high, high}, bottom, top);
            return false;
        });
        width = recipe.side + 2 * recipe.edge;
        std::vector<bool> used(64);
        if (!ground.empty()) {
            std::uint32_t floor = RC_SPAN_MAX_HEIGHT, roof = 0;
            const bool fine = columns(ground, width * width, groundBase, [&](int, std::span<const Run> runs) {
                for (const auto& run : runs)
                    used[run.area] = true, floor = std::min(floor, run.low), roof = std::max(roof, run.high);
            });
            if (!fine)
                return "its kept ground is damaged";
            if (floor > roof)
                ground.clear();
            else
                bottom = std::min(bottom, float((groundBase + double(floor) + .5) * double(recipe.rise))), top = std::max(top, float((groundBase + double(roof) - .5) * double(recipe.rise)));
        }
        if (bottom > top)
            return triangles.clear(), std::string();
        const double lowest = std::floor(double(bottom) / double(recipe.rise)) - 1, highest = std::ceil(double(top) / double(recipe.rise)) + 1;
        if (std::abs(lowest) > 1e9 || highest - lowest > RC_SPAN_MAX_HEIGHT) {
            char text[160];
            std::snprintf(text, sizeof text, "its ground goes from %.1f to %.1f m, and one tile can hold %.0f m", double(bottom), double(top), double(recipe.rise) * RC_SPAN_MAX_HEIGHT);
            return text;
        }
        base = int(lowest);
        for (auto& t : triangles) {
            for (auto& p : t.points)
                p.y = float(double(p.y) - double(base) * double(recipe.rise));
            const auto less = [](glm::vec3 a, glm::vec3 b) { return std::tie(a.x, a.z, a.y) < std::tie(b.x, b.z, b.y); };
            std::ranges::rotate(t.points, std::ranges::min_element(t.points, less));
        }
        detail::sort(triangles, [](const Triangle& a, const Triangle& b) {
            const auto key = [](const Triangle& t) {
                const auto& [p, q, r] = t.points;
                return std::tuple(-std::max({p.y, q.y, r.y}), p.x, p.z, p.y, q.x, q.z, q.y, r.x, r.z, r.y, t.area);
            };
            return key(a) < key(b);
        });
        for (int i = 1; i < 63; ++i) // The areas of triangles keep their numbers, so that the higher one wins where two meet.
            areas.emplace_back(std::uint8_t(i), std::uint16_t(0));
        for (const auto& t : triangles)
            used[std::min<std::size_t>(t.area, 63)] = true;
        int last = 1;
        for (int i = 1; i < 63; ++i)
            if (used[std::size_t(i)])
                last = i;
        areas.resize(std::size_t(last));
        field.it = rcAllocHeightfield();
        const float lowest3[3]{low, 0, low}, highest3[3]{high, float(highest - lowest) * recipe.rise, high};
        if (!field.it || !rcCreateHeightfield(&log, *field.it, width, width, lowest3, highest3, recipe.cell, recipe.rise))
            return "there is not enough memory";
        if (!ground.empty()) {
            bool fine = true;
            columns(ground, width * width, groundBase, [&](int column, std::span<const Run> runs) {
                for (const auto& run : runs)
                    fine = fine && rcAddSpan(&log, *field.it, column % width, column / width, std::uint16_t(int(run.low) + groundBase - base), std::uint16_t(int(run.high) + groundBase - base), std::uint8_t(run.area), recipe.step);
            });
            if (!fine)
                return "there is not enough memory";
        }
        return {};
    }
    std::string draw() {
        for (const auto end = std::min(drawn + 1024, triangles.size()); drawn < end; ++drawn) {
            const auto& [points, area] = triangles[drawn];
            const auto normal = glm::cross(points[1] - points[0], points[2] - points[0]);
            const float length = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
            const bool flat = area && normal.y > recipe.steep * length;
            if (!rcRasterizeTriangle(&log, &points[0].x, &points[1].x, &points[2].x, flat ? area : RC_NULL_AREA, *field.it, recipe.step))
                return "there is not enough memory";
        }
        return {};
    }
    // Whether the middle of a cell is in the mark, or up to `more` metres beside it.
    static bool inside(const Mark& mark, glm::vec2 at, float more) {
        if (mark.outline.empty()) {
            const auto d = at - mark.centre;
            return d.x * d.x + d.y * d.y <= (mark.radius + more) * (mark.radius + more);
        }
        for (std::size_t i = 0; i < mark.outline.size(); ++i) {
            const auto a = mark.outline[i], along = mark.outline[(i + 1) % mark.outline.size()] - a;
            if (cross(along, at - a) < -more * std::sqrt(along.x * along.x + along.y * along.y))
                return false;
        }
        return true;
    }
    // Where a body that stands does not fit, but one that crouches does. By span, and empty if nobody crouches.
    std::vector<bool> tight;
    std::string stamp(bool blocks) {
        auto& chf = *open.it;
        for (const auto& mark : marks) {
            if ((mark.area == 0 && !mark.door) != blocks)
                continue;
            glm::vec2 low(mark.centre - mark.radius), high(mark.centre + mark.radius);
            if (!mark.outline.empty()) {
                low = high = mark.outline.front();
                for (const auto p : mark.outline)
                    low = glm::min(low, p), high = glm::max(high, p);
            }
            // A thin door that stands at an angle has to close every cell that it touches.
            const float more = blocks ? recipe.cell * .5f : mark.door ? recipe.cell * .7072f : 0;
            const auto cellOf = [&](float at, int tile) { return int(std::floor(std::clamp((double(at) - origin(tile)) / double(recipe.cell) + recipe.edge, -1., double(width)))); };
            const int x0 = std::max(cellOf(low.x - more, x), 0), x1 = std::min(cellOf(high.x + more, x), width - 1);
            const int z0 = std::max(cellOf(low.y - more, z), 0), z1 = std::min(cellOf(high.y + more, z), width - 1);
            const auto voxelOf = [&](float at) { return std::clamp(double(at) / double(recipe.rise) - base, -1e6, 1e6); };
            // Under a block nobody fits who is taller than the gap. A zone is taken by those who stand in it.
            const int y0 = int(std::floor(voxelOf(mark.low))) - (blocks ? recipe.height : recipe.step), y1 = int(std::ceil(voxelOf(mark.high)));
            const int crawls = blocks && recipe.low ? int(std::floor(voxelOf(mark.low))) - recipe.low : y1; // Up to here one can crouch under it.
            int value = RC_NULL_AREA;
            for (int cz = z0; cz <= z1; ++cz)
                for (int cx = x0; cx <= x1; ++cx) {
                    const glm::vec2 at(float(origin(x) + (cx - recipe.edge + .5) * double(recipe.cell)), float(origin(z) + (cz - recipe.edge + .5) * double(recipe.cell)));
                    if (!inside(mark, at, more))
                        continue;
                    const auto& cell = chf.cells[cx + cz * width];
                    for (unsigned i = cell.index; i < cell.index + unsigned(cell.count); ++i)
                        if (chf.areas[i] != RC_NULL_AREA && int(chf.spans[i].y) > y0 && int(chf.spans[i].y) <= y1) {
                            if (!blocks) { // A door keeps the kind of its ground, and a zone the door in it.
                                const auto was = areas[std::size_t(chf.areas[i] - 1)];
                                if (value = mark.door ? number(was.first, mark.door) : number(mark.area, was.second); !value)
                                    return "it has more than 63 kinds of ground and doors";
                            }
                            if (blocks && recipe.low && int(chf.spans[i].y) <= crawls)
                                tight[i] = true;
                            else
                                chf.areas[i] = std::uint8_t(value);
                        }
                }
        }
        return {};
    }
    std::string openGround() {
        rcFilterLowHangingWalkableObstacles(&log, recipe.step, *field.it);
        const int least = recipe.low ? recipe.low : recipe.height;
        rcFilterLedgeSpans(&log, least, recipe.step, *field.it);
        rcFilterWalkableLowHeightSpans(&log, least, *field.it);
        for (int i = 0; i < width * width; ++i) {
            unsigned floors = 0;
            for (const auto* span = field.it->spans[i]; span; span = span->next)
                floors += span->area != RC_NULL_AREA;
            if (floors > 255)
                return "it has more than 255 floors above each other";
        }
        open.it = rcAllocCompactHeightfield();
        if (!open.it || !rcBuildCompactHeightfield(&log, least, recipe.step, *field.it, *open.it))
            return "there is not enough memory";
        field.clear();
        if (recipe.low)
            ceilings();
        if (auto why = stamp(true); !why.empty())
            return why;
        auto& chf = *open.it;
        const auto count = std::size_t(chf.spanCount);
        std::vector<std::uint8_t> before;
        if (recipe.low)
            before.assign(chf.areas, chf.areas + count);
        if (!rcErodeWalkableArea(&log, recipe.radius, chf))
            return "there is not enough memory";
        if (!recipe.low)
            return stamp(false);
        // Whoever stands keeps the distance from low ceilings that all keep from walls. What is left is where one crouches.
        const std::vector<std::uint8_t> can(chf.areas, chf.areas + count);
        for (std::size_t i = 0; i < count; ++i)
            chf.areas[i] = tight[i] ? std::uint8_t(RC_NULL_AREA) : before[i];
        if (!rcErodeWalkableArea(&log, recipe.radius, chf))
            return "there is not enough memory";
        for (std::size_t i = 0; i < count; ++i)
            tight[i] = can[i] != RC_NULL_AREA && chf.areas[i] == RC_NULL_AREA, chf.areas[i] = can[i];
        if (auto why = stamp(false); !why.empty())
            return why;
        for (std::size_t i = 0; i < count; ++i)
            if (tight[i]) {
                const auto was = areas[std::size_t(chf.areas[i] - 1)];
                const int value = number(std::uint8_t(was.first + crouch), was.second);
                if (!value)
                    return "it has more than 63 kinds of ground and doors";
                chf.areas[i] = std::uint8_t(value);
            }
        return {};
    }
    // Spans with too little room to stand, and those between which there is too little to walk upright.
    void ceilings() {
        const auto& chf = *open.it;
        tight.assign(std::size_t(chf.spanCount), false);
        for (int cz = 0; cz < width; ++cz)
            for (int cx = 0; cx < width; ++cx) {
                const auto& cell = chf.cells[cx + cz * width];
                for (unsigned i = cell.index; i < cell.index + unsigned(cell.count); ++i) {
                    const auto& s = chf.spans[i];
                    if (int(s.h) < recipe.height)
                        tight[i] = true;
                    for (int side = 0; side < 4; ++side)
                        if (rcGetCon(s, side) != RC_NOT_CONNECTED) {
                            const auto next = chf.cells[cx + rcGetDirOffsetX(side) + (cz + rcGetDirOffsetY(side)) * width].index + unsigned(rcGetCon(s, side));
                            const auto& other = chf.spans[next];
                            if (std::min(int(s.y) + int(s.h), int(other.y) + int(other.h)) - std::max(int(s.y), int(other.y)) < recipe.height)
                                tight[i] = tight[next] = true;
                        }
                }
            }
    }
    std::shared_ptr<const Tile> finish(std::string& why) const {
        const auto& pm = *mesh.it;
        const auto& dm = *heights.it;
        if (pm.npolys > int(tilePolygons)) {
            why = "it has " + std::to_string(pm.npolys) + " polygons, and " + std::to_string(tilePolygons) + " is the most. Use smaller tiles";
            return nullptr;
        }
        auto out = std::make_shared<Tile>();
        out->x = x, out->z = z, out->base = base;
        for (int i = 0; i < pm.nverts; ++i)
            out->points.push_back({pm.verts[i * 3], pm.verts[i * 3 + 1], pm.verts[i * 3 + 2]});
        for (int i = 0; i < pm.npolys; ++i) {
            const auto* p = &pm.polys[i * 2 * pm.nvp];
            Polygon polygon;
            while (polygon.count < pm.nvp && p[polygon.count] != RC_MESH_NULL_IDX)
                ++polygon.count;
            const int n = polygon.count;
            for (int k = 0; k < n; ++k) { // The other way around than in Recast.
                polygon.points[std::size_t(k)] = p[n - 1 - k];
                const auto beside = p[pm.nvp + (2 * n - 2 - k) % n];
                polygon.beside[std::size_t(k)] = beside == RC_MESH_NULL_IDX || (beside & 0x8000 && (beside & 0xf) == 0xf) ? wall : beside;
            }
            const auto [area, door] = areas[std::size_t(pm.areas[i] - 1)];
            polygon.area = std::uint8_t(area - 1), polygon.door = door;
            const auto* d = &dm.meshes[i * 4];
            polygon.firstExtra = std::uint32_t(out->extras.size()), polygon.firstTriangle = std::uint32_t(out->triangles.size());
            polygon.extras = std::uint16_t(d[1] - unsigned(n)), polygon.triangles = std::uint16_t(d[3]);
            for (unsigned k = unsigned(n); k < d[1]; ++k) {
                const auto* v = &dm.verts[(d[0] + k) * 3];
                out->extras.emplace_back(v[0], v[1] - 1.5f * recipe.rise, v[2]); // Recast is up to two voxels too high.
            }
            for (unsigned k = 0; k < d[3]; ++k) {
                const auto* t = &dm.tris[(d[2] + k) * 4];
                std::array<std::uint8_t, 4> corner{};
                for (unsigned c = 0; c < 3; ++c)
                    corner[c] = t[2 - c] < n ? std::uint8_t(n - 1 - t[2 - c]) : t[2 - c];
                out->triangles.push_back(corner);
            }
            out->polygons.push_back(polygon);
        }
        std::vector<std::uint16_t> stack; // Pieces.
        std::vector<bool> seen(out->polygons.size());
        for (std::size_t i = 0; i < seen.size(); ++i) {
            if (seen[i])
                continue;
            seen[i] = true, stack.assign(1, std::uint16_t(i));
            while (!stack.empty()) {
                auto& polygon = out->polygons[stack.back()];
                stack.pop_back(), polygon.piece = out->pieces;
                for (int k = 0; k < polygon.count; ++k)
                    if (const auto next = polygon.beside[std::size_t(k)]; next < border && !seen[next] && out->polygons[next].area == polygon.area && out->polygons[next].door == polygon.door)
                        seen[next] = true, stack.push_back(next);
            }
            ++out->pieces;
        }
        return out;
    }
    // A line of sight could run around in a polygon that is not.
    bool convex() const {
        const auto& pm = *mesh.it;
        for (int i = 0; i < pm.npolys; ++i) {
            const auto* polygon = pm.polys + i * pm.nvp * 2;
            int count = 0;
            while (count < pm.nvp && polygon[count] != RC_MESH_NULL_IDX)
                ++count;
            const auto at = [&](int k) { return pm.verts + polygon[k % count] * 3; };
            for (int k = 0; k < count; ++k)
                if (const auto *a = at(k), *b = at(k + 1), *c = at(k + 2); (b[0] - a[0]) * (c[2] - b[2]) > (b[2] - a[2]) * (c[0] - b[0]))
                    return false;
        }
        return true;
    }
    // Empty, or why it cannot be. Goes on to the next stage.
    std::string next(std::shared_ptr<const Tile>& tile) {
        const auto said = [&](bool worked) { return worked && log.first.empty() ? std::string() : log.first.empty() ? std::string("there is not enough memory") : log.first; };
        switch (stage++) {
        case 0: return gather();
        case 1: {
            auto why = draw();
            stage = drawn < triangles.size() ? 1 : 2;
            if (stage == 2 && keep)
                kept = columns(*field.it, base);
            return why;
        }
        case 2:
            triangles = {};
            return openGround();
        case 3: return said(rcBuildLayerRegions(&log, *open.it, recipe.edge, recipe.smallest));
        case 4: {
            outlines.it = rcAllocContourSet();
            // An outline that crosses itself, loses a hole or gives a polygon that bends inwards is drawn again with every cell in it.
            const bool fine = outlines.it && rcBuildContours(&log, *open.it, tries ? 0.f : recipe.outline, recipe.longest, *outlines.it, RC_CONTOUR_TESS_WALL_EDGES | RC_CONTOUR_TESS_HEIGHT_ERROR, recipe.outlineHeight);
            return said(fine);
        }
        case 5:
            mesh.it = rcAllocPolyMesh();
            if (!outlines.it->nconts)
                return {};
            if (auto why = said(mesh.it && rcBuildPolyMesh(&log, *outlines.it, corners, *mesh.it)); !why.empty())
                return why;
            return tries || convex() ? std::string() : std::string("a polygon bends inwards");
        case 6:
            heights.it = rcAllocPolyMeshDetail();
            return !mesh.it->npolys ? std::string() : said(heights.it && rcBuildPolyMeshDetail(&log, *mesh.it, *open.it, recipe.samples * recipe.cell, recipe.sampleError * recipe.rise, *heights.it));
        default: {
            std::string why;
            tile = finish(why);
            return why;
        }
        }
    }
};

Builder::Builder(const Recipe& recipe, int x, int z, std::vector<Triangle> triangles, std::vector<Mark> marks, std::vector<std::byte> ground, bool keep) : work(std::make_unique<Work>()) {
    work->ground = std::move(ground), work->keep = keep;
    work->recipe = recipe, work->x = x, work->z = z, work->triangles = std::move(triangles), work->marks = std::move(marks);
}
Builder::~Builder() = default;
Builder::Builder(Builder&&) noexcept = default;

bool Builder::step() {
    if (!work)
        return true;
    auto why = work->next(made);
    if (!why.empty() && (work->stage == 5 || work->stage == 6) && !work->tries++) { // From the outlines on, once more.
        work->log.first.clear(), work->outlines.clear(), work->mesh.clear(), work->stage = 4;
        return false;
    }
    if (why.empty() && work->stage == 1 && !work->field.it) { // Nothing here.
        auto empty = std::make_shared<Tile>();
        empty->x = work->x, empty->z = work->z;
        made = std::move(empty);
    }
    if (!why.empty())
        problem = std::move(why), made = nullptr;
    if (made || !problem.empty())
        kept = std::move(work->kept), work.reset();
    return !work;
}
} // namespace engine::navigation::detail
