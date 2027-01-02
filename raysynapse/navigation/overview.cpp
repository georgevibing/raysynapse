#include "notes.hpp"
#include "overview.hpp"

#include <cmath>
#include <utility>

namespace raysynapse::navigation {
using namespace detail;
namespace {
constexpr std::uint32_t overviewFile = 0x34564f52; // ROV4
constexpr std::uint32_t olderFile = 0x33564f52;    // ROV3, without Recipe::run and walk. It is still read.
constexpr float heights = .25f; // Metres of a step in Floor.
constexpr int cells = 8;        // Of a tile on a side, in Floor.
constexpr float longest = 16;   // Metres of a gate. A longer one is cut in parts.

int down(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
Key regionOf(const Key& tile, int side) { return {down(tile.first, side), down(tile.second, side)}; }

void note(Notes& n, std::uint32_t& kind, Overview& o, Recipe& r) {
    n(kind);
    if (kind != overviewFile && kind != olderFile)
        return n.fail();
    n(r.cell, r.rise, r.side, r.edge, r.radius, r.height, r.step, r.steep, r.outline, r.outlineHeight, r.longest, r.smallest, r.samples, r.sampleError, r.low, r.across, r.down, r.up, r.farthest);
    if (kind == overviewFile)
        n(r.run, r.walk);
    n(o.side);
    o.gates.resize(n.count(o.gates.size(), 38));
    for (auto& g : o.gates)
        n(g.at, g.rooms, g.cost, g.both);
    o.rooms.resize(n.count(o.rooms.size(), 13));
    for (auto& room : o.rooms) {
        n(room.region.first, room.region.second);
        room.gates.resize(n.count(room.gates.size(), 4));
        for (auto& gate : room.gates)
            n(gate);
        const auto size = room.gates.size();
        room.costs.resize(size * size);
        bool same = true; // The costs are symmetric, unless there are jumps.
        for (std::size_t i = 0; i < size * size; ++i)
            same &= room.costs[i] == room.costs[i % size * size + i / size];
        n(same);
        for (std::size_t i = 0; i < size; ++i)
            for (std::size_t k = same ? i + 1 : 0; k < size; ++k) {
                float cost = room.costs[i * size + k] < never ? room.costs[i * size + k] : -1; // Stored as -1, since `never` is infinity.
                n(cost);
                room.costs[i * size + k] = cost < 0 ? never : cost;
                if (same)
                    room.costs[k * size + i] = room.costs[i * size + k];
            }
        if (!n.good())
            return;
    }
    o.floors.resize(n.count(o.floors.size(), 24));
    for (auto& [tile, floor] : o.floors)
        n(tile.first, tile.second, floor.cells, floor.room, floor.bottom, floor.top);
}
bool sound(const Overview& o) { // Whether all indices are in range.
    const auto finite = [](glm::vec3 p) { return std::abs(p.x) < 1e6f && std::abs(p.y) < 1e6f && std::abs(p.z) < 1e6f; };
    if (o.side < 1 || o.side > 4096)
        return false;
    for (const auto& g : o.gates)
        if (g.rooms[0] >= o.rooms.size() || g.rooms[1] >= o.rooms.size() || !finite(g.at[0]) || !finite(g.at[1]) || !(g.cost >= 0))
            return false;
    for (const auto& room : o.rooms)
        for (const auto gate : room.gates)
            if (gate >= o.gates.size())
                return false;
    for (std::size_t i = 0; i < o.floors.size(); ++i)
        if (o.floors[i].second.room >= o.rooms.size() || (i && o.floors[i].first < o.floors[i - 1].first))
            return false;
    return true;
}
} // namespace

namespace detail {
std::vector<std::uint32_t> Overview::at(glm::vec3 point, const Reach& reach, double tileSize) const {
    std::vector<std::pair<float, std::uint32_t>> found;
    const double cell = tileSize / cells;
    const int spread = int(std::ceil(double(std::min(reach.side, 50.f)) / tileSize));
    const Key middle{int(std::floor(double(point.z) / tileSize)), int(std::floor(double(point.x) / tileSize))};
    for (int z = middle.first - spread; z <= middle.first + spread; ++z)
        for (auto it = std::ranges::lower_bound(floors, Key(z, middle.second - spread), {}, &std::pair<Key, Floor>::first); it != floors.end() && it->first <= Key(z, middle.second + spread); ++it) {
            const auto& floor = it->second;
            const float bottom = float(floor.bottom) * heights, top = float(floor.top) * heights;
            const float off = point.y < bottom ? bottom - point.y : std::max(0.f, point.y - top);
            if (off > (point.y < bottom ? reach.up : reach.down) + heights)
                continue;
            float away = never;
            for (int i = 0; i < cells * cells; ++i)
                if (floor.cells >> i & 1) {
                    const double x = (it->first.second + (i % cells + .5) / cells) * tileSize - double(point.x), y = (it->first.first + (double(i / cells) + .5) / cells) * tileSize - double(point.z);
                    away = std::min(away, float(std::max(0., std::max(std::abs(x), std::abs(y)) - cell * .5)));
                }
            if (away <= reach.side)
                found.emplace_back(away + off, floor.room);
        }
    detail::sort(found);
    std::vector<std::uint32_t> out;
    for (const auto& [score, room] : found)
        if (std::ranges::find(out, room) == out.end())
            out.push_back(room);
    return out;
}

// A* from gate to gate. A state is a gate and the side of it on which one has come out.
bool Overview::route(glm::vec3 from, std::span<const std::uint32_t> starts, glm::vec3 to, std::span<const std::uint32_t> goals, std::vector<Leg>& out) const {
    out.clear();
    const auto state = [](std::uint32_t gate, unsigned end) { return gate * 2 + end; };
    std::vector<float> best(gates.size() * 2, never);
    std::vector<std::uint32_t> before(gates.size() * 2, nobody);
    std::vector<std::pair<float, std::uint32_t>> heap;
    const auto through = [&](std::uint32_t gate, unsigned end, float cost, std::uint32_t last) { // From `end` to the other one.
        const auto& g = gates[gate];
        if (!g.both && end)
            return;
        const auto next = state(gate, 1 - end);
        cost += g.cost;
        if (!(cost < best[next]))
            return;
        best[next] = cost, before[next] = last;
        heap.emplace_back(-(cost + length(g.at[1 - end] - to)), ~next), std::ranges::push_heap(heap);
    };
    for (const auto start : starts)
        for (const auto gate : rooms[start].gates)
            for (unsigned end = 0; end < 2; ++end)
                if (gates[gate].rooms[end] == start)
                    through(gate, end, length(gates[gate].at[end] - from), nobody);
    float least = never;
    std::uint32_t last = nobody;
    while (!heap.empty()) {
        const auto [f, inverse] = heap.front();
        std::ranges::pop_heap(heap), heap.pop_back();
        if (-f >= least)
            break;
        const auto here = ~inverse, gate = here / 2;
        const auto end = unsigned(here & 1);
        const float cost = best[here];
        if (-f > cost + length(gates[gate].at[end] - to) + 1e-3f)
            continue; // An outdated entry.
        const auto number = gates[gate].rooms[end];
        const auto& room = rooms[number];
        if (std::ranges::find(goals, number) != goals.end())
            if (const float whole = cost + length(gates[gate].at[end] - to); whole < least)
                least = whole, last = here;
        const auto size = room.gates.size();
        const auto own = std::size_t(std::ranges::find(room.gates, gate) - room.gates.begin());
        for (std::size_t i = 0; own < size && i < size; ++i)
            if (const float step = room.costs[own * size + i]; i != own && step < never)
                through(room.gates[i], gates[room.gates[i]].rooms[0] == number ? 0 : 1, cost + step, here);
    }
    if (last == nobody)
        return false;
    for (auto at = last; at != nobody; at = before[at])
        out.push_back({at / 2, unsigned(1 - (at & 1)), least - best[at] + gates[at / 2].cost});
    std::ranges::reverse(out);
    return true;
}

bool World::missing(const Key& tile) const {
    const auto* overview = overviewOf(bodyOf(tile.first));
    const bool known = unloaded.contains(tile) || (overview && std::ranges::binary_search(overview->floors, Key(inside(tile.first), tile.second), {}, &std::pair<Key, Overview::Floor>::first));
    if (!known)
        return false;
    const auto source = sources.find(tile);
    return source == sources.end() || (source->second.baked.empty() && source->second.triangles.empty());
}
bool World::missing(glm::vec3 point, float around, std::uint32_t body_) const {
    if (!std::isfinite(point.x) || !std::isfinite(point.z) || double(std::max(std::abs(point.x), std::abs(point.z))) > range() || (!overviewOf(body_) && unloaded.empty()))
        return false;
    const double side = double(std::clamp(around, 0.f, 50.f));
    for (int z = tileAt(double(point.z) - side); z <= tileAt(double(point.z) + side); ++z)
        for (int x = tileAt(double(point.x) - side); x <= tileAt(double(point.x) + side); ++x)
            if (missing(keyOf(x, z, 0, body_)))
                return true;
    return false;
}

bool World::beyond(Search& one) const {
    const auto& [number_, from_, to_, who, reach] = one.request;
    const auto to = to_.at;
    const auto* overview = overviewOf(who.body);
    if ((!overview && unloaded.empty()) || space(one.from.polygon) || (one.to.polygon != nobody && space(one.to.polygon)) || (to_.space && to_.space != nobody))
        return false; // Platforms are not loaded in parts.
    std::vector<bool> can;
    (void)way(one.from.polygon, one.from.polygon, who, &can);
    glm::vec3 last = one.from.at, next = to;
    Found gate; // The last one that it gets to.
    float rest = 0;
    if (overview) {
        const auto starts = overview->at(one.from.at, {.side = 1, .up = 1, .down = 1}, tileSize()), goals = overview->at(to, reach, tileSize());
        std::vector<Overview::Leg> legs;
        if (!starts.empty() && !goals.empty()) {
            auto room = starts[0];
            if (room != goals[0]) {
                if (!overview->route(one.from.at, std::span(starts).first(1), to, std::span(goals).first(1), legs))
                    return false; // There is no route in the whole world.
                for (const auto& leg : legs) {
                    const auto& g = overview->gates[leg.gate];
                    next = g.at[leg.side], rest = leg.rest;
                    const auto place = nearest(next, {.side = .5f, .up = 1, .down = 1}, who, 0);
                    if (place.polygon == nobody || !can[poly(place.polygon).piece])
                        break;
                    gate = place, last = place.at, room = g.rooms[1 - leg.side], next = to, rest = 0;
                    if (const auto end = g.at[1 - leg.side]; !(end == g.at[leg.side]) && missing(end, .5f, who.body)) { // Over a link.
                        one.to = place, one.out.missing = end, one.out.rest = leg.rest;
                        return true;
                    }
                }
            }
            if (!overview->open(room, [&](const Key& tile) { return missing(keyOf(tile.second, tile.first, 0, who.body)); }))
                return false; // All of it is there, so a door or an obstacle is the reason.
        }
    }
    // Where the ground that can be reached ends beside a tile that is missing.
    Found edge;
    edge.cost = never;
    for (std::uint32_t index = 0; index < slots.size(); ++index) {
        const auto& slot = slots[index];
        for (int side = 0; slot.tile && !slot.space && slot.alone >> side; ++side) {
            const Key other(slot.z + (side == 3 ? -1 : side == 1), slot.x + (side == 0 ? -1 : side == 2));
            if (!(slot.alone >> side & 1) || slot.borders[std::size_t(side)].empty() || !missing(other))
                continue;
            for (const auto& stretch : slot.borders[std::size_t(side)]) {
                const auto polygon = index << 12 | stretch.polygon;
                if (!can[poly(polygon).piece])
                    continue;
                const float middle = float(stretch.from + stretch.to) * .5f * recipe.cell, end = float(tileSize());
                const glm::vec2 at = glm::vec2(float(slot.originX), float(slot.originZ)) + (side & 1 ? glm::vec2(middle, side == 1 ? end : 0) : glm::vec2(side == 2 ? end : 0, middle));
                const glm::vec3 place(at.x, height(polygon, at), at.y);
                if (const float cost = length(place - last) + length(next - place); cost < edge.cost)
                    edge = {polygon, place, cost}, one.out.missing = {float((other.second + .5) * tileSize()), place.y, float((inside(other.first) + .5) * tileSize())};
            }
        }
    }
    if (edge.polygon == nobody && gate.polygon == nobody)
        return false; // No tile is missing beside the ground that can be reached.
    one.to = edge.polygon == nobody ? gate : edge;
    one.out.rest = length(next - one.to.at) + rest;
    return true;
}
} // namespace detail

std::vector<std::byte> Map::bakeOverview(float side, const Who& who) const {
    const auto& w = *world;
    if (!(side > 0))
        throw std::invalid_argument("Navigation: The parts of an overview need a size of more than 0");
    checked(w, who);
    Overview o;
    o.side = std::clamp(int(double(side) / w.tileSize() + .5), 1, 4096);
    // Rooms: connected pieces of one region.
    std::vector<std::uint32_t> parent(w.pieces.size(), nobody);
    std::vector<Key> region(w.pieces.size());
    const auto root = [&](std::uint32_t i) {
        while (parent[i] != i)
            i = parent[i] = parent[parent[i]];
        return i;
    };
    std::vector<std::pair<Key, std::uint32_t>> tiles; // In an order that is the same everywhere.
    for (std::uint32_t slot = 0; slot < w.slots.size(); ++slot)
        if (w.slots[slot].tile && !w.slots[slot].space && w.slots[slot].body == who.body)
            tiles.push_back({{inside(w.slots[slot].z), w.slots[slot].x}, slot});
    detail::sort(tiles);
    for (const auto& [key, slot] : tiles)
        for (std::uint32_t i = 0; i < w.slots[slot].tile->pieces; ++i)
            if (const auto piece = w.slots[slot].firstPiece + i; World::priceOf(w.pieces[piece].kind, who) < never)
                parent[piece] = piece, region[piece] = regionOf(key, o.side);
    const auto join = [&](std::uint32_t a, std::uint32_t b) {
        if (parent[a] != nobody && parent[b] != nobody && region[a] == region[b])
            if (const auto x = root(a), y = root(b); x != y)
                parent[std::max(x, y)] = std::min(x, y);
    };
    for (const auto& [key, slot] : tiles)
        for (std::uint32_t i = 0; i < w.slots[slot].tile->pieces; ++i)
            for (const auto& piece = w.pieces[w.slots[slot].firstPiece + i]; const auto next : std::span(w.beside).subspan(piece.first, piece.count))
                join(w.slots[slot].firstPiece + i, next);
    for (const auto& [number, link] : w.links)
        if (const auto& on = link.of(who.body); on.from != nobody && link.set.both && who.links >> link.set.kind & 1)
            join(w.poly(on.from).piece, w.poly(on.to).piece);
    std::vector<std::uint32_t> roomOf(w.pieces.size(), nobody); // By root.
    const auto room = [&](std::uint32_t piece) {
        if (parent[piece] == nobody)
            return nobody;
        auto& out = roomOf[root(piece)];
        if (out == nobody)
            out = std::uint32_t(o.rooms.size()), o.rooms.push_back({region[piece], {}, {}});
        return out;
    };
    const double cell = w.tileSize() / cells;
    for (const auto& [key, slot] : tiles) {
        std::map<std::uint32_t, Overview::Floor> floors;
        std::map<std::uint32_t, std::pair<float, float>> tall;
        for (std::uint32_t i = 0; i < w.slots[slot].polys.size(); ++i) {
            const auto& p = w.slots[slot].polys[i];
            const auto number = room(p.piece);
            if (number == nobody)
                continue;
            auto& floor = floors[number];
            const auto [height, first] = tall.try_emplace(number, p.bottom, p.top);
            height->second = {std::min(height->second.first, p.bottom), std::max(height->second.second, p.top)};
            floor.room = number;
            for (int k = 0; k < cells * cells; ++k) {
                const glm::vec2 at(float(w.slots[slot].originX + (k % cells + .5) * cell), float(w.slots[slot].originZ + (double(k / cells) + .5) * cell));
                if (floor.cells >> k & 1 || at.x < p.low.x - float(cell) || at.x > p.high.x + float(cell) || at.y < p.low.y - float(cell) || at.y > p.high.y + float(cell))
                    continue;
                if (const auto off = w.clamp(slot << 12 | i, at) - at; std::max(std::abs(off.x), std::abs(off.y)) < float(cell) * .5f)
                    floor.cells |= std::uint64_t(1) << k;
            }
        }
        for (auto& [number, floor] : floors) {
            const auto [bottom, top] = tall.at(number);
            floor.bottom = std::int16_t(std::clamp(std::floor(bottom / heights), -32768.f, 32767.f)), floor.top = std::int16_t(std::clamp(std::ceil(top / heights), -32768.f, 32767.f));
            if (floor.cells)
                o.floors.emplace_back(key, floor);
        }
    }
    // Gates: stretches of ground between two regions.
    struct Part {
        std::uint32_t a = 0, b = 0; // Rooms.
        int axis = 0;
        glm::vec3 from{0}, to{0};
    };
    std::vector<Part> parts;
    for (const auto& [key, slot] : tiles)
        for (std::uint32_t i = 0; i < w.slots[slot].polys.size(); ++i) {
            const auto all = w.sides(slot << 12 | i);
            for (std::size_t k = 0; k < all.size(); ++k) {
                if (all[k].to == nobody || all[k].to >> 12 == slot)
                    continue;
                const auto& other = w.slotOf(all[k].to);
                if (const Key next{inside(other.z), other.x}; !(key < next) || regionOf(key, o.side) == regionOf(next, o.side))
                    continue;
                Part part{room(w.slots[slot].polys[i].piece), room(w.poly(all[k].to).piece), other.z == w.slots[slot].z ? 1 : 0, {all[k].at.x, all[k].y, all[k].at.y}, {}};
                const auto& end = all[(k + 1) % all.size()];
                part.to = {end.at.x, end.y, end.at.y};
                if (part.a == nobody || part.b == nobody)
                    continue;
                if (part.axis ? part.from.z > part.to.z : part.from.x > part.to.x)
                    std::swap(part.from, part.to);
                parts.push_back(part);
            }
        }
    const auto along = [](const Part& part, glm::vec3 p) { return part.axis ? p.z : p.x; };
    detail::sort(parts, [&](const Part& a, const Part& b) {
        return std::tuple(a.a, a.b, a.axis, a.axis ? a.from.x : a.from.z, along(a, a.from), a.from.y) < std::tuple(b.a, b.b, b.axis, b.axis ? b.from.x : b.from.z, along(b, b.from), b.from.y);
    });
    const auto gate = [&](std::uint32_t a, std::uint32_t b, glm::vec3 from, glm::vec3 to, float cost, bool both) {
        const auto number = std::uint32_t(o.gates.size());
        o.gates.push_back({{from, to}, {a, b}, cost, both});
        o.rooms[a].gates.push_back(number), o.rooms[b].gates.push_back(number);
    };
    for (std::size_t i = 0; i < parts.size();) {
        auto whole = parts[i];
        for (++i; i < parts.size() && parts[i].a == whole.a && parts[i].b == whole.b && parts[i].axis == whole.axis && length(parts[i].from - whole.to) < .05f; ++i)
            whole.to = parts[i].to;
        const float size = length(whole.to - whole.from);
        const int count = std::max(1, int(std::ceil(size / longest)));
        for (int k = 0; k < count; ++k) {
            const auto wanted = whole.from + (whole.to - whole.from) * ((float(k) + .5f) / float(count));
            const auto found = w.nearest(wanted, {.side = .5f, .up = 2, .down = 2}, who, 0);
            if (found.polygon != nobody)
                gate(whole.a, whole.b, found.at, found.at, 0, true);
        }
    }
    for (const auto& [number, link] : w.links)
        if (const auto& on = link.of(who.body); on.from != nobody && who.links >> link.set.kind & 1)
            if (const auto a = room(w.poly(on.from).piece), b = room(w.poly(on.to).piece); a != nobody && b != nobody && a != b)
                gate(a, b, on.start, on.end, (link.set.wait + link.set.seconds) * who.speed, link.set.both);
    // The middle one of all jumps from one room to another stands for the others.
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<const Leap*>> jumps;
    for (const auto& [key, slot] : tiles)
        for (const auto leap : w.slots[slot].made)
            if (const auto a = room(w.poly(w.leaps[leap].from).piece), b = room(w.poly(w.leaps[leap].to).piece); who.jumping < never && a != nobody && b != nobody && a != b)
                jumps[{a, b}].push_back(&w.leaps[leap]);
    for (const auto& [rooms, all] : jumps) {
        const auto middle = [](const std::array<glm::vec3, 2>& line) { return (line[0] + line[1]) * .5f; };
        glm::vec3 whole(0);
        for (const auto* leap : all)
            whole += middle(leap->start);
        const auto off = [&](const Leap* leap) { return length(middle(leap->start) - whole / float(all.size())); };
        const auto* best = *std::ranges::min_element(all, {}, off);
        gate(rooms.first, rooms.second, middle(best->start), middle(best->end), best->seconds * who.jumping * who.speed, false);
    }
    for (std::uint32_t number = 0; number < o.rooms.size(); ++number) {
        auto& one = o.rooms[number];
        const auto size = one.gates.size();
        one.costs.assign(size * size, never);
        const auto at = [&](std::size_t i) { return o.gates[one.gates[i]].at[o.gates[one.gates[i]].rooms[0] == number ? 0 : 1]; };
        const bool same = jumps.empty(); // Both directions have the same length.
        for (std::size_t i = 0; i < size; ++i)
            for (std::size_t k = same ? i + 1 : 0; k < size; ++k)
                if (i != k)
                    if (const auto path = w.path({at(i), 0}, {at(k), 0}, who, {.side = .5f, .up = 1, .down = 1}); path.is == Is::complete) {
                        one.costs[i * size + k] = path.seconds * who.speed;
                        if (same)
                            one.costs[k * size + i] = one.costs[i * size + k];
                    }
    }
    Notes n;
    auto kind = overviewFile;
    auto recipe = w.recipes[who.body];
    note(n, kind, o, recipe);
    return n.sealed();
}

Report Map::loadOverview(std::span<const std::byte> bytes) {
    Report out;
    const auto fail = [&](std::string why) {
        world->problem("The overview cannot be used: " + why);
        return out.why = std::move(why), out;
    };
    Notes n(bytes);
    std::uint32_t kind = 0;
    auto o = std::make_shared<Overview>();
    Recipe recipe;
    note(n, kind, *o, recipe);
    if (kind != overviewFile && kind != olderFile)
        return fail("It is damaged, was made by another version or is not an overview. Make it again.");
    if (!n.done() || !sound(*o))
        return fail("It is damaged.");
    if (std::ranges::find(world->recipes, recipe) == world->recipes.end())
        return fail("It was made with other Settings. Make it again.");
    out.tiles = unsigned(o->floors.size());
    world->overviews.resize(world->recipes.size());
    for (std::size_t body = 0; body < world->recipes.size(); ++body)
        if (world->recipes[body] == recipe)
            world->overviews[body] = o;
    ++world->changes, ++world->opened;
    return out;
}
} // namespace raysynapse::navigation
