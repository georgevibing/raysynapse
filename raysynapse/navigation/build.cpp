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
#include <unordered_map>
#include <utility>

namespace raysynapse::navigation::detail {
using namespace recast;
namespace {
// Keeps the first error that Recast logs.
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
// The lowest and the highest point of a triangle over a square.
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
// Delta encoding of the columns of a tile: each is stored as the difference from the one before it.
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
        // Metres from the corner of the tile, so that the precision does not depend on the distance from the origin. Sorted, so
        // that the order of the caller has no effect.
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
    // Per span: only a crouched body fits. Empty if the body does not crouch.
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
            // A block also takes the ground below it where the body does not fit. A zone includes the ground up to
            // a step below it.
            const int y0 = int(std::floor(voxelOf(mark.low))) - (blocks ? recipe.height : recipe.step), y1 = int(std::ceil(voxelOf(mark.high)));
            const int crawls = blocks && recipe.low ? int(std::floor(voxelOf(mark.low))) - recipe.low : y1; // Up to here there is room to crouch below it.
            const bool solid = recipe.farthest && (blocks || mark.door);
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
                    if (solid && !fill(cx + cz * width, voxelOf(mark.low), voxelOf(mark.high)))
                        return "there is not enough memory";
                }
        }
        return {};
    }
    // Obstacles and doors block jumps.
    bool fill(int column, double low, double high) {
        const int from = int(std::clamp(std::floor(low), 0., double(RC_SPAN_MAX_HEIGHT - 1))), to = int(std::clamp(std::ceil(high), double(from + 1), double(RC_SPAN_MAX_HEIGHT)));
        return high <= 0 || low >= RC_SPAN_MAX_HEIGHT || rcAddSpan(&log, *field.it, column % width, column / width, std::uint16_t(from), std::uint16_t(to), RC_NULL_AREA, 0);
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
        if (!recipe.farthest)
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
        // At low ceilings the ground to stand on is reduced by the radius, as at walls. The remainder is ground to crouch on.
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
    // Marks spans that are too low to stand in, and those with too little height between neighbours to walk upright.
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
    std::shared_ptr<Tile> finish(std::string& why) const {
        const auto& pm = *mesh.it;
        const auto& dm = *heights.it;
        if (pm.npolys > int(tilePolygons)) {
            why = "it has " + std::to_string(pm.npolys) + " polygons. The maximum is " + std::to_string(tilePolygons) + ". Use a smaller Settings::tile";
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
            for (int k = 0; k < n; ++k) { // In the opposite order to Recast.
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
                out->extras.emplace_back(v[0], v[1] - 1.5f * recipe.rise, v[2]); // Heights of Recast are up to two voxels too high.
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
    // ---- Jumps ----
    // Candidate for a jump from a sample of an edge. It starts `back` cells inside of the edge and goes `far` cells from there,
    // with its highest point `top` voxels above the higher end.
    struct Try {
        float back = 0, far = 0;
        int top = 0;
    };
    struct Landing {
        int at = 0, to = 0; // The heights of both ends.
    };
    std::shared_ptr<Tile> draft;
    std::size_t edge = 0; // The next one to look at: a polygon and its side.
    std::vector<std::array<float, 3>> disc; // Cells under the body, and the height of its rounded end above each of them.
    std::size_t looked = 0; // Cells tested, which limits the work of a step.
    bool blocked = false, above = false; // The last curve was stopped: at the feet while going up, or at the head.

    // Calls `each` with the ground in a column where one can stand upright.
    template <class T> void grounds(glm::vec2 at, T&& each) const {
        const int cx = int(std::floor(at.x)), cz = int(std::floor(at.y));
        if (cx < 0 || cz < 0 || cx >= width || cz >= width)
            return;
        const auto& cell = open.it->cells[cx + cz * width];
        for (unsigned i = cell.index; i < cell.index + unsigned(cell.count); ++i)
            if (open.it->areas[i] != RC_NULL_AREA && (tight.empty() || !tight[i]))
                each(int(open.it->spans[i].y));
    }
    [[nodiscard]] int groundNear(glm::vec2 at, int y, int within) const { // Or `none`.
        int best = none;
        grounds(at, [&](int here) {
            if (std::abs(here - y) <= within && std::abs(here - y) < std::abs(best - y))
                best = here;
        });
        return best;
    }
    static constexpr int none = -1 << 20;
    // Whether the body fits along the curve. Close to both ends the ground may rise by a step.
    bool clears(glm::vec2 from, glm::vec2 way, float far, int low, int high, int top) {
        const float up = float(std::max(low, high) + top - low), by = float(high - low);
        const float b = 2 * (up + std::sqrt(up * (up - by))), c = b - by;
        const int steps = std::max(int(far), int((up + up - by) / float(recipe.height) * 2)) + 1;
        for (int i = 0; i <= steps; ++i) {
            const float t = float(i) / float(steps), gone = far * t;
            const auto at = from + way * gone;
            const float foot = float(low) + (b - c * t) * t;
            const float slack = gone < float(recipe.radius) || far - gone < float(recipe.radius) ? float(recipe.step) : 1;
            const int cx = int(std::floor(at.x)), cz = int(std::floor(at.y));
            for (const auto& [offX, offZ, round] : disc) {
                const int px = cx + int(offX), pz = cz + int(offZ);
                if (px < 0 || pz < 0 || px >= width || pz >= width)
                    return false;
                ++looked;
                for (const auto* span = field.it->spans[px + pz * width]; span && float(span->smin) < foot + float(recipe.height); span = span->next)
                    if (float(span->smax) > foot + round + slack)
                        return above = float(span->smin) > foot + float(recipe.height) * .5f, blocked = !above && 2 * c * t < b, false;
            }
        }
        return true;
    }
    // Whether the way on foot between two places is no longer than so many cells. A* over the spans.
    std::vector<std::pair<float, unsigned>> open_; // A heap of spans by the lowest possible total cost.
    std::unordered_map<unsigned, std::pair<float, glm::ivec2>> walked;
    bool walks(glm::vec2 from, int yFrom, glm::vec2 to, int yTo, float most) {
        const auto& chf = *open.it;
        const auto spanAt = [&](glm::ivec2 c, int y) {
            unsigned best = ~0u;
            if (c.x >= 0 && c.y >= 0 && c.x < width && c.y < width)
                for (unsigned i = chf.cells[c.x + c.y * width].index, end = i + unsigned(chf.cells[c.x + c.y * width].count); i < end; ++i)
                    if (chf.areas[i] != RC_NULL_AREA && std::abs(int(chf.spans[i].y) - y) <= recipe.step)
                        best = i;
            return best;
        };
        const glm::ivec2 a(int(std::floor(from.x)), int(std::floor(from.y))), b(int(std::floor(to.x)), int(std::floor(to.y)));
        const auto first = spanAt(a, yFrom), last = spanAt(b, yTo);
        if (first == ~0u || last == ~0u)
            return false;
        const auto left = [&](glm::ivec2 c) { // Octile distance.
            const float dx = float(std::abs(c.x - b.x)), dz = float(std::abs(c.y - b.y));
            return std::max(dx, dz) + .414f * std::min(dx, dz);
        };
        open_.clear(), walked.clear();
        const auto reach_ = [&](unsigned span, glm::ivec2 c, float cost) {
            const float whole = cost + left(c);
            if (whole > most)
                return;
            const auto [at, fresh] = walked.try_emplace(span, cost, c);
            if (!fresh && at->second.first <= cost)
                return;
            at->second.first = cost;
            open_.emplace_back(-whole, span), std::ranges::push_heap(open_);
        };
        reach_(first, a, 0);
        while (!open_.empty()) {
            const auto [whole, span] = open_.front();
            std::ranges::pop_heap(open_), open_.pop_back();
            if (span == last)
                return true;
            const auto [cost, c] = walked.at(span);
            if (-whole > cost + left(c) + 1e-3f)
                continue;
            ++looked;
            const auto next = [&](unsigned at, glm::ivec2 where, int side) -> unsigned { // The span beside it, or none.
                const auto& s = chf.spans[at];
                if (rcGetCon(s, side) == RC_NOT_CONNECTED)
                    return ~0u;
                const auto to_ = chf.cells[where.x + rcGetDirOffsetX(side) + (where.y + rcGetDirOffsetY(side)) * width].index + unsigned(rcGetCon(s, side));
                return chf.areas[to_] == RC_NULL_AREA ? ~0u : to_;
            };
            for (int side = 0; side < 4; ++side)
                if (const auto one = next(span, c, side); one != ~0u) {
                    const glm::ivec2 here(c.x + rcGetDirOffsetX(side), c.y + rcGetDirOffsetY(side));
                    reach_(one, here, cost + 1);
                    if (const auto two = next(one, here, (side + 1) & 3); two != ~0u)
                        reach_(two, {here.x + rcGetDirOffsetX((side + 1) & 3), here.y + rcGetDirOffsetY((side + 1) & 3)}, cost + 1.414f);
                }
        }
        return false;
    }
    // Finds the jumps from an edge, at a right angle to it.
    void leave(glm::vec2 a, glm::vec2 b, float yA, float yB) {
        const auto along = b - a;
        const float size = std::sqrt(along.x * along.x + along.y * along.y);
        if (!(size > 0))
            return;
        const glm::vec2 out(along.y / size, -along.x / size);
        const float spacing = std::max(1.f, float(recipe.radius) * .5f);
        const int count = std::max(1, int(size / spacing)), reachDown = std::max(int(1 / recipe.cell), 1);
        const int most = std::max(recipe.up, int(float(recipe.across) * recipe.cell / recipe.rise / 4)) + recipe.step;
        const auto place = [&](int i) { return a + along * ((float(i) + .5f) / float(count)); };
        std::vector<int> start(std::size_t(count), none);
        for (int i = 0; i < count; ++i) {
            const auto at = place(i);
            const int y = groundNear(at - out * .5f, int(yA + (yB - yA) * ((float(i) + .5f) / float(count))), recipe.step + 4);
            if (y == none || groundNear(at + out * 1.5f, y, recipe.step) != none)
                continue; // It goes on there, and only the outline ends.
            const auto front = at + out * float(recipe.radius + 1);
            const int cx = int(std::floor(front.x)), cz = int(std::floor(front.y));
            bool high = cx < 0 || cz < 0 || cx >= width || cz >= width;
            if (!high)
                for (const auto* span = field.it->spans[cx + cz * width]; span; span = span->next)
                    high |= int(span->smin) < y + recipe.height && int(span->smax) > y + most + int(float(recipe.radius) * recipe.cell / recipe.rise);
            if (!high)
                start[std::size_t(i)] = y;
        }
        // The two heights of a jump from a sample, if it is one.
        const auto test = [&](int i, const Try& t, int like, Landing& on) {
            on.at = groundNear(place(i) - out * (t.back + .5f), start[std::size_t(i)], recipe.step);
            on.to = groundNear(place(i) + out * (t.far - t.back), like, recipe.step);
            return on.at != none && on.to != none && clears(place(i) - out * t.back, out, t.far, on.at, on.to, t.top);
        };
        const auto look = [&](int i, bool falls, Try& best, Landing& on) {
            const int y = start[std::size_t(i)];
            struct Goal {
                float cost, far;
                int to;
            };
            std::vector<Goal> goals;
            struct Begins { // Ground that is met on the way out: where it began, and how far and how high it is by now.
                int first, last, to;
            };
            std::vector<Begins> begun;
            for (int far = 2 * recipe.radius - 1; far <= recipe.farthest; ++far)
                grounds(place(i) + out * float(far), [&](int to) {
                    const int by = to - y;
                    if ((by < -recipe.step) != falls || (falls ? -by > recipe.down : by > std::max(recipe.up, recipe.step)))
                        return;
                    auto same = std::ranges::find_if(begun, [&](const Begins& g) { return far - g.last <= 1 && std::abs(g.to - to) <= recipe.step; });
                    if (same == begun.end())
                        same = begun.insert(same, {far, far, to});
                    same->last = far, same->to = to;
                    const int over = falls ? std::max(recipe.across, std::min(reachDown, int(float(-by) * recipe.rise / recipe.cell / 2))) : recipe.across;
                    if (same->first > 2 * recipe.radius + over + 1 || far > 2 * recipe.radius + over + 3) // The gap, and some cells to land on.
                        return;
                    // Prefers places that have ground on both sides over those at the edge of it.
                    const bool narrow = groundNear(place(i) + out * float(far + 2), to, recipe.step) == none || groundNear(place(i) + out * float(far - 2), to, recipe.step) == none;
                    // Approximate height that the feet need to clear the ledge.
                    const float hop = falls ? float(recipe.radius * recipe.radius) * float(-by) * recipe.rise / recipe.cell / (float(far) * std::max(float(far - 2 * recipe.radius), .5f)) : 0;
                    goals.push_back({float(far) + 2 * hop + (narrow ? 3.f : 0.f), float(far), to});
                });
            detail::sort(goals, [](const Goal& p, const Goal& q) { return p.cost != q.cost ? p.cost < q.cost : p.to > q.to; });
            if (goals.size() > 12)
                goals.resize(12);
            float shut = 1e9f; // From here on every curve would hit the same obstacle, since a wider one goes up more slowly.
            for (const auto& goal : goals)
                for (int back = 0; back <= (falls ? 0 : 2) && goal.far < shut; ++back) {
                    Try t{float(back * recipe.radius), goal.far + float(back * recipe.radius), 0};
                    // The speed of the run-up is limited, so a wide jump goes higher. In voxels.
                    const float by = float(goal.to - y), q = t.far * recipe.cell / recipe.run / std::sqrt(2 * recipe.rise / 9.81f), root = (q + by / q) * .5f;
                    const float least = root > 0 && (by <= 0 || q * q > by) ? root * root : std::max(by, 0.f);
                    const int first = int(std::min(std::ceil(least - std::max(by, 0.f)), float(most))), rest = std::max(most - std::max(goal.to - y, 0), first);
                    const auto with = [&](int top) { return t.top = top, blocked = above = false, test(i, t, goal.to, on); };
                    if (with(first))
                        return best = t, true;
                    const bool can = rest > first && with(rest);
                    if (!can && !above) { // Not even the highest curve is free.
                        if (blocked && back == (falls ? 0 : 2))
                            shut = goal.far;
                        continue;
                    }
                    const auto high = on;
                    for (int more = 2; first + more < rest; more *= 2) // Looks for a low curve, in growing steps.
                        if (with(first + more))
                            return best = t, true;
                    if (can)
                        return t.top = rest, on = high, best = t, true;
                }
            return false;
        };
        for (const bool falls : {false, true}) {
            if (falls ? !recipe.down : !recipe.across && !recipe.up)
                continue;
            std::vector<std::pair<int, int>> todo{{0, count}};
            while (!todo.empty()) {
                const auto [first, end] = todo.back();
                todo.pop_back();
                if (first >= end)
                    continue;
                const int middle = (first + end) / 2;
                Try t;
                Landing on;
                if (start[std::size_t(middle)] == none || !look(middle, falls, t, on)) {
                    todo.emplace_back(first, middle), todo.emplace_back(middle + 1, end);
                    continue;
                }
                std::array<int, 2> last{middle, middle};
                std::array<Landing, 2> at{on, on};
                for (const int side : {0, 1})
                    for (int i = middle + (side ? 1 : -1); i >= first && i < end && start[std::size_t(i)] != none; i += side ? 1 : -1) {
                        Landing next;
                        if (!test(i, t, at[std::size_t(side)].to, next))
                            break;
                        last[std::size_t(side)] = i, at[std::size_t(side)] = next;
                    }
                Jump jump;
                for (std::size_t side = 0; side < 2; ++side) {
                    const auto metres = [&](glm::vec2 p, int y) { return glm::vec3((p.x - float(recipe.edge)) * recipe.cell, (float(y) - .5f) * recipe.rise, (p.y - float(recipe.edge)) * recipe.cell); };
                    jump.from[side] = metres(place(last[side]) - out * t.back, at[side].at), jump.to[side] = metres(place(last[side]) + out * (t.far - t.back), at[side].to);
                }
                jump.top = float(t.top) * recipe.rise;
                // Left out if walking between both ends takes no longer.
                if (const auto seconds = secondsOf(jump.from[0], jump.to[0], jump.top); !walks(place(middle) - out * (t.back + .5f), on.at, place(middle) + out * (t.far - t.back), on.to, seconds * recipe.walk / recipe.cell))
                    draft->jumps.push_back(jump);
                todo.emplace_back(first, last[0]), todo.emplace_back(last[1] + 1, end);
            }
        }
    }
    // Continues with some of the edges. True when all are done.
    bool leap() {
        if (disc.empty())
            for (int cz = -recipe.radius; cz <= recipe.radius; ++cz)
                for (int cx = -recipe.radius; cx <= recipe.radius; ++cx)
                    if (const int off = cx * cx + cz * cz, all = recipe.radius * recipe.radius; off <= all)
                        disc.push_back({float(cx), float(cz), (float(recipe.radius) - std::sqrt(float(all - off))) * recipe.cell / recipe.rise});
        looked = 0;
        for (; edge < draft->polygons.size() * corners && looked < 60000; ++edge) {
            const auto& polygon = draft->polygons[edge / corners];
            const auto side = edge % corners;
            if (side >= polygon.count || polygon.area >= crouch || (polygon.beside[side] != wall && polygon.beside[side] < border))
                continue;
            const auto a = draft->points[polygon.points[side]], b = draft->points[polygon.points[(side + 1) % polygon.count]];
            const auto cells = [&](Point p) { return glm::vec2(float(p.x + recipe.edge), float(p.z + recipe.edge)); };
            leave(cells(a), cells(b), float(a.y), float(b.y));
        }
        return edge >= draft->polygons.size() * corners;
    }
    // The queries need convex polygons. In others a line of sight could run in a circle.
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
    // Runs the next stage. Returns nothing, or the reason why it has failed.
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
            // An outline that intersects itself, loses a hole or gives a concave polygon is built again without simplification.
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
        case 7: {
            std::string why;
            draft = finish(why);
            if (!recipe.farthest || !draft || draft->polygons.empty())
                tile = std::move(draft);
            return why;
        }
        default:
            if (leap())
                tile = std::move(draft);
            return {};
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
    if (!why.empty() && (work->stage == 5 || work->stage == 6) && !work->tries++) { // Once more, from the outlines on.
        work->log.first.clear(), work->outlines.clear(), work->mesh.clear(), work->stage = 4;
        return false;
    }
    if (why.empty() && work->stage == 1 && !work->field.it) { // The tile is empty.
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
} // namespace raysynapse::navigation::detail
