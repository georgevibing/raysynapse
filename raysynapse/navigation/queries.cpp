#include "map.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace raysynapse::navigation {
namespace detail {
namespace {
// The point of a segment that is nearest to another point, from 0 to 1.
float along(glm::vec2 a, glm::vec2 b, glm::vec2 p) {
    const auto d = b - a;
    const float size = dot(d, d);
    return size > 0 ? std::clamp(dot(p - a, d) / size, 0.f, 1.f) : 0;
}
} // namespace

float World::height(std::uint32_t polygon, glm::vec2 at) const {
    const auto& slot = slotOf(polygon);
    const auto& p = slot.tile->polygons[polygon & 0xfff];
    const glm::vec2 here(float(double(at.x) - slot.originX), float(double(at.y) - slot.originZ));
    const auto corner = [&](std::uint8_t i) {
        if (i >= p.count)
            return slot.tile->extras[p.firstExtra + i - p.count];
        const auto c = slot.tile->points[p.points[i]];
        return glm::vec3(float(c.x) * recipe.cell, (float(c.y) - .5f) * recipe.rise, float(c.z) * recipe.cell);
    };
    float nearest = 1e30f, out = 0;
    for (std::uint32_t t = 0; t < p.triangles; ++t) {
        const auto i = slot.tile->triangles[p.firstTriangle + t];
        const auto a = corner(i[0]), b = corner(i[1]), c = corner(i[2]);
        const auto u = flat(b - a), v = flat(c - a), w = here - flat(a);
        const float area = cross(u, v);
        if (!(std::abs(area) > 1e-9f))
            continue;
        const float r = cross(w, v) / area, s = cross(u, w) / area;
        const float outside = std::max({-r, -s, r + s - 1});
        if (outside < nearest)
            nearest = outside, out = a.y + (b.y - a.y) * std::clamp(r, 0.f, 1.f) + (c.y - a.y) * std::clamp(s, 0.f, 1.f);
        if (outside <= 1e-4f)
            break;
    }
    return float(slot.base + double(out));
}

glm::vec2 World::clamp(std::uint32_t polygon, glm::vec2 at) const {
    const auto all = sides(polygon);
    float best = 1e30f;
    glm::vec2 out = at;
    bool inside = true;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto a = all[i].at, b = all[(i + 1) % all.size()].at;
        if (cross(b - a, at - a) >= 0)
            continue;
        inside = false;
        const auto p = a + (b - a) * along(a, b, at);
        if (const float d = dot(p - at, p - at); d < best)
            best = d, out = p;
    }
    return inside ? at : out;
}

// The tiles that a square touches, from low to high z and x.
std::vector<std::uint32_t> World::slotsAround(glm::vec2 at, float side, std::uint32_t in, std::uint32_t body_) const {
    std::vector<std::uint32_t> out;
    const double size = 2 * double(side) / tileSize();
    if (!(size * size < double(slots.size()) + 16)) { // Testing all slots is faster.
        for (std::uint32_t index = 0; index < slots.size(); ++index)
            if (slots[index].tile && slots[index].space == in && slots[index].body == body_)
                out.push_back(index);
        return out;
    }
    for (int z = tileAt(double(at.y) - double(side)); z <= tileAt(double(at.y) + double(side)); ++z)
        for (int x = tileAt(double(at.x) - double(side)); x <= tileAt(double(at.x) + double(side)); ++x)
            if (const auto index = slotAt(x + int(in) * spaceApart, z + int(body_) * spaceApart); index != nobody)
                out.push_back(index);
    return out;
}

Found World::nearest(glm::vec3 point, const Reach& reach, const Who& who, std::uint32_t in) const {
    Found out;
    out.cost = 1e30f;
    if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z) || std::abs(point.x) > 1e6f || std::abs(point.z) > 1e6f || who.body >= recipes.size())
        return out;
    const auto at = flat(point);
    const float step_ = body(who.body).step;
    const float side = std::max(reach.side, 0.f);
    for (const auto index : slotsAround(at, side, in, who.body)) {
        const auto& slot = slots[index];
        for (std::uint32_t i = 0; i < slot.polys.size(); ++i) {
            const auto& p = slot.polys[i];
            if (p.top < point.y - reach.down || p.bottom > point.y + reach.up || p.low.x > at.x + side || p.high.x < at.x - side || p.low.y > at.y + side || p.high.y < at.y - side || !allows(p, who))
                continue;
            const auto polygon = index << 12 | i;
            const auto place = clamp(polygon, at);
            const float away = length(place - at);
            if (away > side || away >= out.cost)
                continue;
            const float y = height(polygon, place), above = y - point.y;
            if (above > reach.up || -above > reach.down)
                continue;
            // A floor below, or one step above, comes before a floor over the head.
            const float cost = away + (above > step_ ? above + reach.down : std::abs(above) * .5f);
            if (cost < out.cost)
                out = {polygon, {place.x, y, place.y}, cost};
        }
    }
    return out;
}
Found World::nearest(const Place& place, const Reach& reach, const Who& who) const {
    if (place.space != nobody)
        return nearest(place.at, reach, who, place.space);
    auto out = nearest(place.at, reach, who, 0);
    for (std::uint32_t i = 1; i < spaces.size(); ++i)
        if (spaces[i].used)
            if (const auto found = nearest(into(spaces[i], place.at), reach, who, i); found.cost < out.cost)
                out = found;
    return out;
}

Found World::nearestOf(const Place& place_, const std::vector<bool>& allowed) const {
    Found out;
    out.cost = 1e30f;
    const auto from = place_.space == nobody ? 0 : place_.space;
    for (std::uint32_t index = 0; index < slots.size(); ++index) {
        const auto& slot = slots[index];
        if (!slot.tile)
            continue;
        const auto goal = seenFrom(slot.space, {place_.at, from});
        const auto at = flat(goal);
        const glm::vec2 low(float(slot.originX), float(slot.originZ)), high(float(slot.originX + tileSize()), float(slot.originZ + tileSize()));
        const auto far = glm::max(glm::max(low - at, at - high), glm::vec2(0));
        if (dot(far, far) >= out.cost)
            continue;
        for (std::uint32_t i = 0; i < slot.polys.size(); ++i) {
            const auto& p = slot.polys[i];
            if (!allowed[p.piece])
                continue;
            const auto polygon = index << 12 | i;
            const auto place = clamp(polygon, at);
            const float up = std::max({p.bottom - goal.y, goal.y - p.top, 0.f}), least = dot(place - at, place - at) + up * up;
            if (least >= out.cost)
                continue;
            const float y = height(polygon, place), cost = dot(place - at, place - at) + (y - goal.y) * (y - goal.y);
            if (cost < out.cost)
                out = {polygon, {place.x, y, place.y}, cost};
        }
    }
    return out;
}

World::Way World::way(std::uint32_t from, std::uint32_t to, const Who& who, std::vector<bool>* all) const {
    const auto a = poly(from).piece, b = poly(to).piece;
    if (!all && pieces[a].together == pieces[b].together)
        return Way::yes;
    if (!all && pieces[a].island != pieces[b].island)
        return Way::no;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> linked;
    for (const auto& end : ends)
        if (const auto& link = links.at(end.link); link.open && who.links >> link.set.kind & 1)
            linked.emplace_back(poly(end.polygon).piece, poly(end.back ? anchorOf(end).from : anchorOf(end).to).piece);
    std::vector<bool> seen(pieces.size());
    std::vector<std::uint32_t> stack{a};
    seen[a] = true;
    while (!stack.empty()) {
        const auto piece = stack.back();
        stack.pop_back();
        if (piece == b && !all)
            return Way::yes;
        for (std::uint32_t i = 0; i < pieces[piece].count; ++i)
            if (const auto next = beside[pieces[piece].first + i]; !seen[next] && allows(pieces[next].kind, pieces[next].door, who))
                seen[next] = true, stack.push_back(next);
        for (const auto& end : linked) // Few, so all of them each time.
            if (end.first == piece && !seen[end.second] && allows(pieces[end.second].kind, pieces[end.second].door, who))
                seen[end.second] = true, stack.push_back(end.second);
        if (const auto& slot = slots[pieces[piece].slot]; who.jumping < never)
            for (const auto& [polygon, leap_] : slot.outs)
                if (const auto next = slot.polys[polygon].piece == piece ? poly(leaps[leap_].to).piece : piece; !seen[next] && allows(pieces[next].kind, pieces[next].door, who))
                    seen[next] = true, stack.push_back(next);
    }
    const bool found = seen[b];
    if (all)
        *all = std::move(seen);
    return found ? Way::yes : Way::no;
}

// A line along a wall, or through a corner of the ground, can leave it by a rounding error. If the ground continues within a
// millimetre of `ahead`, `polygon` is set to the polygon there, and `ahead` to a place in it.
bool World::grazes(std::uint32_t& polygon, glm::vec2 at, glm::vec2& ahead, const Who& who) const {
    constexpr float same = 1e-3f;
    std::array<std::uint32_t, 16> open{polygon};
    std::size_t count = 1;
    for (std::size_t i = 0; i < count; ++i) {
        const auto place = clamp(open[i], ahead);
        if (dot(place - ahead, place - ahead) < same * same) {
            polygon = open[i], ahead = place;
            return true;
        }
        const auto all = sides(open[i]);
        for (std::size_t k = 0; k < all.size() && count < open.size(); ++k) {
            const auto next = all[k].to;
            const auto a = all[k].at, b = all[(k + 1) % all.size()].at, near = a + (b - a) * along(a, b, at);
            if (next != nobody && dot(near - at, near - at) < same * same && allows(poly(next), who) && std::ranges::find(open, next) == open.end())
                open[count++] = next;
        }
    }
    return false;
}

Hit World::walk(std::uint32_t& polygon, glm::vec2 from, glm::vec2 to, const Who& who, std::vector<std::uint32_t>* through) const {
    Hit out;
    const auto wanted = to;
    const auto way = to - from;
    std::uint32_t last = nobody;
    float gone = 0; // Of the way, from 0 to 1.
    for (int steps = 0; steps < 4096; ++steps) {
        const auto all = sides(polygon);
        float leave = 1e30f;
        std::size_t side = 0;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto a = all[i].at, edge = all[(i + 1) % all.size()].at - a;
            const float outward = -cross(edge, way); // Above 0 when the way leaves over this edge.
            if (!(outward > 0))
                continue;
            const float at = cross(edge, from - a) / outward;
            if (at < leave || (at == leave && all[i].to != nobody && all[i].to != last))
                leave = at, side = i;
        }
        // Of several sides in one line, as at the border of a tile, it is the one that the way passes through.
        const auto inLine = [&](std::size_t one, std::size_t two) {
            const auto a = all[(one + 1) % all.size()].at - all[one].at, b = all[(two + 1) % all.size()].at - all[two].at;
            const float off = cross(a, b);
            return dot(a, b) > 0 && off * off < 1e-6f * std::max(dot(a, a), dot(b, b));
        };
        while (leave < 1) {
            const auto next = (side + 1) % all.size();
            if (cross(way, all[next].at - from) >= 0 || !inLine(side, next))
                break;
            side = next;
        }
        while (leave < 1) {
            const auto before = (side + all.size() - 1) % all.size();
            if (cross(way, all[side].at - from) <= 0 || !inLine(before, side))
                break;
            side = before;
        }
        if (leave >= 1) {
            out.at = {to.x, height(polygon, to), to.y};
            out.distance = length(way);
            return out;
        }
        gone = std::max(gone, leave);
        const auto next = all[side].to;
        if (next == nobody || next == last || !allows(poly(next), who)) {
            const auto edge = all[(side + 1) % all.size()].at - all[side].at;
            const float size = length(edge), far = length(way), on = std::min(1.f, gone + .01f / std::max(far, 1e-6f));
            auto ahead = from + way * on;
            const auto line = ahead;
            if (auto other = polygon; far > 1e-3f && grazes(other, from + way * gone, ahead, who)) {
                const auto aside = (ahead - line) * 1.01f; // Onto the ground, and along it from there.
                if (dot(to + aside - wanted, to + aside - wanted) < 2.25e-6f) {
                    from += aside, to += aside, gone = on, last = nobody;
                    if (other != polygon && through)
                        through->push_back(other);
                    polygon = other;
                    if (gone >= 1) {
                        const auto place = clamp(polygon, to);
                        out.at = {place.x, height(polygon, place), place.y}, out.distance = far;
                        return out;
                    }
                    continue;
                }
            }
            out.wall = true;
            out.normal = size > 0 ? glm::vec3(-edge.y / size, 0, edge.x / size) : glm::vec3(0);
            const auto place = clamp(polygon, from + way * gone);
            out.at = {place.x, height(polygon, place), place.y}, out.distance = length(place - from);
            return out;
        }
        last = polygon, polygon = next;
        if (through)
            through->push_back(next);
    }
    out.wall = true, out.at = {from.x, height(polygon, from), from.y};
    return out;
}

namespace {
// Clips to the circle, as an inscribed shape with 16 sides.
void clip(std::vector<glm::vec2>& area, const Around& around) {
    constexpr float c = .92387953f, s = .38268343f, d = .70710678f, near = .98078528f; // Of 22.5, 45 and 11.25 degrees.
    constexpr std::array ways{glm::vec2(1, 0), glm::vec2(c, s), glm::vec2(d, d), glm::vec2(s, c), glm::vec2(0, 1), glm::vec2(-s, c), glm::vec2(-d, d), glm::vec2(-c, s)};
    std::vector<glm::vec2> kept;
    for (const float side : {1.f, -1.f})
        for (const auto way : ways) {
            const auto out = [&](glm::vec2 p) { return dot(p - around.at, way) * side - around.within * near; };
            kept.clear();
            for (std::size_t i = 0; i < area.size(); ++i) {
                const auto a = area[i], b = area[(i + 1) % area.size()];
                const float from = out(a), to = out(b);
                if (from <= 0)
                    kept.push_back(a);
                if ((from < 0 && to > 0) || (from > 0 && to < 0))
                    kept.push_back(a + (b - a) * (from / (from - to)));
            }
            area.swap(kept);
        }
}
float third(const std::vector<glm::vec2>& area, std::size_t k) { return cross(area[k - 1] - area[0], area[k] - area[0]) * .5f; }
} // namespace

Found World::random(const std::function<float()>& roll, const Who& who, const Around* around) const {
    std::vector<glm::vec2> area;
    std::vector<std::uint32_t> near;
    if (around)
        near = slotsAround(around->at, around->within, space(around->polygon), slotOf(around->polygon).body);
    for (std::uint32_t index = 0; !around && index < slots.size(); ++index)
        if (slots[index].tile && slots[index].body == who.body)
            near.push_back(index);
    std::vector<bool> seen;
    const auto goes = [&](std::uint32_t piece) {
        const auto &here = pieces[poly(around->polygon).piece], &one = pieces[piece];
        if (one.together == here.together || one.island != here.island)
            return one.together == here.together;
        if (seen.empty())
            (void)way(around->polygon, around->polygon, who, &seen);
        return bool(seen[piece]);
    };
    const auto size = [&](std::uint32_t polygon) { // And its outline in `area`.
        area.clear();
        const auto& p = poly(polygon);
        if (!allows(p, who))
            return 0.f;
        if (around) {
            const auto far = glm::max(glm::max(p.low - around->at, around->at - p.high), glm::vec2(0));
            if (!(dot(far, far) < around->within * around->within) || !goes(p.piece))
                return 0.f;
        }
        for (const auto& side : sides(polygon))
            area.push_back(side.at);
        if (around && around->within < 1e6f)
            clip(area, *around);
        float sum = 0;
        for (std::size_t k = 2; k < area.size(); ++k)
            sum += third(area, k);
        return std::max(sum, 0.f);
    };
    double total = 0;
    std::uint32_t chosen = nobody;
    for (const bool pick : {false, true}) {
        const double wanted = pick ? double(std::clamp(roll(), 0.f, 1.f)) * total : 0;
        if (pick && !(total > 0))
            return {};
        total = 0;
        for (std::size_t k = 0; k < near.size() && !(pick && total > wanted); ++k)
            for (std::uint32_t index = near[k], i = 0; i < slots[index].polys.size() && !(pick && total > wanted); ++i)
                if (const float more = size(index << 12 | i); more > 0)
                    total += double(more), chosen = index << 12 | i;
    }
    float left = roll() * size(chosen);
    float u = std::clamp(roll(), 0.f, 1.f), v = std::clamp(roll(), 0.f, 1.f);
    if (u + v > 1)
        u = 1 - u, v = 1 - v;
    std::size_t k = 2;
    for (; k + 1 < area.size() && left >= third(area, k); ++k)
        left -= third(area, k);
    const auto at = clamp(chosen, area[0] + (area[k - 1] - area[0]) * u + (area[k] - area[0]) * v);
    return {chosen, {at.x, height(chosen, at), at.y}, 0};
}

Found World::slide(std::uint32_t start_, glm::vec2 start, glm::vec2 end, const Who& who) const {
    const auto middle = (start + end) * .5f;
    const float round = length(end - start) * .5f + 1e-3f;
    std::vector<std::uint32_t> open{start_};
    glm::vec2 best = clamp(start_, start);
    float away = dot(best - end, best - end);
    auto polygon = start_;
    for (std::size_t i = 0; i < open.size() && open.size() < 256; ++i) {
        const auto place = clamp(open[i], end);
        if (const float d = dot(place - end, place - end); d < away || (i == 0 && d <= away))
            best = place, away = d, polygon = open[i];
        if (away == 0)
            break;
        const auto all = sides(open[i]);
        for (std::size_t k = 0; k < all.size(); ++k) {
            const auto next = all[k].to;
            if (next == nobody || !allows(poly(next), who) || std::ranges::find(open, next) != open.end())
                continue;
            const auto a = all[k].at, b = all[(k + 1) % all.size()].at, p = a + (b - a) * along(a, b, middle);
            if (length(p - middle) <= round)
                open.push_back(next);
        }
    }
    return {polygon, {best.x, height(polygon, best), best.y}, 0};
}
} // namespace detail

using namespace detail;

namespace {
Spot spot(const World& w, const Found& found) { // The public type.
    const auto space = w.space(found.polygon);
    const auto kind = w.poly(found.polygon).kind;
    return {w.seenFrom(0, {found.at, space}), found.polygon, std::uint8_t(kind % crouch), kind >= crouch, w.handle(space)};
}
Hit seen(const World& w, Hit hit, std::uint32_t space) {
    if (space)
        hit.at = World::outOf(w.spaces[space], hit.at), hit.normal = w.spaces[space].turn * hit.normal;
    return hit;
}
} // namespace

std::optional<Spot> Map::nearest(glm::vec3 point, const Reach& reach, const Who& who) const {
    checked(*world, who);
    const auto found = world->nearest(Place{point, nobody}, reach, who);
    if (found.polygon == nobody)
        return std::nullopt;
    return spot(*world, found);
}
bool Map::reaches(glm::vec3 from, glm::vec3 to, const Who& who, const Reach& reach) const {
    checked(*world, who);
    const auto a = world->nearest(Place{from, nobody}, reach, who), b = world->nearest(Place{to, nobody}, reach, who);
    return a.polygon != nobody && b.polygon != nobody && world->way(a.polygon, b.polygon, who) == World::Way::yes;
}
Hit Map::line(const Spot& from, glm::vec3 to, const Who& who) const {
    auto polygon = from.polygon;
    if (!world->there(polygon))
        return {.wall = true, .at = from.at};
    const auto space = world->space(polygon);
    const auto start = world->seenFrom(space, {from.at, 0}), end = world->seenFrom(space, {to, 0});
    return seen(*world, world->walk(polygon, world->clamp(polygon, flat(start)), flat(end), who), space);
}
Hit Map::wall(const Spot& at, float within, const Who& who) const {
    Hit out{.at = at.at, .distance = within};
    if (!world->there(at.polygon))
        return out;
    const auto space = world->space(at.polygon);
    out.at = world->seenFrom(space, {at.at, 0});
    const auto here = flat(out.at);
    std::vector<std::uint32_t> open{at.polygon}, known{at.polygon};
    for (std::size_t i = 0; i < open.size() && open.size() < 1024; ++i) {
        const auto all = world->sides(open[i]);
        for (std::size_t k = 0; k < all.size(); ++k) {
            const auto a = all[k].at, b = all[(k + 1) % all.size()].at, p = a + (b - a) * along(a, b, here);
            const float away = length(p - here);
            if (away >= out.distance)
                continue;
            if (all[k].to != nobody && world->allows(world->poly(all[k].to), who)) {
                if (std::ranges::find(known, all[k].to) == known.end())
                    known.push_back(all[k].to), open.push_back(all[k].to);
                continue;
            }
            const auto edge = b - a;
            const float size = length(edge);
            out.wall = true, out.distance = away, out.at = {p.x, world->height(open[i], p), p.y};
            out.normal = size > 0 ? glm::vec3(-edge.y / size, 0, edge.x / size) : glm::vec3(0);
        }
    }
    return seen(*world, out, space);
}
Spot Map::slide(const Spot& from, glm::vec3 to, const Who& who) const {
    if (!world->there(from.polygon))
        return from;
    const auto space = world->space(from.polygon);
    return spot(*world, world->slide(from.polygon, flat(world->seenFrom(space, {from.at, 0})), flat(world->seenFrom(space, {to, 0})), who));
}
std::optional<Spot> Map::random(const std::function<float()>& roll, const Who& who) const {
    checked(*world, who);
    const auto found = world->random(roll, who);
    return found.polygon == nobody ? std::nullopt : std::optional(spot(*world, found));
}
std::optional<Spot> Map::random(const std::function<float()>& roll, glm::vec3 from, float within, const Who& who) const {
    checked(*world, who);
    const auto start = world->nearest(Place{from, nobody}, {}, who);
    if (start.polygon == nobody || !(within > 0))
        return std::nullopt;
    const Around around{flat(start.at), within, start.polygon};
    const auto found = world->random(roll, who, &around);
    return spot(*world, found.polygon == nobody ? start : found);
}
} // namespace raysynapse::navigation
