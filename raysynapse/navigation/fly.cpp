#include "air.hpp"

#include <raysynapse/render/debug.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

// Route search through a volume. A node is a free cube, or the connected free cells of a block of 4, so that no gap is
// missed and single cells are not searched. Each node stores the last corner with a line of sight to its point of entry, as
// in Lazy Theta* (Nash, Koenig and Tovey 2010). The result has few corners, and pull() moves them until the route is tight
// around the obstacles.
namespace raysynapse::navigation {
namespace detail {
namespace {
constexpr double thin = 1e-4, beside = .05; // Cells. A line keeps `thin` from edges, and new corners `beside` from walls.
double length3(glm::dvec3 a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
double dot3(glm::dvec3 a, glm::dvec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
glm::ivec3 cellIn(std::uint64_t bits) { // The lowest one.
    const int i = std::countr_zero(bits);
    return {i & 3, i >> 2 & 3, i >> 4};
}
} // namespace

Trace Air::trace(glm::dvec3 a, glm::dvec3 b, bool bare) const {
    const auto d = b - a;
    std::array<double, 3> per; // Of the line, for each cell along an axis.
    for (int k = 0; k < 3; ++k)
        per[std::size_t(k)] = d[k] != 0 ? 1 / d[k] : 0;
    auto v = cellOf(a);
    double t = 0;
    int side = 0;
    Look look_{*this, bare};
    for (int steps = 0; steps < 1000000; ++steps) {
        const auto seen = look_.see(v);
        auto low = seen.low;
        int size = seen.size;
        if (seen.free != whole) {
            if (!(seen.free >> within4(v) & 1))
                return {true, t, side};
            low = v, size = 1;
        }
        std::array<double, 3> out;
        int axis = 0;
        for (int k = 0; k < 3; ++k) {
            const auto i = std::size_t(k);
            out[i] = d[k] > 0 ? (low[k] + size - a[k]) * per[i] : d[k] < 0 ? (low[k] - a[k]) * per[i] : 1e30;
            if (out[i] < out[std::size_t(axis)])
                axis = k;
        }
        const double leave = std::max(out[std::size_t(axis)], t);
        if (leave >= 1)
            return {};
        auto next = cellOf(a + d * leave);
        for (int k = 0; k < 3; ++k)
            next[k] = std::clamp(next[k], low[k], low[k] + size - 1);
        const auto beyond = [&](int k) { return d[k] > 0 ? low[k] + size : low[k] - 1; };
        for (int k = 0; k < 3; ++k) // Along an edge both sides of it have to be free.
            if (k != axis && d[k] != 0 && std::abs(d[k]) * (out[std::size_t(k)] - leave) < thin) {
                auto other = next;
                other[k] = beyond(k);
                if (!(look_.see(other).free >> within4(other) & 1))
                    return {true, leave, k * 2 + (d[k] > 0 ? 0 : 1)};
            }
        next[axis] = beyond(axis);
        v = next, t = leave, side = axis * 2 + (d[axis] > 0 ? 0 : 1);
    }
    return {true, t, side};
}

std::optional<glm::vec3> Air::nearest(glm::vec3 point, float within, std::uint32_t island, bool inSight) const {
    const auto p = local(point);
    const double cells = double(within) / double(skin.cell);
    for (int k = 0; k < 3; ++k)
        if (!(p[k] > -cells - 1 && p[k] < count[k] * double(cubeSide) + cells + 1))
            return std::nullopt;
    if (const auto v = cellOf(p); free(v) && (!island || islandAt(v) == island))
        return point;
    double best = cells * cells;
    std::optional<glm::dvec3> out;
    unsigned looks = 4096; // For `inSight`.
    const auto away = [&](glm::ivec3 low, int size) {
        const auto off = glm::max(glm::max(glm::dvec3(low) - p, p - glm::dvec3(low + size)), glm::dvec3(0));
        return dot3(off, off);
    };
    const auto take = [&](glm::ivec3 low, int size) {
        const auto at = glm::clamp(p, glm::dvec3(low) + beside, glm::dvec3(low + size) - beside);
        if (const double far = dot3(at - p, at - p); far <= best && (!inSight || (looks && looks-- && !trace(p, at, true).wall)))
            best = far, out = at;
    };
    std::vector<std::pair<double, std::uint32_t>> near;
    const auto look_ = [&](std::uint32_t at) {
        const auto& cube = cubes[at];
        if (!cube.cells || away(cube.key * cubeSide, cubeSide) > best)
            return;
        if (island && std::ranges::find(islands.begin() + std::ptrdiff_t(cube.firstPiece), islands.begin() + std::ptrdiff_t(cube.firstPiece + cube.cells->pieces), island) == islands.begin() + std::ptrdiff_t(cube.firstPiece + cube.cells->pieces))
            return;
        near.emplace_back(away(cube.key * cubeSide, cubeSide), at);
    };
    glm::ivec3 from, to;
    double box = 1;
    for (int k = 0; k < 3; ++k)
        from[k] = int(std::clamp(std::floor((p[k] - cells) / cubeSide), 0., double(count[k]))), to[k] = int(std::clamp(std::floor((p[k] + cells) / cubeSide), -1., count[k] - 1.)), box *= to[k] - from[k] + 1;
    if (box > double(cubes.size()))
        for (std::uint32_t i = 0; i < cubes.size(); ++i)
            look_(i);
    else
        for (int z = from.z; z <= to.z; ++z)
            for (int y = from.y; y <= to.y; ++y)
                for (int x = from.x; x <= to.x; ++x)
                    if (const auto at = grid[placeOf({x, y, z})]; at != nobody)
                        look_(at);
    detail::sort(near);
    for (const auto& [far, at] : near) {
        if (far > best)
            break;
        const auto& cube = cubes[at];
        const auto& c = *cube.cells;
        const auto fits = [&](std::uint8_t piece) { return piece < noPiece && (!island || islands[cube.firstPiece + piece] == island); };
        const auto corner = cube.key * cubeSide;
        for (int t = 0; t < 64; ++t) {
            const auto low = corner + glm::ivec3(t & 3, t >> 2 & 3, t >> 4) * 16;
            const auto code = c.top[std::size_t(t)];
            if (code == solid || away(low, 16) > best)
                continue;
            if (code >= open) {
                if (fits(c.topPiece[std::size_t(t)]))
                    take(low, 16);
                continue;
            }
            for (int n = 0; n < 64; ++n) {
                const auto here = low + glm::ivec3(n & 3, n >> 2 & 3, n >> 4) * 4;
                const auto inner = c.nodes[code][std::size_t(n)];
                if (inner == solid || away(here, 4) > best)
                    continue;
                if (inner >= open) {
                    if (fits(c.nodePiece[code][std::size_t(n)]))
                        take(here, 4);
                    continue;
                }
                for (auto rest = c.leaves[inner]; rest;) {
                    const auto part = c.leafPiece[inner] == severalPieces ? flood(lowest(rest), c.leaves[inner]) : rest;
                    if (fits(c.pieceIn(inner, part)))
                        for (auto bits = part; bits; bits &= bits - 1)
                            take(here + cellIn(bits), 1);
                    rest &= ~part;
                }
            }
        }
    }
    return out ? std::optional(global(*out)) : std::nullopt;
}

std::pair<glm::vec3, bool> Air::wayOut(glm::vec3 at) const {
    const auto any = nearest(at, 1000);
    if (!any || !free(cellOf(local(at)), true))
        return {any.value_or(at), false};
    if (!trace(local(at), local(*any), true).wall)
        return {*any, true};
    const auto seen = nearest(at, length(*any - at) * 4 + 2, 0, true); // It is further, and on this side of the wall.
    return {seen.value_or(*any), seen.has_value()};
}

glm::vec3 Air::slide(glm::vec3 from, glm::vec3 to, bool bare) const {
    auto a = local(from), b = local(to);
    if (!free(cellOf(a), bare))
        return from;
    const auto end = [&](glm::dvec3 p) { // The result is checked again after rounding, so that it is surely free.
        for (const double back : {0., .01, .1})
            if (const auto out = global(p + (a - p) * back); free(cellOf(local(out)), bare))
                return out;
        return from;
    };
    for (int turns = 0; turns < 4; ++turns) {
        const auto hit = trace(a, b, bare);
        if (!hit.wall)
            return end(b);
        const int axis = hit.side >> 1;
        const double in = hit.side & 1 ? 1 : -1;
        auto at = a + (b - a) * hit.t;
        at[axis] = std::round(at[axis]) + in * beside; // Walls are borders of cells.
        if (trace(a, at, bare).wall) // In a corner.
            break;
        a = at, b[axis] = at[axis];
    }
    return end(a);
}

// ---- The search ----
void FlightScratch::clear() {
    stops.clear(), heaps[0].clear(), heaps[1].clear(), used = 0, met = 1e300;
    if (!++stamp)
        std::ranges::fill(table, Best()), stamp = 1;
}
FlightScratch::Best& FlightScratch::best(std::uint64_t key) {
    if (used * 2 > table.size()) {
        std::vector<Best> old(table.size() * 2);
        std::swap(old, table), used = 0;
        for (const auto& one : old)
            if (one.stamp == stamp)
                best(one.key) = one;
    }
    auto at = std::size_t(key * 0x9e3779b97f4a7c15ull >> 20) & (table.size() - 1);
    while (table[at].stamp == stamp && table[at].key != key)
        at = (at + 1) & (table.size() - 1);
    if (table[at].stamp != stamp)
        table[at] = {key, 1e300, nobody, stamp}, ++used;
    return table[at];
}
namespace {
constexpr std::uint64_t otherEnd = 1ull << 63;
std::uint64_t nameOf(const Stop& s) { return (s.end ? otherEnd : 0) | std::uint64_t(s.low.x >> 2) << 42 | std::uint64_t(s.low.y >> 2) << 24 | std::uint64_t(s.low.z >> 2) << 6 | std::uint64_t(std::countr_zero(s.part)); }
void stand(const Air& air, Stop& stop, glm::ivec3 v) { // Sets the cube or the block around a free cell.
    const auto seen = air.see(v);
    stop.low = seen.low, stop.size = seen.size, stop.part = seen.free == whole ? whole : flood(1ull << within4(v), seen.free);
}
} // namespace
void Air::begin(Flight& flight) const {
    flight.begun = true, flight.open = false, flight.changes = changes;
    auto& out = flight.out;
    out.corners.clear(), out.length = 0, out.is = Is::none;
    const auto start = nearest(flight.from, flight.within);
    if (!start)
        return;
    const auto island = islandAt(cellOf(local(*start)));
    auto goal = nearest(flight.wish, flight.within, island);
    flight.whole = goal && !apart(flight.wish, *goal);
    if (!goal)
        goal = nearest(flight.wish, 1e9f, island);
    out.is = flight.whole ? Is::complete : Is::ends;
    if (!flight.whole && missing(flight.wish, island))
        out.is = Is::notLoaded;
    out.corners = {*start, goal.value_or(*start)};
    flight.to = out.corners[1];
    if (clear(out.corners[0], out.corners[1]))
        return;
    if (!flight.scratch) {
        const std::scoped_lock hold(lock);
        if (scratches.empty())
            flight.scratch = std::make_unique<FlightScratch>();
        else
            flight.scratch = std::move(scratches.back()), scratches.pop_back();
    }
    flight.open = true;
    auto& s = *flight.scratch;
    s.clear();
    for (std::uint8_t end = 0; end < 2; ++end) {
        Stop stop;
        stop.at = local(out.corners[end]), stop.root = end, stop.seen = true, stop.end = end;
        stand(*this, stop, cellOf(stop.at));
        s.stops.push_back(stop), s.heaps[end].emplace_back(0, ~std::uint32_t(end));
    }
}
bool Air::search(Flight& flight, unsigned most) const {
    if (!flight.begun)
        begin(flight);
    if (!flight.open)
        return true;
    auto& s = *flight.scratch;
    Look look_{*this};
    const auto push = [&](Stop& stop, std::uint64_t key) {
        stop.f = stop.g + length3(s.stops[stop.end ^ 1].at - stop.at) * eager;
        auto& best = s.best(key);
        if (stop.f >= best.f || stop.f >= s.met)
            return;
        best.f = stop.f;
        auto& heap = s.heaps[stop.end];
        heap.emplace_back(-stop.f, ~std::uint32_t(s.stops.size())), std::ranges::push_heap(heap);
        s.stops.push_back(stop);
    };
    const auto enough = flight.out.searched + std::uint64_t(most);
    for (;;) {
        // Expands the side with the smaller heap. From inside a building that side leaves it before
        // the other looks for an entrance.
        const std::uint8_t which = s.heaps[1].size() < s.heaps[0].size();
        auto& heap = s.heaps[which];
        if (heap.empty() || -heap.front().first >= s.met) {
            if (s.met < 1e300)
                return lay(flight), true;
            break;
        }
        if (flight.out.searched >= enough)
            return false;
        const auto index = ~heap.front().second;
        std::ranges::pop_heap(heap), heap.pop_back();
        auto n = s.stops[index];
        const auto key = nameOf(n);
        if (const double best = s.best(key).f; best < 0 || n.f > best)
            continue;
        if (!n.seen) { // Tested late, since most nodes are never expanded.
            n.seen = true;
            if (trace(s.stops[n.root].at, n.at).wall) {
                n.root = n.via, n.g = s.stops[n.via].g + length3(n.at - s.stops[n.via].at);
                s.best(key).f = 1e300, push(n, key);
                continue;
            }
            s.stops[index].seen = true;
        }
        ++flight.out.searched;
        s.best(key).f = -1, s.best(key).stop = index;
        if (const auto& other = s.best(key ^ otherEnd); other.f < 0) {
            const auto& m = s.stops[other.stop];
            if (const double all = n.g + length3(m.at - n.at) + m.g; all < s.met)
                s.met = all, s.both[which] = index, s.both[which ^ 1] = other.stop;
        }
        const auto root = s.stops[n.root];
        const auto goal = s.stops[which ^ 1].at;
        for (int side = 0; side < 6; ++side) {
            const int axis = side >> 1, u = (axis + 1) % 3, w = (axis + 2) % 3;
            const double plane = n.low[axis] + (side & 1 ? n.size : 0);
            const double before = std::abs(root.at[axis] - plane), after = std::abs(goal[axis] - plane), t = before + after > 0 ? before / (before + after) : .5;
            // On the straight line from the last corner to the goal, with both sides of the border unfolded into one plane.
            const double wantU = root.at[u] + (goal[u] - root.at[u]) * t, wantW = root.at[w] + (goal[w] - root.at[w]) * t;
            const auto enter = [&](const Seen& seen, std::uint64_t part, double lowU, double lowW, double wide) {
                Stop m;
                m.low = seen.low, m.size = seen.size, m.part = part, m.root = n.root, m.via = index, m.end = which;
                m.at[axis] = plane, m.at[u] = std::clamp(wantU, lowU + beside, lowU + wide - beside), m.at[w] = std::clamp(wantW, lowW + beside, lowW + wide - beside);
                m.g = root.g + length3(m.at - root.at);
                push(m, nameOf(m));
            };
            // Cells of a block that both sides share. The one nearest to that point is used.
            const auto squares = [&](const Seen& seen, std::uint64_t part, std::uint32_t shared) {
                const glm::ivec3 low(n.low.x & ~3, n.low.y & ~3, n.low.z & ~3);
                double best = 1e300;
                int nearest_ = 0;
                for (auto rest = shared; rest; rest &= rest - 1) {
                    const auto cell = cellIn(fromFace(rest & (~rest + 1), side));
                    const double du = std::max({low[u] + cell[u] - wantU, wantU - low[u] - cell[u] - 1, 0.}), dw = std::max({low[w] + cell[w] - wantW, wantW - low[w] - cell[w] - 1, 0.});
                    if (du * du + dw * dw < best)
                        best = du * du + dw * dw, nearest_ = std::countr_zero(rest);
                }
                const auto cell = cellIn(fromFace(1u << nearest_, side));
                enter(seen, part, low[u] + cell[u], low[w] + cell[w], 1);
            };
            glm::ivec3 v;
            v[axis] = side & 1 ? n.low[axis] + n.size : n.low[axis] - 1;
            const bool cells = n.part != whole;
            const auto mine = cells ? faceOf(n.part, side) : 0xffff;
            if (!mine)
                continue;
            for (v[w] = n.low[w]; v[w] < n.low[w] + n.size; v[w] += 4)
                for (v[u] = n.low[u]; v[u] < n.low[u] + n.size;) {
                    const auto seen = look_.see(v);
                    const int size = std::max(seen.size, 4);
                    const auto here = v;
                    v[u] = (v[u] & -size) + size;
                    if (!seen.free || (size < n.size && here[w] & (size - 1)))
                        continue; // The row before had it.
                    if (seen.free == whole) {
                        if (cells)
                            squares(seen, whole, mine);
                        else
                            size < n.size ? enter(seen, whole, seen.low[u], seen.low[w], size) : enter(seen, whole, n.low[u], n.low[w], n.size);
                        continue;
                    }
                    for (auto rest = faceOf(seen.free, side ^ 1) & mine; rest;) {
                        const auto part = flood(fromFace(rest & (~rest + 1), side ^ 1), seen.free);
                        const auto shared = faceOf(part, side ^ 1) & rest;
                        rest &= ~shared;
                        if (cells)
                            squares(seen, part, shared);
                        else { // The same, from a larger cube beside it.
                            const double lowU = seen.low[u], lowW = seen.low[w];
                            double best = 1e300;
                            glm::ivec3 nearest_(0);
                            for (auto bits = shared; bits; bits &= bits - 1) {
                                const auto cell = cellIn(fromFace(bits & (~bits + 1), side ^ 1));
                                const double du = std::max({lowU + cell[u] - wantU, wantU - lowU - cell[u] - 1, 0.}), dw = std::max({lowW + cell[w] - wantW, wantW - lowW - cell[w] - 1, 0.});
                                if (du * du + dw * dw < best)
                                    best = du * du + dw * dw, nearest_ = cell;
                            }
                            enter(seen, part, lowU + nearest_[u], lowW + nearest_[w], 1);
                        }
                    }
                }
        }
    }
    flight.out.is = Is::none; // Does not happen while the islands are right.
    flight.out.corners.resize(1);
    return true;
}
namespace {
glm::dvec3 middle(glm::ivec3 v) { return glm::dvec3(v) + .5; }
glm::ivec3 inside_(const Stop& in, glm::dvec3 p) { // The cell of a stop at a place on its border.
    auto v = Air::cellOf(p);
    for (int k = 0; k < 3; ++k)
        v[k] = std::clamp(v[k], in.low[k], in.low[k] + in.size - 1);
    return v;
}
// From cell to cell inside one node. The line between the middles of adjacent cells is free.
void go(const Air& air, const Stop& in, glm::ivec3& cell, glm::ivec3 to, std::vector<glm::vec3>& line) {
    if (in.part != whole && cell != to) {
        std::array<std::int8_t, 64> back;
        back.fill(-1);
        std::vector<int> all{within4(to)}; // From its end, so that it can be read forwards.
        back[std::size_t(all[0])] = 64;
        for (std::size_t k = 0; k < all.size(); ++k)
            for (const auto side : sidesOf) {
                const auto next = glm::ivec3(all[k] & 3, all[k] >> 2 & 3, all[k] >> 4) + side;
                if (next.x < 0 || next.y < 0 || next.z < 0 || next.x > 3 || next.y > 3 || next.z > 3)
                    continue;
                if (const int at = within4(next); in.part >> at & 1 && back[std::size_t(at)] < 0)
                    back[std::size_t(at)] = std::int8_t(all[k]), all.push_back(at);
            }
        for (int at = back[std::size_t(within4(cell))]; at >= 0 && at < 64; at = back[std::size_t(at)])
            line.push_back(air.global(middle(in.low + glm::ivec3(at & 3, at >> 2 & 3, at >> 4))));
    } else if (cell != to)
        line.push_back(air.global(middle(to)));
    cell = to;
}
} // namespace
void Air::lay(const FlightScratch& s, std::uint32_t last, glm::vec3 from, std::vector<glm::vec3>& line) const {
    const auto& stops = s.stops;
    std::vector<std::uint32_t> way{last};
    while (stops[way.back()].root != way.back())
        way.push_back(stops[way.back()].root);
    std::ranges::reverse(way);
    line = {from};
    for (std::size_t i = 1; i < way.size(); ++i) {
        const auto next = global(stops[way[i]].at);
        // In the direction of flight, since a place on a border counts to one side.
        if (!(stops[last].end ? clear(next, line.back()) : clear(line.back(), next))) { // From stop to stop instead.
            std::vector<std::uint32_t> through;
            for (auto at = way[i]; at != way[i - 1]; at = stops[at].via)
                through.push_back(at);
            std::ranges::reverse(through);
            auto cell = inside_(stops[way[i - 1]], stops[way[i - 1]].at);
            line.push_back(global(middle(cell)));
            for (const auto at : through) {
                const auto &to = stops[at], &in = stops[to.via];
                go(*this, in, cell, inside_(in, to.at), line);
                cell = inside_(to, to.at), line.push_back(global(middle(cell)));
            }
        }
        line.push_back(next);
    }
}
void Air::lay(Flight& flight) const {
    const auto& s = *flight.scratch;
    auto& line = flight.out.corners;
    const auto start = line[0], goal = line[1];
    std::vector<glm::vec3> back;
    lay(s, s.both[0], start, line), lay(s, s.both[1], goal, back);
    // Both ends come into the same stop, each at a place of its own.
    const auto &one = s.stops[s.both[0]], &two = s.stops[s.both[1]];
    if (!clear(line.back(), back.back())) {
        auto cell = inside_(one, one.at);
        line.push_back(global(middle(cell)));
        go(*this, one, cell, inside_(two, two.at), line);
    }
    line.insert(line.end(), back.rbegin(), back.rend());
    pull(line);
}
void Air::pull(std::vector<glm::vec3>& line) const {
    const auto between = [](glm::vec3 a, glm::vec3 b) { return length3(glm::dvec3(b) - glm::dvec3(a)); };
    // First removes the corners that a line of sight can skip.
    for (std::size_t i = 0; i + 2 < line.size(); ++i) {
        std::size_t to = i + 1;
        for (std::size_t leap = 1; to + leap < line.size();)
            if (clear(line[i], line[to + leap]))
                to += leap, leap *= 2;
            else if (leap == 1)
                break;
            else
                leap = 1;
        line.erase(line.begin() + std::ptrdiff_t(i + 1), line.begin() + std::ptrdiff_t(to));
    }
    const auto sees = [&](glm::vec3 a, glm::vec3 p, glm::vec3 b) { return free(cellOf(local(p))) && clear(a, p) && clear(p, b); };
    const auto fold = [&](glm::vec3 a, glm::vec3& p, glm::vec3 b) { // Moves one corner to where the way is shorter.
        const double before = between(a, p) + between(p, b);
        const auto toward = [&](glm::vec3 to) {
            if (between(a, to) + between(to, b) >= between(a, p) + between(p, b))
                return;
            float low = 0, high = 1;
            if (sees(a, to, b)) {
                p = to;
                return;
            }
            for (int i = 0; i < 6; ++i) {
                const float half = (low + high) / 2;
                (sees(a, p + (to - p) * half, b) ? low : high) = half;
            }
            if (const auto at = p + (to - p) * low; low > 0 && between(a, at) + between(at, b) < between(a, p) + between(p, b))
                p = at;
        };
        const auto ab = glm::dvec3(b) - glm::dvec3(a);
        const double size = dot3(ab, ab);
        toward(glm::vec3(glm::dvec3(a) + ab * (size > 0 ? std::clamp(dot3(glm::dvec3(p) - glm::dvec3(a), ab) / size, 0., 1.) : 0.)));
        for (int axis = 0; axis < 3; ++axis) { // Along an edge that it lies at: they all run along x, y or z.
            const int u = (axis + 1) % 3, w = (axis + 2) % 3;
            const auto beside_ = [&](glm::vec3 q) { return std::sqrt(double((q[u] - p[u]) * (q[u] - p[u]) + (q[w] - p[w]) * (q[w] - p[w]))); };
            const double first_ = beside_(a), second = beside_(b);
            if (!(first_ + second > 0))
                continue;
            auto to = p;
            to[axis] = float(double(a[axis]) + double(b[axis] - a[axis]) * (first_ / (first_ + second)));
            toward(to);
        }
        return before - between(a, p) - between(p, b);
    };
    double all = 0;
    for (std::size_t i = 0; i + 1 < line.size(); ++i)
        all += between(line[i], line[i + 1]);
    for (int round = 0; round < 8; ++round) {
        double gain = 0;
        for (std::size_t i = 1; i + 1 < line.size();) {
            const auto a = line[i - 1], b = line[i + 1];
            if (clear(a, b)) {
                gain += between(a, line[i]) + between(line[i], b) - between(a, b);
                line.erase(line.begin() + std::ptrdiff_t(i));
                continue;
            }
            auto& p = line[i];
            gain += fold(a, p, b);
            // A wide obstacle needs two corners.
            const double now = between(a, p) + between(p, b);
            auto one = p + (a - p) * .5f, two = p + (b - p) * .5f;
            if (now - between(a, one) - between(one, two) - between(two, b) > all * 1e-3 && clear(a, one) && clear(two, b)) {
                bool good = clear(one, two);
                for (float cut = .25f; !good && cut > .02f; cut /= 2)
                    one = p + (a - p) * cut, two = p + (b - p) * cut, good = clear(one, two) && clear(a, one) && clear(two, b);
                if (good) {
                    (void)fold(a, one, two), (void)fold(one, two, b);
                    if (const double then = between(a, one) + between(one, two) + between(two, b); then < now - all * 1e-3) {
                        gain += now - then, p = one, line.insert(line.begin() + std::ptrdiff_t(i + 1), two), i += 2;
                        continue;
                    }
                }
            }
            ++i;
        }
        if (gain < all * 5e-4)
            break;
    }
}
bool Air::missing(glm::vec3 to, std::uint32_t island) const {
    // Whether an island touches a cube that is not there.
    const auto ends = [&](std::uint32_t which) {
        for (const auto& cube : cubes)
            for (std::uint32_t p = 0; cube.cells && p < cube.cells->pieces; ++p) {
                if (islands[cube.firstPiece + p] != which)
                    continue;
                for (int side = 0; side < 6; ++side) {
                    const auto next = cube.key + sidesOf[std::size_t(side)];
                    const int axis = side >> 1;
                    if (next[axis] < 0 || next[axis] >= count[axis] || grid[placeOf(next)] != nobody)
                        continue;
                    for (int i = 0; i < 256; ++i) {
                        auto v = cube.key * cubeSide;
                        v[axis] += side & 1 ? cubeSide - 1 : 0, v[(axis + 1) % 3] += (i & 15) * 4, v[(axis + 2) % 3] += (i >> 4) * 4;
                        const auto seen = see(v);
                        for (auto rest = faceOf(seen.free, side); rest; rest &= rest - 1)
                            if (seen.free == whole ? islandAt(v) == which : islandAt(seen.low + cellIn(fromFace(rest & (~rest + 1), side))) == which)
                                return true;
                            else if (seen.free == whole)
                                break;
                    }
                }
                break;
            }
        return false;
    };
    glm::ivec3 key(0);
    const auto v = local(to) / double(cubeSide);
    for (int k = 0; k < 3; ++k)
        if (v[k] > 0) // NaN stays at 0.
            key[k] = int(std::min(v[k], count[k] - 1.));
    if (!ends(island))
        return false;
    if (grid[placeOf(key)] == nobody)
        return true;
    const auto goal = nearest(to, 2);
    return goal && ends(islandAt(cellOf(local(*goal))));
}
void Air::done(Flight& flight) const {
    flight.out.length = 0;
    for (std::size_t i = 0; i + 1 < flight.out.corners.size(); ++i)
        flight.out.length += length(flight.out.corners[i + 1] - flight.out.corners[i]);
    if (flight.scratch) {
        const std::scoped_lock hold(lock);
        scratches.push_back(std::move(flight.scratch));
    }
}
Route Air::path(glm::vec3 from, glm::vec3 to, float within) const {
    Flight flight;
    flight.from = from, flight.wish = to, flight.within = within;
    while (!search(flight, 1u << 30)) {}
    done(flight);
    return std::move(flight.out);
}
std::uint32_t Air::ask(glm::vec3 from, glm::vec3 to, float within, Asked::Quick quick) {
    asked.push_back({++tickets, from, to, within, quick});
    return tickets;
}
Air::Asked* Air::waits(std::uint32_t number_) { // Their numbers go up.
    const auto at = std::ranges::lower_bound(asked, number_, {}, &Asked::number);
    return at != asked.end() && at->number == number_ ? &*at : nullptr;
}
void Air::forget(std::uint32_t number_) {
    answers.erase(number_), stretches.erase(number_);
    std::erase_if(asked, [&](const auto& one) { return one.number == number_; });
    std::erase_if(running, [&](const auto& one) { return one->number == number_ && (done(*one), true); });
}
// A short search that gives a partial route, to the node that it would expand next. The agent can set out at once, and the
// rest is searched from the end of that route.
void Air::hurry(Asked& one) {
    Flight flight;
    flight.from = one.from, flight.wish = one.to, flight.within = one.within;
    one.quick = Asked::no;
    const bool there = search(flight, 32);
    searched += 20; // Estimated work. Less than 32, since the first nodes of a search are the fastest.
    if (there) {
        done(flight), answers[one.number] = std::move(flight.out);
        std::erase_if(asked, [number_ = one.number](const auto& other) { return other.number == number_; });
        return;
    }
    if (const auto& heap = flight.scratch->heaps[0]; !heap.empty()) {
        std::vector<glm::vec3> line;
        lay(*flight.scratch, ~heap.front().second, flight.out.corners[0], line);
        if (line.size() > 1)
            pull(line), one.from = line.back(), stretches[one.number] = std::move(line);
    }
    done(flight);
}
void Air::serve() {
    searched = 0;
    const auto begin_ = [&](std::deque<Asked>::iterator one) {
        auto& flight = *running.emplace_back(std::make_unique<Flight>());
        flight.number = one->number, flight.from = one->from, flight.wish = one->to, flight.within = one->within;
        asked.erase(one);
    };
    const auto run = [&](std::size_t at, unsigned most) {
        auto& flight = *running[at];
        if (flight.begun && flight.changes != changes) // Something is different now.
            flight.begun = false, ++flight.again;
        const auto before = flight.out.searched;
        const bool there = search(flight, most << std::min(flight.again, 10u));
        searched += flight.out.searched - before + (there && flight.out.corners.size() > 2 ? 60 : 10); // With an estimate for the corners,
        if (there && !flight.whole && !flight.out.corners.empty()) // and for the nearest point, which visits all cubes.
            searched += unsigned(cubes.size() / 100);
        if (there)
            done(flight), answers[flight.number] = std::move(flight.out), running.erase(running.begin() + std::ptrdiff_t(at));
    };
    // Half of the work goes to the oldest search, and the rest to the one with the least work so far, so that short searches do
    // not wait for long ones.
    if (running.empty() && !asked.empty()) {
        const auto patient = std::ranges::find(asked, Asked::no, &Asked::quick);
        begin_(patient == asked.end() ? asked.begin() : patient);
    }
    if (!running.empty())
        run(0, std::max(settings.searched / 2, 1u));
    while (searched < settings.searched && (!running.empty() || !asked.empty())) {
        if (asked.size() > 4) // When many wait, each gets a partial route before any of them gets the whole one.
            if (const auto quick = std::ranges::max_element(asked, {}, &Asked::quick); quick->quick != Asked::no) {
                hurry(*quick);
                continue;
            }
        if (!asked.empty() && running.size() < 8)
            begin_(asked.begin());
        const auto least = std::ranges::min_element(running, {}, [](const auto& one) { return one->out.searched; });
        run(std::size_t(least - running.begin()), std::max(settings.searched / 4, 1u));
    }
}
} // namespace detail

using namespace detail;

Route Volume::path(glm::vec3 from, glm::vec3 to, float within) const { return air->path(from, to, within); }
Ticket Volume::find(glm::vec3 from, glm::vec3 to, float within) { return {air->ask(from, to, within), air->id}; }
std::optional<Route> Volume::take(Ticket ticket) {
    const auto at = ticket.map == air->id ? air->answers.find(ticket.number) : air->answers.end();
    if (at == air->answers.end())
        return std::nullopt;
    auto out = std::move(at->second);
    air->answers.erase(at);
    return out;
}
void Volume::forget(Ticket ticket) {
    if (ticket.map == air->id)
        air->forget(ticket.number);
}
bool Volume::fresh(const Route& route) const {
    for (std::size_t i = 0; i + 1 < route.corners.size(); ++i)
        if (!air->clear(route.corners[i], route.corners[i + 1]))
            return false;
    return !route.corners.empty() && air->free(Air::cellOf(air->local(route.corners.back())));
}
bool Volume::reaches(glm::vec3 from, glm::vec3 to, float within) const {
    const auto start = air->nearest(from, within);
    const auto end = start ? air->nearest(to, within, air->islandAt(Air::cellOf(air->local(*start)))) : std::nullopt;
    return end && !air->apart(to, *end);
}
std::optional<glm::vec3> Volume::nearest(glm::vec3 point, float within) const { return air->nearest(point, within); }
namespace {
bool real(glm::vec3 p) { return std::abs(p.x) < 1e6f && std::abs(p.y) < 1e6f && std::abs(p.z) < 1e6f; }
} // namespace
Hit Volume::line(glm::vec3 from, glm::vec3 to) const {
    if (!real(from) || !real(to))
        return {true, from};
    const auto hit = air->trace(air->local(from), air->local(to));
    const auto at = from + (to - from) * float(hit.t);
    return {hit.wall, at, hit.wall ? glm::vec3(sidesOf[std::size_t(hit.side)]) : glm::vec3(0), length(at - from)};
}
glm::vec3 Volume::slide(glm::vec3 from, glm::vec3 to) const { return real(from) && real(to) ? air->slide(from, to) : from; }
std::optional<glm::vec3> Volume::random(const std::function<float()>& roll, glm::vec3 from, float within) const {
    const auto start = air->nearest(from, 2);
    if (!start || !(within > 0))
        return std::nullopt;
    const auto island = air->islandAt(Air::cellOf(air->local(*start)));
    glm::vec3 low(1e30f), high(-1e30f);
    for (const auto& room : air->settings.rooms)
        low = glm::min(low, room.low), high = glm::max(high, room.high);
    low = glm::max(low, *start - within), high = glm::min(high, *start + within);
    for (int i = 0; i < 200; ++i) {
        const float x = roll(), y = roll(), z = roll();
        const auto at = low + (high - low) * glm::vec3(x, y, z);
        if (length(at - *start) <= within && air->islandAt(Air::cellOf(air->local(at))) == island)
            return at;
    }
    return start; // Hardly anything around it is free.
}
void Volume::draw(render::DebugLines& lines, glm::vec3 eye, float distance) const {
    // A line of the grid is an edge if what lies around it is no flat wall.
    const auto& a = *air;
    const auto middle = Air::cellOf(a.local(eye));
    const int reach = std::min(int(distance / a.skin.cell), 200);
    const float cell = a.skin.cell;
    for (int z = (middle.z - reach) & ~3; z < middle.z + reach; z += 4)
        for (int y = (middle.y - reach) & ~3; y < middle.y + reach; y += 4)
            for (int x = (middle.x - reach) & ~3; x < middle.x + reach; x += 4) {
                const auto seen = a.see({x, y, z});
                if (seen.free == 0 || (seen.free == whole && seen.size > 4) || length3(glm::dvec3(x + 2 - middle.x, y + 2 - middle.y, z + 2 - middle.z)) > reach)
                    continue;
                for (int i = 0; i < 64; ++i) {
                    const glm::ivec3 v(x + (i & 3), y + (i >> 2 & 3), z + (i >> 4));
                    const bool here = seen.free >> i & 1;
                    for (int axis = 0; axis < 3; ++axis) { // The edge at its low corner, along this axis.
                        glm::ivec3 u(0), w(0);
                        u[(axis + 1) % 3] = 1, w[(axis + 2) % 3] = 1;
                        const bool p = a.free(v - u), q = a.free(v - w), r = a.free(v - u - w);
                        const int around = here + p + q + r;
                        if (around == 0 || around == 4 || (around == 2 && here != r))
                            continue;
                        glm::ivec3 end = v;
                        ++end[axis];
                        if (lines.lines().size() >= render::DebugLines::capacity)
                            return;
                        const auto from = a.global(glm::dvec3(v));
                        const float far = length(from - eye) / distance;
                        lines.line(from, a.global(glm::dvec3(end)), {.2f, .8f, 1, std::max(1 - far, .1f)}, 1);
                    }
                }
            }
    (void)cell;
}
} // namespace raysynapse::navigation
