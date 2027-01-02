#pragma once
// Internal: crowd simulation. The public interface is in crowd.hpp.
#include "crowd.hpp"
#include "map.hpp"

#include <tuple>
#include <utility>

namespace raysynapse::navigation {
namespace detail {
inline constexpr float ahead = 2.5f;     // Avoidance time horizon for other agents, s.
inline constexpr float aheadWall = .5f;  // The same for walls, s.
inline constexpr std::size_t around = 8; // Maximum number of neighbours, and of walls, per agent.
inline constexpr float diagonal = .70710678f;
inline glm::vec2 turned(glm::vec2 a) { return {-a.y, a.x}; } // Rotated by 90 degrees, from +X towards +Z.
inline glm::vec2 unit(glm::vec2 a) {
    const float size = length(a);
    return size > 1e-6f ? a / size : glm::vec2(0);
}
inline glm::vec3 lift(glm::vec2 a, float y = 0) { return {a.x, y, a.y}; }
inline bool number(glm::vec3 p) { return std::abs(p.x) < 1e6f && std::abs(p.y) < 1e6f && std::abs(p.z) < 1e6f; } // Finite, and within 1,000 km of the origin.

struct Near {
    std::uint32_t index = 0;
    float away = 0; // Squared.
};
struct Walker {
    AgentSettings set;
    std::uint32_t number = 0;
    // Positions and directions are in the coordinates of `space`. A Place names its own space.
    std::uint32_t space = 0, on = 0; // Index of the space, and number of its platform.
    glm::vec3 at{0};
    std::uint32_t polygon = nobody;
    glm::vec2 velocity{0}, wanted{0}, desired{0}, facing{0, 1}, push{0}, before{0};
    Doing doing = Doing::standing;
    Why why = Why::nothing;
    Place goal;        // Current goal.
    std::uint32_t goalOn = 0; // Platform number of the goal.
    glm::vec3 post{0}; // Resting position while it has no goal.
    Place aim, asks;   // Goals of `path` and of the pending request.
    Go how;
    Path path;
    std::size_t next = 0;     // Index of the corner it walks to.
    std::vector<float> after; // Metres from each corner to the end.
    std::size_t aside = 0;    // Up to this corner the path is a detour around standing agents.
    bool leans = false;       // There is no detour: standing agents yield instead.
    std::uint32_t ticket = 0;
    std::uint64_t since = 0; // Step in which the ticket was issued.
    bool direct = false; // The path is provisional until the request is answered.
    bool look = false;   // A route has opened. The path has to be searched again.
    bool free = false;      // The post is not occupied by another agent.
    std::uint8_t tries = 0; // Failed attempts to return to the post.
    bool returning = false; // On its way back to the post after being pushed away. `was` is restored on arrival.
    Doing was = Doing::standing;
    std::uint32_t follows = 0, party = 0;
    float distance = 0;
    float hurry = 0; // Preferred speed with the pace of its group, m/s.
    float left = 0, last = 0, progress = 1, held = 0, asked = 0, touching = 0, idle = 0;
    // Link traversal.
    float crossed = 0;
    bool back = false;
    bool crouched = false;
    std::array<Near, around> near;
    std::uint32_t nears = 0;
    std::vector<std::pair<glm::vec2, glm::vec2>> walls;
    glm::vec2 walled{1e9f}; // Position at which `walls` was collected.
    unsigned care = 0;      // Level of detail. 0 is the highest.
};
struct Use { // Occupancy of a link.
    unsigned count = 0;
    bool back = false;
    std::vector<std::pair<std::uint32_t, bool>> queue; // Waiting agents, and their side of the link.
};
struct Party {
    unsigned count = 0;
    float speed = 0, left = 0;
};

struct Walkers {
    Map* map;
    CrowdSettings set;
    std::uint32_t id = 0, numbers = 0, parties = 0;
    std::uint64_t tick = 0, seen = ~0ull, opened = 0;
    std::vector<Walker> all;
    std::unordered_map<std::uint32_t, std::uint32_t> where; // Agent number to index in `all`.
    std::vector<Agent> agents;
    std::vector<Crossing> crossings;
    std::map<std::uint32_t, Use> uses;
    std::map<std::uint32_t, std::uint32_t> held; // Per link: the part of LinkData::queue that this crowd has added.
    std::optional<glm::vec3> eye;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> grid;
    std::vector<const MarkData*> fresh; // Obstacles that are not built into the tiles yet.
    std::vector<const MarkData*> lately; // Marks that some jumps do not account for yet.
    float cell = 1, largest = 0; // Of the grid of agents, and the largest radius in it.
    std::uint32_t round = 0;

    std::weak_ptr<bool> lives; // Expires with the map.

    Walkers() = default;
    Walkers(const Walkers&) = delete;
    ~Walkers() {
        if (lives.expired())
            return;
        for (auto& w : all)
            forget(w);
        all.clear(), count();
    }
    World& world() const { return Access::of(*map); }
    Walker* find(Member member) {
        keepUp();
        const auto at = where.find(member.number);
        return member.map != id || at == where.end() ? nullptr : &all[at->second];
    }
    Walker* need(Member member, const char* what) {
        auto* out = find(member);
        if (!out)
            world().problem(std::string(what) + "() was given a member that is not in the crowd");
        return out;
    }
    float weight(const Walker& w) const {
        if (w.doing == Doing::crossing)
            return 1000;
        // A blocked agent gets a pseudo-random priority factor, drawn again every two seconds to break symmetric deadlocks.
        // It does not apply on a detour around standing agents.
        const float own = w.held > 1 && !detours(w) ? w.set.weight * float(2u << ((w.number + round * 7919) * 2654435761u >> 16) % 5) : w.set.weight;
        return w.doing == Doing::going || w.doing == Doing::waiting ? own : own * 2; // Standing agents weigh twice as much, so that moving ones avoid them.
    }

    // ---- Paths ----
    Place placeOf(const Walker& w) const { return {w.at, w.space}; }
    Place target(const Walker& w) const { return w.returning ? Place{w.post, w.space} : w.goal; }
    // Each corner of a path is stored in its own space.
    Place cornerOf(const Path& path, std::size_t i) const {
        const auto space = world().indexOf(path.corners[i].on.number);
        return {path.corners[i].local, space == nobody ? 0 : space};
    }
    bool sunk(const Path& path, std::size_t from = 0) const { // Whether it crosses a platform that no longer exists.
        return std::ranges::any_of(std::span(path.corners).subspan(std::min(from, path.corners.size())), [&](const Corner& c) { return world().indexOf(c.on.number) == nobody; });
    }
    float between(const Place& a, const Place& b) const { return world().between(a, b); }
    glm::vec3 seenBy(const Walker& w, const Place& place) const { return world().seenFrom(w.space, place); }
    // Resolves a world position to the static world or to a platform.
    Place whereIs(glm::vec3 at, const Who& who) const {
        const auto& m = world();
        if (m.spaces.size() < 2)
            return {at, 0};
        const auto found = m.nearest(Place{at, nobody}, reach(who), who);
        const auto space = found.polygon == nobody ? 0 : m.space(found.polygon);
        return {m.seenFrom(space, {at, 0}), space};
    }
    void aimFor(Walker& w, const Place& goal) { w.goal = goal, w.goalOn = world().spaces[goal.space].number; }
    void enter(Walker& w, std::uint32_t space) { // Changes the space. The caller sets the position.
        const auto& m = world();
        if (space == w.space)
            return;
        const auto turn = [&](glm::vec2 a) {
            const auto out = w.space ? m.spaces[w.space].turn * lift(a) : lift(a);
            return flat(space ? glm::conjugate(m.spaces[space].turn) * out : out);
        };
        const auto facing = unit(turn(w.facing));
        w.velocity = turn(w.velocity), w.wanted = turn(w.wanted), w.facing = facing == glm::vec2(0) ? glm::vec2(0, 1) : facing;
        w.space = space, w.on = m.spaces[space].number, w.nears = 0, w.walled = glm::vec2(1e9f);
    }
    // Takes a finished answer first. A queued request keeps its turn. A running search continues for at least 30 steps
    // before it is replaced, so a caller can change the goal in every step.
    void ask(Walker& w) {
        auto& m = world();
        hear(w);
        const auto to = target(w);
        w.asked = 0;
        if (w.ticket) {
            const auto waits = std::ranges::lower_bound(m.requests, w.ticket, {}, &Request::number);
            if (waits != m.requests.end() && waits->number == w.ticket) {
                waits->from = placeOf(w), waits->to = w.asks = to, waits->who = w.set.who;
                return;
            }
            if (tick < w.since + 30 || between(to, w.asks) < .1f * between(to, placeOf(w)))
                return;
            forget(w);
        }
        w.asks = to, w.since = tick, w.ticket = m.ask(placeOf(w), w.asks, w.set.who, reach(w.set.who));
    }
    void hear(Walker& w) {
        if (!w.ticket)
            return;
        auto path = world().take(w.ticket);
        if (!path)
            return;
        w.ticket = 0;
        if (w.doing == Doing::crossing || waitsFor(w, *path)) // It searches again after the crossing.
            return;
        release(w);
        if (w.doing == Doing::waiting)
            w.doing = Doing::going;
        if (w.doing != Doing::going)
            return;
        if (sunk(*path) || !world().fresh(*path, w.set.who)) // The ground has changed since the map has answered.
            ask(w);
        else
            accept(w, std::move(*path), w.asks);
    }
    void current(Walker& w) { // The ground can have changed since the last step.
        if (seen != world().changes && w.doing != Doing::crossing)
            settle(w);
    }
    const Body& bodyOf(const Walker& w) const { return world().body(w.set.who.body); }
    Reach reach(const Who& who) const {
        const auto& body = world().body(who.body);
        return {.side = std::max(1.f, body.radius * 3), .up = body.height * .5f, .down = body.height};
    }
    void forget(Walker& w) {
        if (w.ticket)
            map->forget({std::exchange(w.ticket, 0), world().id});
    }
    // Direct path to the goal, if no wall blocks it and it crosses only the cheapest kind of surface.
    bool straight(Walker& w) {
        auto& m = world();
        if (w.polygon == nobody || w.goal.space != w.space)
            return false;
        float least = never;
        for (std::size_t kind = 0; kind < m.tilesOf.size(); ++kind)
            if (m.used >> kind & 1)
                least = std::min(least, World::priceOf(kind, w.set.who));
        auto polygon = w.polygon;
        std::vector<std::uint32_t> through{polygon};
        const auto hit = m.walk(polygon, flat(w.at), flat(w.goal.at), w.set.who, &through);
        const bool cheap = std::ranges::all_of(through, [&](std::uint32_t p) { return World::priceOf(m.poly(p).kind, w.set.who) <= least; });
        if (!hit.wall && cheap && std::abs(hit.at.y - w.goal.at.y) < bodyOf(w).height * .5f) {
            Path path;
            path.is = Is::complete, path.version = m.changes, path.polygons = std::move(through);
            path.corners = straightTo(w, hit.at);
            forget(w), accept(w, std::move(path), w.goal);
            return true;
        }
        if (hit.distance > 1 && !w.next) { // Provisional path until the search is answered.
            Path path;
            path.is = Is::complete, path.version = m.changes, path.corners = straightTo(w, hit.at);
            accept(w, std::move(path), w.goal), w.direct = true;
        }
        return false;
    }
    std::vector<Corner> straightTo(const Walker& w, glm::vec3 to) const {
        const auto on = world().handle(w.space);
        return {{w.at, {}, on, w.at}, {to, {}, on, to}};
    }
    void accept(Walker& w, Path&& path, const Place& aim) {
        leave(w);
        w.path = std::move(path), w.next = 1, w.aside = 0, w.direct = false, w.aim = aim;
        w.after.assign(w.path.corners.size(), 0);
        for (std::size_t i = w.path.corners.size(); i-- > 1;)
            w.after[i - 1] = w.after[i] + between(cornerOf(w.path, i), cornerOf(w.path, i - 1));
        w.why = w.path.is == Is::ends ? Why::unreachable : w.path.is == Is::notLoaded ? Why::notLoaded : w.path.is == Is::none ? Why::noGround : Why::nothing;
        if (w.path.is == Is::none || w.path.corners.size() < 2)
            rest(w, w.path.is == Is::complete ? Doing::arrived : Doing::stopped);
        w.last = left(w);
    }
    float left(const Walker& w) const {
        return w.next && w.next < w.path.corners.size() ? length(w.path.corners[w.next].at - w.at) + w.after[w.next] : 0;
    }
    void rest(Walker& w, Doing doing) {
        leave(w);
        w.doing = doing, w.post = w.at, w.next = 0, w.aside = 0, w.held = 0, w.progress = 1, w.left = 0, w.party = 0, w.leans = false;
        w.path = {};
        forget(w);
    }
    void fail(Walker& w) { // To return to its post. After three attempts the current position becomes the post, so that a dense crowd settles.
        w.free = false, w.idle = -2;
        if (++w.tries >= 3)
            w.post = w.at, w.tries = 0;
    }
    void depart(Walker& w, const Place& goal, const Go& how) {
        const bool goes = w.doing == Doing::going || w.doing == Doing::waiting, same = goes && w.next && !w.direct;
        w.how = how;
        if (goes && !w.returning && between(goal, w.goal) < 1e-4f && (w.ticket ? between(goal, w.asks) < 1e-4f : same))
            return; // It is on its way there.
        aimFor(w, goal), w.why = Why::nothing, w.touching = 0, w.returning = false, w.free = false;
        w.left = between(goal, placeOf(w)); // Estimate until the path is known.
        if (w.doing == Doing::crossing)
            return; // The new path starts at the other end.
        if (!same)
            leave(w), w.next = 0, w.path = {}, w.doing = Doing::going, w.held = 0, w.progress = 1;
        current(w);
        if (!straight(w))
            ask(w);
    }
    void home(Walker& w) { // Returns to the post after being pushed away. Goal and reason are preserved.
        const auto keep = std::tuple(w.goal, w.goalOn, w.how, w.why);
        depart(w, {w.post, w.space}, {});
        std::tie(w.goal, w.goalOn, w.how, w.why) = keep, w.returning = true;
    }
    void halt(Walker& w) { // On a link the crossing is completed first.
        w.follows = 0, w.party = 0, w.why = Why::nothing;
        if (w.doing == Doing::crossing)
            forget(w), w.returning = false, w.how = {}, aimFor(w, cornerOf(w.path, w.next + 1));
        else
            release(w), rest(w, Doing::standing);
    }

    // ---- One step ----
    void settle(Walker& w) { // Snaps the agent to the current mesh.
        auto& m = world();
        const auto& body = bodyOf(w);
        const auto found = m.nearest(w.at, {.side = body.radius * 1.5f, .up = body.step * 1.5f, .down = body.step * 2}, w.set.who, w.space);
        w.polygon = found.polygon;
        if (found.polygon != nobody && length(found.at - w.at) < .02f)
            w.at = found.at;
        else if (length(flat(found.at) - flat(w.at)) >= .02f)
            w.polygon = nobody; // Too far to snap. steer() leads it back to the mesh.
        w.walled = glm::vec2(1e9f);
    }
    // Its tile is not loaded. The agent keeps its position until it is.
    bool parked(const Walker& w) const { return w.polygon == nobody && w.doing != Doing::crossing && !w.space && world().missing(w.at, 0, w.set.who.body); }
    void grids() {
        cell = largest = 0;
        for (const auto& w : all)
            cell = std::max(cell, w.set.radius * 6 + w.set.speed * .8f), largest = std::max(largest, w.set.radius);
        cell = std::clamp(cell, .5f, std::max(64.f, largest * 6)); // A high speed alone does not widen it further.
        grid.clear();
        for (std::uint32_t i = 0; i < all.size(); ++i)
            grid.emplace_back(place(cellX(all[i]), int(std::floor(spot(all[i]).z / cell))), i);
        detail::sort(grid);
    }
    // Position for avoidance: the landing point from 0.25 s after the start of a jump.
    static const glm::vec3& spot(const Walker& w) { return w.doing == Doing::crossing && w.crossed > .25f && w.path.corners[w.next].jumps ? w.path.corners[w.next + 1].local : w.at; }
    int cellX(const Walker& w) const { return int(std::floor(spot(w).x / cell)) + int(w.space) * spaceApart; } // Every space has its own cells.
    static std::uint64_t place(int x, int z) { return std::uint64_t(std::uint32_t(x) ^ 0x80000000u) << 32 | (std::uint32_t(z) ^ 0x80000000u); }
    void neighbours(Walker& w, std::uint32_t self) {
        w.nears = 0;
        const int cx = cellX(w), cz = int(std::floor(spot(w).z / cell));
        for (int x = cx - 1; x <= cx + 1; ++x) {
            auto at = std::ranges::lower_bound(grid, std::pair(place(x, cz - 1), 0u));
            for (const auto end = place(x, cz + 1); at != grid.end() && at->first <= end; ++at) {
                if (at->second == self)
                    continue;
                const auto& other = all[at->second];
                const auto &here = spot(w), &there = spot(other);
                const auto away = flat(there) - flat(here);
                float size = dot(away, away);
                if (size > cell * cell || std::abs(there.y - here.y) > bodyOf(there.y > here.y ? w : other).height)
                    continue;
                if (other.set.radius != w.set.radius) // With different radii the distance between the surfaces decides.
                    size = std::sqrt(size) - (other.set.radius - w.set.radius), size = std::max(size, 0.f) * std::max(size, 0.f);
                if (w.nears == around && size >= w.near[around - 1].away)
                    continue;
                std::size_t i = w.nears < around ? w.nears++ : around - 1; // The nearest first.
                for (; i && w.near[i - 1].away > size; --i)
                    w.near[i] = w.near[i - 1];
                w.near[i] = {at->second, size};
            }
        }
    }

    // Preferred velocity, without avoidance.
    void steer(Walker& w, float dt) {
        auto& m = world();
        w.desired = glm::vec2(0);
        const auto here = flat(w.at);
        if (w.doing == Doing::going || w.doing == Doing::waiting) {
            if (!w.next || w.next >= w.path.corners.size())
                return;
            const auto& way = w.path.corners;
            const auto step = bodyOf(w).step;
            const auto to = [&](std::size_t i) { return length(flat(way[i].at) - here); };
            // A corner is skipped as soon as the one after it can be reached in a straight line.
            const auto sees = [&](std::size_t i) {
                auto polygon = w.polygon;
                const auto hit = m.walk(polygon, here, flat(way[i].at), w.set.who);
                return (!hit.wall || length(flat(hit.at) - flat(way[i].at)) < .02f) && std::abs(hit.at.y - way[i].at.y) < step * 2;
            };
            if (w.polygon != nobody && (tick + w.number) % 3 == 0) {
                while (w.next + 1 < way.size() && !way[w.next].leaves() && (!detours(w) || passes(w, here, flat(way[w.next + 1].at))) && sees(w.next + 1))
                    ++w.next;
                const auto through = [&](const Path& detour, std::size_t upTo) { // Replaces the path up to a corner by a detour.
                    auto path = std::move(w.path);
                    path.corners.erase(path.corners.begin(), path.corners.begin() + std::ptrdiff_t(upTo));
                    path.corners.insert(path.corners.begin(), detour.corners.begin(), detour.corners.end() - 1);
                    path.polygons.insert(path.polygons.end(), detour.polygons.begin(), detour.polygons.end());
                    const auto keep = std::tuple(w.why, w.last, w.direct, w.aside >= upTo ? w.aside - upTo + detour.corners.size() - 1 : 0);
                    accept(w, std::move(path), w.aim);
                    std::tie(w.why, w.last, w.direct, w.aside) = keep;
                };
                if (to(w.next) > .05f && !sees(w.next)) { // It was pushed off its path.
                    const auto detour = m.path(placeOf(w), {way[w.next].at, w.space}, w.set.who, reach(w.set.who));
                    if (detour && detour.corners.size() > 2)
                        through(detour, w.next);
                    else if (!detour && !w.ticket)
                        ask(w);
                } else if (w.next + 1 < way.size() && !way[w.next].leaves() && dot(here - flat(way[w.next].at), flat(way[w.next].at - way[w.next - 1].at)) > 0) { // It has overshot the corner.
                    const auto detour = m.path(placeOf(w), {way[w.next + 1].at, w.space}, w.set.who, reach(w.set.who));
                    if (detour && !std::ranges::any_of(detour.corners, &Corner::leaves) && detour.length < to(w.next) + length(way[w.next + 1].at - way[w.next].at) - .05f)
                        through(detour, w.next + 1);
                }
            }
            while (w.next + 1 < w.path.corners.size() && !w.path.corners[w.next].leaves() && to(w.next) < .05f)
                ++w.next;
            const auto& corner = w.path.corners[w.next];
            auto target = flat(corner.at);
            const bool last = w.next + 1 == w.path.corners.size();
            const float away = length(target - here);
            if (!last && !corner.leaves() && w.nears > 2 && !detours(w)) { // In a crowd each agent passes the corner in a lane of its own.
                const auto in = unit(target - here), out = unit(flat(w.path.corners[w.next + 1].at) - target);
                const auto outward = unit(in - out); // Towards the outside of the bend.
                const float lane = float(w.number * 2654435761u >> 24) / 255 * std::min(1.5f, .25f * float(w.nears));
                target += outward * std::min(lane, away * .5f);
            }
            const float slower = w.crouched ? w.set.creep : 1;
            float speed = w.set.speed * w.how.pace;
            if (w.party)
                if (const auto& party = marching[w.party]; party.count > 1) // Members behind the group walk slightly faster, those ahead slower.
                    speed = std::min(w.set.speed * w.how.pace * 1.1f, party.speed * std::clamp(1 + (w.left - party.left / float(party.count)) * .15f, .5f, 1.15f));
            if (w.leans || detours(w)) { // Slower between standing agents, and slowest where they have to yield. Both grow with the radius: 1.4 and 0.7 m/s at 0.3 m.
                const float size = w.set.radius / .3f;
                speed = std::min(speed, w.leans ? .7f * size : std::max(1.4f * size, speed * .6f));
            }
            w.hurry = speed *= slower;
            if (last || corner.link) { // Limited by the braking distance.
                const float room = std::max(0.f, away - (corner.link ? 0 : w.how.stop * .5f));
                speed = std::min(speed, std::sqrt(2 * w.set.acceleration * .7f * room) + (corner.link ? .1f : 0));
            }
            w.desired = unit(target - here) * std::min(speed, away / dt);
        } else if (w.doing != Doing::crossing) { // Back to the post once it is no longer pushed.
            const auto away = flat(w.post) - here;
            const float size = length(away);
            if (size < w.set.radius * .3f)
                w.free = false, w.tries = 0;
            else if (w.idle < .5f)
                w.free = false, w.last = size;
            else if (w.free && w.idle > 5) { // Check for progress.
                if (w.last - size < w.set.radius)
                    fail(w);
                else
                    w.idle = .5f, w.last = size;
            }
            else if ((tick + w.number) % 8 == 0) // Waits while the post is taken by an agent that belongs there.
                w.free = std::ranges::none_of(all, [&](const Walker& o) {
                    return &o != &w && o.space == w.space && o.doing != Doing::going && o.doing != Doing::waiting && length(flat(o.at) - flat(w.post)) < (o.set.radius + w.set.radius) * .9f && length(flat(o.at) - flat(o.post)) < o.set.radius && std::abs(o.at.y - w.post.y) < bodyOf(w).height;
                });
            if (w.free && size > std::max(1.f, w.set.radius * 3) && w.idle > 1) {
                w.was = w.doing;
                home(w);
            } else if (w.free)
                w.desired = away / size * std::min(w.set.speed * .3f, size * 2);
        }
        if (parked(w))
            w.desired = glm::vec2(0);
        else if (w.polygon == nobody && w.doing != Doing::crossing) { // Leaves an obstacle that was placed over it.
            const auto found = m.nearest(w.at, {.side = 4, .up = bodyOf(w).height, .down = bodyOf(w).height}, w.set.who, w.space);
            if (found.polygon != nobody)
                w.desired = unit(flat(found.at) - here) * std::min(w.set.speed, length(flat(found.at) - here) / dt);
        }
    }

    // Samples velocities around the last choice. The cost is the deviation from the preferred velocity and the time to
    // collision.
    void choose(Walker& w) {
        struct Other {
            glm::vec2 at, base; // Relative position, and the offset of the relative velocity.
            float share, c, size; // Inverse share of the avoidance, squared distance minus squared `size`, and the sum of the radii.
            float later;
        };
        std::array<Other, around> others;
        std::size_t count = 0;
        const auto here = flat(w.at);
        const float mine = weight(w), body = w.set.radius;
        const bool stands = dot(w.desired, w.desired) < 1e-4f;
        const std::size_t most = w.care == 0 ? around : w.care == 1 ? 6 : 3;
        for (std::size_t i = 0; i < std::min<std::size_t>(w.nears, most); ++i) {
            const auto& o = all[w.near[i].index];
            const float share = weight(o) / (mine + weight(o));
            const auto velocity = &spot(o) == &o.at ? o.velocity : glm::vec2(0);
            if (share < .02f || (stands && &spot(o) == &o.at && dot(velocity, velocity) < .01f))
                continue;
            if ((w.leans && yields(o, w)) || (detours(w) && posted(o))) // The path already leads past them, or they yield.
                continue;
            const auto at = flat(spot(o)) - here;
            const float size = (body + o.set.radius) * 1.05f;
            const float mineToDo = std::max(share, .5f); // Right of way delays the reaction (`later`). The share stays at one half or more.
            others[count++] = {at, w.velocity * (1 / mineToDo - 1) + velocity, 1 / mineToDo, dot(at, at) - size * size, size, std::max(1.f, .5f / share)};
        }
        // Walls are ignored on the run-up to a jump.
        const bool off = w.next && w.next < w.path.corners.size() && w.path.corners[w.next].jumps && length(flat(w.path.corners[w.next].at) - here) < std::max(1.f, w.set.speed * aheadWall);
        const auto walls = std::span(w.walls).first(off ? 0 : w.walls.size());
        if (!count && walls.empty()) {
            w.wanted = w.desired;
            return;
        }
        const float top = std::max(w.set.speed * std::max(1.f, w.how.pace) * (w.crouched ? w.set.creep : 1), .1f);
        const float patience = w.next + 1 == w.path.corners.size() && w.left < w.set.radius * 5 ? 4 : .5f; // Seconds. Longer near the goal.
        const float hurry = stands ? 0 : std::min(2.5f, std::max(0.f, w.held - patience)); // Cost of standing still, which grows while it is blocked.
        const auto score = [&](glm::vec2 v, float worst) {
            float cost = 2 * length(v - w.desired) / top + .75f * length(v - w.velocity) / top + hurry * std::max(0.f, 1 - length(v) / top);
            if (cost >= worst)
                return cost;
            float first = ahead, side = 0;
            for (std::size_t i = 0; i < count; ++i) {
                const auto& o = others[i];
                const auto to = v * o.share - o.base; // Relative velocity.
                const float b = dot(to, o.at), a = dot(to, to);
                if (b <= 0)
                    continue;
                if (o.c <= 0) { // Already overlapping: only separating velocities are free of cost.
                    first = std::min(first, .02f * std::min(o.later, 4.f));
                    continue;
                }
                const float disc = b * b - a * o.c, soon = 1 - b / (a * ahead);
                if (soon > 0) { // Others are to pass on the left. A near miss on the other side costs most.
                    const float miss = cross(to, o.at) / std::sqrt(a);
                    side += soon * std::max(0.f, 1 - std::abs(miss + .5f * o.size) / (1.5f * o.size));
                }
                if (disc > 0)
                    first = std::min(first, (b - std::sqrt(disc)) / a * o.later);
            }
            if (count)
                cost += set.sideways * side / float(count);
            for (const auto& [a, b] : walls) {
                const auto edge = b - a;
                const float into = -cross(edge, v);
                if (into <= 0 || into * into < .2f * dot(edge, edge) * dot(v, v)) // Nearly parallel: it slides along the wall.
                    continue;
                const float t = cross(edge, here - a) / into;
                if (t >= aheadWall || t < 0)
                    continue;
                const float s = dot(here + v * t - a, edge) / std::max(dot(edge, edge), 1e-9f);
                if (s >= 0 && s <= 1)
                    first = std::min(first, std::max(t, .05f) * ahead / aheadWall);
            }
            return cost + 2.5f * (1 / (.1f + first / ahead) - 1 / 1.1f);
        };
        static constexpr float directions[8][2]{{1, 0}, {diagonal, diagonal}, {0, 1}, {-diagonal, diagonal}, {-1, 0}, {-diagonal, -diagonal}, {0, -1}, {diagonal, -diagonal}};
        auto best = w.desired;
        float least = score(best, 1e30f);
        const auto consider = [&](glm::vec2 v) {
            const float size = length(v);
            if (size > top)
                v *= top / size;
            if (const float cost = score(v, least); cost < least)
                least = cost, best = v;
        };
        consider(w.wanted), consider(w.velocity), consider(glm::vec2(0));
        auto forward = unit(w.desired);
        if (forward == glm::vec2(0))
            forward = unit(w.velocity);
        if (forward == glm::vec2(0))
            forward = {1, 0};
        const auto side = turned(forward);
        const auto ring = [&](glm::vec2 centre, float radius) {
            for (const auto& d : directions)
                consider(centre + (forward * d[0] + side * d[1]) * radius);
        };
        ring(glm::vec2(0), top);
        if (w.care < 2)
            ring(glm::vec2(0), top * .5f);
        for (float radius = top * .3f; radius > top * (w.care ? .1f : .04f); radius *= .5f)
            ring(best, radius);
        if (stands && dot(best, best) < .25f && score(glm::vec2(0), 1e30f) < least + .2f)
            best = glm::vec2(0); // Standing agents ignore small gains.
        w.wanted = best;
    }

    // ---- Detours around standing agents ----
    static bool detours(const Walker& w) { return w.next && w.next <= w.aside; }
    static bool posted(const Walker& o) { return o.doing == Doing::standing || o.doing == Doing::arrived || o.doing == Doing::stopped; }
    // Whether a standing agent yields to a blocked one. It does not at ten times the weight, or at 1000 and more.
    static bool yields(const Walker& o, const Walker& w) { return posted(o) && !o.set.driven && o.set.weight < std::min(w.set.weight * 10, 1000.f); }
    static bool clear(glm::vec2 from, glm::vec2 to, glm::vec2 at, float room) { // Whether a segment stays outside a circle.
        const auto way = to - from;
        const auto off = from + way * std::clamp(dot(at - from, way) / std::max(dot(way, way), 1e-9f), 0.f, 1.f) - at;
        return dot(off, off) >= room * room;
    }
    bool passes(const Walker& w, glm::vec2 from, glm::vec2 to) const {
        return std::ranges::all_of(std::span(w.near).first(w.nears), [&](const Near& one) {
            const auto& o = all[one.index];
            return !posted(o) || clear(from, to, flat(o.at), o.set.radius + w.set.radius);
        });
    }
    struct Post { // A standing agent, and the clearance around it.
        glm::vec2 at{0};
        float room = 0, away = 0;
    };
    struct Spot { // Candidate corner of a detour.
        glm::vec2 at{0};
        std::uint32_t polygon = nobody, from = nobody; // `from` is the predecessor.
        float y = 0, gone = 1e30f;
        bool done = false;
    };
    std::vector<Post> posts; // Scratch buffers of aroundThem().
    std::vector<Spot> spots;
    enum class Outcome { needless, found, shut };
    // Searches a visibility graph for a detour around standing agents within `reach_`, back to the furthest point of the path
    // that it can reach. Distances grow with the bodies, so that large agents decide as small ones do.
    Outcome aroundThem(Walker& w, bool all_) {
        const auto& m = world();
        const auto here = flat(w.at);
        posts.clear();
        const auto sizeWith = [&](float other) { return (w.set.radius + other) / .6f; }; // 1 for two bodies with a radius of 0.3 m.
        float size = sizeWith(w.set.radius);
        const int cx = cellX(w), cz = int(std::floor(w.at.z / cell)), cells = std::max(1, int(std::ceil(4 * sizeWith(largest) / cell)));
        for (int x = cx - cells; x <= cx + cells; ++x) {
            auto at = std::ranges::lower_bound(grid, std::pair(place(x, cz - cells), 0u));
            for (const auto end = place(x, cz + cells); at != grid.end() && at->first <= end; ++at) {
                const auto& o = all[at->second];
                if (&o == &w || !posted(o) || (!all_ && yields(o, w)) || std::abs(o.at.y - w.at.y) > bodyOf(w).height)
                    continue;
                const float away = length(flat(o.at) - here), room = o.set.radius + w.set.radius;
                if (const float pair = sizeWith(o.set.radius); away < 4 * pair)
                    posts.push_back({flat(o.at), std::min(room, away * .999f), away}), size = std::max(size, pair); // They may touch already.
            }
        }
        const float reach_ = 4 * size;
        if (posts.empty())
            return Outcome::needless;
        std::ranges::stable_sort(posts, {}, &Post::away);
        if (posts.size() > 10)
            posts.resize(10);
        const auto free = [&](glm::vec2 a, glm::vec2 b, float part = .999f) { return std::ranges::all_of(posts, [&](const Post& one) { return clear(a, b, one.at, one.room * part); }); };
        // Samples the path every 0.25 m, or wider for large bodies. Goals are the samples beyond the first one that is blocked.
        spots.assign(1, {here, w.polygon, nobody, w.at.y, 0, false});
        const auto& way = w.path.corners;
        std::vector<std::size_t> corner; // Per goal, the index of the path corner that follows.
        std::size_t first = 0; // The first goal beyond a standing agent.
        bool met = false, tight = false;
        float gone = 0;
        auto last = here;
        for (std::size_t i = w.next; i < way.size() && gone < reach_; ++i) {
            const auto to = flat(way[i].at), from = last;
            const int pieces = std::max(1, int(std::ceil(length(to - from) / (.25f * size))));
            for (int k = 1; k <= pieces && gone < reach_; ++k) {
                const auto next = k == pieces ? to : from + (to - from) * (float(k) / float(pieces));
                const bool open = free(last, next);
                met |= !open, tight |= !free(last, next, 1.35f), gone += length(next - last);
                if (!open && !first)
                    first = spots.size();
                if (free(next, next) && (!open || k == pieces || gone >= reach_))
                    spots.push_back({next, nobody, nobody, 0, 1e30f, false}), corner.push_back(i);
                last = next;
            }
            if (way[i].leaves())
                break;
        }
        const auto goals = spots.size() - 1;
        if (!tight || (!met && !goals))
            return Outcome::needless;
        first = std::max<std::size_t>(first, 1);
        if (goals < first)
            return Outcome::shut;
        // Candidates: 12 around each standing agent, and the corners of walls.
        static constexpr float ring[3][2]{{1, 0}, {.8660254f, .5f}, {.5f, .8660254f}};
        for (const auto& one : posts)
            for (int k = 0; k < 12; ++k) {
                glm::vec2 d(ring[k % 3][0], ring[k % 3][1]);
                for (int quarter = k / 3; quarter; --quarter)
                    d = turned(d);
                const auto at = one.at + d * (one.room * 1.0355f); // 1 / cos(15 degrees): the sides of the 12-gon stay outside the circle.
                if (free(at, at))
                    spots.push_back({at, nobody, nobody, 0, 1e30f, false});
            }
        std::array<std::uint32_t, 32> open{w.polygon};
        std::size_t count = 1;
        for (std::size_t i = 0; i < count; ++i)
            for (const auto& side : m.sides(open[i])) {
                if (side.corner == 1 && length(side.at - here) < reach_ && free(side.at, side.at) && std::ranges::none_of(std::span(spots).subspan(1), [&](const Spot& one) { return one.at == side.at; }))
                    spots.push_back({side.at, nobody, nobody, 0, 1e30f, false});
                if (side.to != nobody && count < open.size() && m.allows(m.poly(side.to), w.set.who) && std::find(open.begin(), open.begin() + std::ptrdiff_t(count), side.to) == open.begin() + std::ptrdiff_t(count))
                    open[count++] = side.to;
            }
        const auto goal = spots[goals].at;
        while (!spots[goals].done) {
            std::size_t best = 0;
            float least = 1e30f;
            for (std::size_t i = 0; i < spots.size(); ++i)
                if (const auto& one = spots[i]; !one.done && one.gone < 1e30f)
                    if (const float cost = one.gone + length(goal - one.at); cost < least)
                        least = cost, best = i;
            if (least == 1e30f)
                break;
            spots[best].done = true;
            const auto a = spots[best];
            for (auto& b : spots) {
                const float sum = a.gone + length(b.at - a.at);
                if (b.done || sum >= b.gone || !free(a.at, b.at))
                    continue;
                auto polygon = a.polygon;
                const auto hit = m.walk(polygon, a.at, b.at, w.set.who);
                if (!hit.wall && std::abs(hit.at.y - a.y) < bodyOf(w).height * .5f)
                    b.gone = sum, b.from = std::uint32_t(best), b.polygon = polygon, b.y = hit.at.y;
            }
        }
        std::size_t end = goals;
        while (end >= first && !spots[end].done)
            --end;
        if (end < first)
            return Outcome::shut;
        const auto on = world().handle(w.space);
        std::vector<Corner> bent;
        for (auto i = std::uint32_t(end); i != nobody; i = spots[i].from) {
            const glm::vec3 at(spots[i].at.x, spots[i].y, spots[i].at.y);
            bent.push_back({at, {}, on, at});
        }
        std::ranges::reverse(bent);
        auto path = std::move(w.path);
        for (std::size_t i = 1; i < bent.size(); ++i) {
            auto polygon = spots[0].polygon;
            for (const auto& one : spots)
                if (one.done && one.at == flat(bent[i - 1].at))
                    polygon = one.polygon;
            (void)m.walk(polygon, flat(bent[i - 1].at), flat(bent[i].at), w.set.who, &path.polygons);
        }
        const auto then = corner[end - 1];
        const auto bends = bent.size() - 1;
        if (flat(bent.back().at) == flat(path.corners[then].at)) // The original corner is kept, because it can carry a link.
            bent.pop_back();
        bent.insert(bent.end(), path.corners.begin() + std::ptrdiff_t(then), path.corners.end());
        path.corners = std::move(bent);
        const auto keep = std::tuple(w.why, w.direct);
        accept(w, std::move(path), w.aim);
        std::tie(w.why, w.direct) = keep, w.aside = bends;
        return Outcome::found;
    }
    // Blocked by standing agents. It takes a detour, or without one passes through those that yield.
    void squeeze(Walker& w) {
        if (w.polygon == nobody || !w.next || w.next >= w.path.corners.size())
            return;
        if (w.held < 10 && w.left < w.how.stop + w.set.radius * 8) // This near to the goal finish() can end the walk.
            return;
        w.leans = aroundThem(w, true) == Outcome::shut && aroundThem(w, false) != Outcome::shut;
    }

    void edges(Walker& w) { // Collects the nearest walls.
        auto& m = world();
        const auto here = flat(w.at);
        if (length(here - w.walled) < w.set.radius * .5f)
            return;
        w.walled = here, w.walls.clear();
        if (w.polygon == nobody || w.doing == Doing::crossing) // A link can pass over unrelated polygons.
            return;
        const float within = std::max(w.set.speed * aheadWall, w.set.radius * 2) + w.set.radius * .5f;
        std::array<float, around> away;
        std::array<std::uint32_t, 48> open;
        std::size_t count = 1;
        open[0] = w.polygon;
        for (std::size_t i = 0; i < count; ++i) {
            const auto sides = m.sides(open[i]);
            for (std::size_t k = 0; k < sides.size(); ++k) {
                const auto a = sides[k].at, b = sides[(k + 1) % sides.size()].at, edge = b - a;
                const float t = std::clamp(dot(here - a, edge) / std::max(dot(edge, edge), 1e-9f), 0.f, 1.f), size = length(a + edge * t - here);
                if (size > within)
                    continue;
                const auto to = sides[k].to;
                if (to != nobody && m.allows(m.poly(to), w.set.who)) {
                    if (count < open.size() && std::find(open.begin(), open.begin() + std::ptrdiff_t(count), to) == open.begin() + std::ptrdiff_t(count))
                        open[count++] = to;
                    continue;
                }
                if (w.walls.size() == around && size >= away[around - 1])
                    continue;
                if (w.walls.size() < around)
                    w.walls.emplace_back();
                std::size_t j = w.walls.size() - 1;
                for (; j && away[j - 1] > size; --j)
                    away[j] = away[j - 1], w.walls[j] = w.walls[j - 1];
                away[j] = size, w.walls[j] = {a, b};
            }
        }
    }

    // Moves along the mesh, limited by walls and by obstacles that are not built in yet.
    void slide(Walker& w, glm::vec2 to) {
        auto& m = world();
        for (const auto* mark : fresh) {
            if (mark->space != w.space)
                continue;
            if (covers(mark->mark, w, to, w.at.y) && !covers(mark->mark, w, flat(w.at), w.at.y))
                return;
        }
        if (parked(w))
            return;
        if (w.polygon == nobody) { // Off the mesh: it moves freely until it reaches a polygon.
            w.at.x = to.x, w.at.z = to.y;
            const auto found = m.nearest(w.at, {.side = .03f, .up = bodyOf(w).height, .down = bodyOf(w).height}, w.set.who, w.space);
            if (found.polygon != nobody)
                w.polygon = found.polygon, w.at = found.at;
            return;
        }
        if (!m.there(w.polygon))
            return;
        const auto found = m.slide(w.polygon, flat(w.at), to, w.set.who);
        w.at = found.at, w.polygon = found.polygon;
    }

    // ---- Links ----
    // Reports to the search how many agents are held up at each link.
    void count() {
        auto& links = world().links;
        for (const auto& [number, many] : held)
            if (const auto at = links.find(number); at != links.end())
                at->second.queue -= std::min(at->second.queue, many);
        held.clear();
        for (const auto& w : all)
            if (w.doing == Doing::waiting || (w.doing == Doing::going && w.held > .5f))
                for (std::size_t i = w.next; i && i < w.path.corners.size(); ++i)
                    if (const auto link = w.path.corners[i].link) {
                        ++held[link.number];
                        break;
                    }
        for (const auto& [number, many] : held)
            if (const auto at = links.find(number); at != links.end())
                at->second.queue += many;
    }
    // After a route has opened, a few agents in each step search again.
    void reconsider() {
        auto& m = world();
        if (std::exchange(opened, m.opened) != m.opened)
            for (auto& w : all)
                w.look = w.doing == Doing::going || w.doing == Doing::waiting;
        std::size_t most = 4 + all.size() / 64;
        for (auto& w : all) {
            if (!w.look)
                continue;
            if (!most || m.requests.size() > 8)
                return;
            w.look = false;
            if (!w.ticket && (w.doing == Doing::going || w.doing == Doing::waiting))
                ask(w), --most;
        }
    }
    // Whether the answer begins with the link that it already waits for. It then keeps its place in the queue.
    bool waitsFor(const Walker& w, const Path& path) const {
        if (w.doing != Doing::waiting || !w.next || w.next >= w.path.corners.size() || !w.path.corners[w.next].link || !world().fresh(w.path, w.set.who))
            return false; // There is no path right after a load.
        const auto first = std::ranges::find_if(path.corners, [](const Corner& corner) { return bool(corner.link); });
        return first != path.corners.end() && first->link == w.path.corners[w.next].link && length(first->at - w.path.corners[w.next].at) < .01f;
    }
    // Moves the take-off point along the edge when other agents use it or stand on it.
    void spread(Walker& w) {
        const auto& m = world();
        auto &from = w.path.corners[w.next], &to = w.path.corners[w.next + 1];
        const auto* leap = m.leapAt({from.local, w.space}, {to.local, w.space}, w.set.who.body);
        if (!leap)
            return;
        const auto edge = leap->start[1] - leap->start[0];
        const float size = length(flat(edge)), own = length(flat(from.at) - flat(w.at));
        if (size < w.set.radius * .5f)
            return;
        const auto wait = [&](glm::vec2 x, glm::vec3 lands) { // Estimated seconds to get there and to wait for the agents ahead.
            float sum = length(x - flat(w.at)) / std::max(w.set.speed, .1f) + (busy(w, lands) ? 1.f : 0.f);
            for (const auto& one : std::span(w.near).first(w.nears)) {
                const auto& o = all[one.index];
                const float room = (o.set.radius + w.set.radius) * 1.05f;
                if (o.doing == Doing::standing || o.doing == Doing::arrived || o.doing == Doing::stopped)
                    sum += length(flat(o.at) - x) < room ? 100.f : 0.f;
                else if (o.next && o.next < o.path.corners.size() && o.path.corners[o.next].jumps && length(flat(o.path.corners[o.next].at) - x) < room) {
                    const float away = o.doing == Doing::crossing ? -1 : length(flat(o.path.corners[o.next].at) - flat(o.at));
                    if (o.doing == Doing::crossing)
                        sum += std::max(0.f, .5f - o.crossed);
                    else if (away != own ? away < own : o.number < w.number)
                        sum += .6f;
                }
            }
            return sum;
        };
        const float now = dot(flat(from.at - leap->start[0]), flat(edge)) / (size * size), part = w.set.radius / size;
        float best = now, least = wait(flat(from.at), to.at) - .3f; // Hysteresis, s.
        for (int k = 1; float(k) * part <= 1; ++k)
            for (const float t : {now + float(k) * part, now - float(k) * part})
                if (t >= 0 && t <= 1)
                    if (const float cost = wait(flat(leap->start[0] + edge * t), leap->end[0] + (leap->end[1] - leap->end[0]) * t); cost < least)
                        best = t, least = cost;
        if (best == now)
            return;
        const auto on = [&](std::uint32_t polygon, glm::vec3 at) { return glm::vec3(at.x, m.height(polygon, flat(at)), at.z); };
        from.at = from.local = on(leap->from, leap->start[0] + edge * best), to.at = to.local = on(leap->to, leap->end[0] + (leap->end[1] - leap->end[0]) * best);
    }
    // Whether the landing point is occupied, or is about to be.
    bool busy(const Walker& w, glm::vec3 at) const {
        const int cx = int(std::floor(at.x / cell)) + int(w.space) * spaceApart, cz = int(std::floor(at.z / cell));
        for (int x = cx - 1; x <= cx + 1; ++x) {
            auto one = std::ranges::lower_bound(grid, std::pair(place(x, cz - 1), 0u));
            for (const auto end = place(x, cz + 1); one != grid.end() && one->first <= end; ++one) {
                const auto& o = all[one->second];
                const float room = o.set.radius + w.set.radius;
                if (&o == &w)
                    continue;
                if (o.doing == Doing::crossing) {
                    if (const auto& way = o.path.corners; way[o.next].jumps && o.crossed < .55f && o.space == w.space && length(way[o.next + 1].local - at) < room)
                        return true;
                } else if (std::abs(o.at.y - at.y) < bodyOf(w).height && length(flat(o.at) + o.velocity * .4f - flat(at)) < room * .9f)
                    return true; // Position in 0.4 s.
            }
        }
        return false;
    }
    static bool covers(const Mark& shape, const Walker& w, glm::vec2 p, float y, float height) {
        if (y > shape.high || y + height < shape.low)
            return false;
        if (shape.outline.empty())
            return length(p - shape.centre) < shape.radius + w.set.radius;
        for (std::size_t i = 0; i < shape.outline.size(); ++i) {
            const auto a = shape.outline[i], edge = shape.outline[(i + 1) % shape.outline.size()] - a;
            if (cross(edge, p - a) < -w.set.radius * length(edge))
                return false;
        }
        return true;
    }
    bool covers(const Mark& shape, const Walker& w, glm::vec2 p, float y) const { return covers(shape, w, p, y, bodyOf(w).height); }
    // Whether an upright cylinder at `p` touches the part of a triangle between two heights.
    static bool meets(const Triangle& t, glm::vec2 p, float radius, float low, float high) {
        const auto &a = t.points[0], &b = t.points[1], &c = t.points[2];
        const auto least = glm::min(a, glm::min(b, c)), most = glm::max(a, glm::max(b, c));
        if (most.y < low || least.y > high || least.x > p.x + radius || most.x < p.x - radius || least.z > p.y + radius || most.z < p.y - radius)
            return false;
        std::array<glm::vec3, 5> all{a, b, c}, kept{};
        std::size_t count = 3;
        for (const float side : {1.f, -1.f}) { // Clips to the two heights.
            const float limit = side > 0 ? low : high;
            std::size_t left = 0;
            for (std::size_t i = 0; i < count; ++i) {
                const auto from = all[i], to = all[(i + 1) % count];
                const float in = (from.y - limit) * side, next = (to.y - limit) * side;
                if (in >= 0)
                    kept[left++] = from;
                if ((in >= 0) != (next >= 0))
                    kept[left++] = from + (to - from) * (in / (in - next));
            }
            all = kept, count = left;
        }
        bool toLeft = false, toRight = false;
        for (std::size_t i = 0; i < count; ++i) {
            const auto from = flat(all[i]), edge = flat(all[(i + 1) % count]) - from;
            const float size = dot(edge, edge), turned = cross(edge, p - from);
            if (length(from + edge * (size > 0 ? std::clamp(dot(p - from, edge) / size, 0.f, 1.f) : 0) - p) < radius)
                return true;
            toLeft |= turned > 0, toRight |= turned < 0;
        }
        return count > 2 && toLeft != toRight;
    }
    // Whether a recent change blocks the jump, before the jumps are built again.
    bool shut(const Walker& w, const Corner& from, const Corner& to) const {
        auto& m = world();
        if (lately.empty() && m.recent.empty())
            return false;
        const auto &a = from.local, &b = to.local;
        const float radius = w.set.radius, tall = bodyOf(w).height, step = bodyOf(w).step;
        const int count = std::max(8, int(length(flat(b - a)) / radius) + 1);
        const auto low = glm::min(a, b) - radius, high = glm::max(a, b) + glm::vec3(radius, from.top + tall, radius);
        const auto along = [&](const auto& hits) {
            for (int i = 1; i <= count; ++i)
                if (hits(thrown(a, b, from.top, float(i) / float(count))))
                    return true;
            return false;
        };
        for (const auto* mark : lately)
            if (mark->space == w.space && along([&](glm::vec3 feet) { return covers(mark->mark, w, flat(feet), feet.y + .05f); }))
                return true;
        for (const auto number : m.recent)
            if (const auto at = m.grounds.find(number); at != m.grounds.end())
                if (const auto& ground = at->second; ground.space == w.space && !(ground.low.x > high.x || ground.low.y > high.y || ground.low.z > high.z || ground.high.x < low.x || ground.high.y < low.y || ground.high.z < low.z))
                    for (const auto& t : ground.triangles) {
                        const auto least = glm::min(t.points[0], glm::min(t.points[1], t.points[2])), most = glm::max(t.points[0], glm::max(t.points[1], t.points[2]));
                        if (least.x > high.x || least.y > high.y || least.z > high.z || most.x < low.x || most.y < low.y || most.z < low.z)
                            continue;
                        if (along([&](glm::vec3 feet) { return meets(t, flat(feet), radius, feet.y + step, feet.y + tall); }))
                            return true;
                    }
        return false;
    }
    void jumping(Walker& w, float dt) {
        auto& m = world();
        auto &from = w.path.corners[w.next], &to = w.path.corners[w.next + 1];
        if (w.doing == Doing::crossing) {
            if (!w.set.crosses)
                return;
            const float seconds = secondsOf(from.local, to.local, from.top);
            const auto curve = [&] { return thrown(from.local, to.local, from.top, seconds > 0 ? std::min(1.f, w.crossed / seconds) : 1); };
            const auto old = w.at, beside = old - curve(); // Offset from the take-off point. It decays with a time constant of 0.1 s.
            w.crossed += dt;
            const float t = seconds > 0 ? std::min(1.f, w.crossed / seconds) : 1;
            w.at = curve() + (t < 1 ? beside * std::max(0.f, 1 - dt / .1f) : glm::vec3(0));
            w.velocity = dt > 0 ? (flat(w.at) - flat(old)) / dt : glm::vec2(0);
            if (t >= 1)
                land(w, {to.local, w.space});
            return;
        }
        if (length(flat(from.at) - flat(w.at)) > 3)
            return;
        if ((tick + w.number) % 4 == 0)
            spread(w);
        // Only the curve from the tested take-off point is known to clear the edge. A blocked agent gets a larger tolerance.
        if (length(flat(from.at) - flat(w.at)) > (w.held < .5f ? .05f : std::max(.15f, w.set.radius * .75f)) || std::abs(from.at.y - w.at.y) > bodyOf(w).step)
            return;
        if (!m.leapAt({from.local, w.space}, {to.local, w.space}, w.set.who.body)) {
            if (!w.ticket)
                ask(w);
            return;
        }
        if (shut(w, from, to) || (w.held < 3 && busy(w, to.local))) {
            w.doing = Doing::waiting;
            return;
        }
        w.doing = Doing::crossing, w.crossed = 0, w.held = 0, w.wanted = glm::vec2(0);
        crossings.push_back({{w.number, id}, w.set.tag, {}, 0, m.seenFrom(0, {from.local, w.space}), m.seenFrom(0, {to.local, w.space}), secondsOf(from.local, to.local, from.top), true, from.top});
    }
    void crossing(Walker& w, float dt) {
        auto& m = world();
        if (w.next < w.path.corners.size() && w.path.corners[w.next].jumps)
            return jumping(w, dt);
        if (w.next >= w.path.corners.size() || !w.path.corners[w.next].link)
            return;
        const auto link = w.path.corners[w.next].link;
        const auto found = m.links.find(link.number);
        if (w.doing == Doing::crossing) {
            if (!w.set.crosses)
                return;
            const auto end = cornerOf(w.path, w.next + 1);
            const auto from = w.path.corners[w.next].at, to = seenBy(w, end); // The end can be on a moving platform.
            const float seconds = found == m.links.end() ? 0 : found->second.set.seconds;
            w.crossed += dt;
            const float t = seconds > 0 ? std::min(1.f, w.crossed / seconds) : 1;
            const auto old = w.at;
            w.at = from + (to - from) * t;
            w.velocity = dt > 0 ? (flat(w.at) - flat(old)) / dt : glm::vec2(0);
            if (t >= 1)
                land(w, end);
            return;
        }
        const float away = length(flat(w.path.corners[w.next].at) - flat(w.at));
        if (found == m.links.end() || !found->second.open || found->second.of(w.set.who.body).from == nobody) {
            if (!w.ticket)
                ask(w);
            return;
        }
        if (away > 2)
            return;
        const auto& data = found->second;
        const auto& on = data.of(w.set.who.body);
        const bool back = on.startIn != on.endIn ? w.space == on.endIn : length(w.path.corners[w.next].at - on.end) < length(w.path.corners[w.next].at - on.start);
        auto& use = uses[link.number];
        if (std::ranges::find(use.queue, w.number, &std::pair<std::uint32_t, bool>::first) == use.queue.end())
            use.queue.emplace_back(w.number, back);
        if (const auto entrance = flat(w.path.corners[w.next].at); away > std::max(.15f, w.set.radius * .75f)) {
            const bool taken = w.held > 2 && std::ranges::any_of(std::span(w.near).first(w.nears), [&](const Near& one) { // A standing agent occupies the entrance.
                const auto& o = all[one.index];
                const bool stands = o.doing != Doing::going && o.doing != Doing::waiting && o.doing != Doing::crossing;
                return stands && length(flat(o.at) - entrance) < o.set.radius + w.set.radius * .75f && away < (o.set.radius + w.set.radius) * 1.6f;
            });
            if (!taken)
                return;
            w.path.corners[w.next].at = w.path.corners[w.next].local = w.at; // It enters from where it is.
        }
        // The agent that has waited longest sets the direction. The first one of that side to reach the link goes.
        const bool turn = m.together(data, w.set.who.body) && (use.count ? use.back == back && use.count < data.set.room && use.queue.front().second == back : use.queue.front().second == back || !present(use, !back, link.number));
        if (!turn) {
            w.doing = Doing::waiting;
            if (!w.ticket && use.queue.back().first == w.number && (tick + w.number) % std::uint64_t(1 / dt + .5f) == 0)
                ask(w); // The last one in the queue searches for an alternative once per second.
            return;
        }
        std::erase_if(use.queue, [&](const auto& one) { return one.first == w.number; });
        ++use.count, use.back = back;
        w.doing = Doing::crossing, w.crossed = 0, w.back = back, w.held = 0, w.velocity = w.wanted = glm::vec2(0);
        crossings.push_back({{w.number, id}, w.set.tag, link, data.set.kind, m.seenFrom(0, cornerOf(w.path, w.next)), m.seenFrom(0, cornerOf(w.path, w.next + 1)), data.set.seconds, false, 0});
    }
    bool present(const Use& use, bool back, std::uint32_t link) { // Whether an agent of that side is at the entrance.
        return std::ranges::any_of(use.queue, [&](const auto& one) {
            const auto at = where.find(one.first);
            if (one.second != back || at == where.end())
                return false;
            const auto& w = all[at->second];
            return w.next && w.next < w.path.corners.size() && w.path.corners[w.next].link.number == link && length(flat(w.path.corners[w.next].at) - flat(w.at)) < std::max(.15f, w.set.radius * .75f) * 1.5f;
        });
    }
    void release(Walker& w) { // The link that it is on or waits for.
        if (w.next >= w.path.corners.size() || !w.path.corners[w.next].link)
            return;
        const auto use = uses.find(w.path.corners[w.next].link.number);
        if (use == uses.end())
            return;
        if (w.doing == Doing::crossing && use->second.count)
            --use->second.count;
        leave(w);
    }
    void leave(const Walker& w) { // Removes it from all queues.
        for (auto at = uses.begin(); at != uses.end();) {
            std::erase_if(at->second.queue, [&](const auto& one) { return one.first == w.number; });
            at = !at->second.count && at->second.queue.empty() ? uses.erase(at) : std::next(at);
        }
    }
    void land(Walker& w, const Place& at) {
        release(w), forget(w); // A pending request still starts at the other end of the link.
        enter(w, at.space);
        w.at = at.at, w.doing = Doing::going, w.walled = glm::vec2(1e9f);
        settle(w);
        const float off = between(w.aim, target(w)); // The goal can have changed during the crossing.
        const bool goes = w.next + 2 < w.path.corners.size() && off < .5f + w.how.stop && world().fresh(w.path, w.set.who);
        if (goes) {
            w.next += 2, w.last = left(w);
            if (off > 1e-4f)
                ask(w);
        } else if (w.next = 0; w.returning)
            home(w);
        else
            depart(w, w.goal, w.how);
    }

    // Agents on a removed platform continue in the world at their last position. A goal on a removed platform is unreachable.
    std::pair<std::uint32_t, std::uint32_t> kept{0, 0}; // Map id, and its number of removed platforms.
    void keepUp() {
        const auto& spaces = world().spaces;
        if (const std::pair now(world().id, world().lost); std::exchange(kept, now) == now)
            return;
        const auto gone = [&](std::uint32_t space, std::uint32_t on) { return on != nobody && (space >= spaces.size() || spaces[space].number != on); };
        for (std::size_t i = 0; i < all.size(); ++i) {
            auto& w = all[i];
            const bool falls = gone(w.space, w.on), lost = gone(w.goal.space, w.goalOn), misses = w.doing == Doing::crossing && sunk(w.path, w.next);
            if (!falls && !lost && !misses)
                continue;
            release(w), forget(w), w.returning = false;
            if (falls)
                w.space = w.on = 0, w.at = agents[i].at, w.nears = 0, w.velocity = w.wanted = glm::vec2(0);
            const bool goes = w.doing == Doing::going || w.doing == Doing::waiting || w.doing == Doing::crossing;
            settle(w), rest(w, goes ? Doing::stopped : Doing::standing), w.why = goes ? Why::unreachable : Why::nothing;
            if (lost)
                w.goal = placeOf(w), w.goalOn = nobody;
            if (!lost && goes)
                depart(w, w.goal, w.how);
        }
    }

    std::map<std::uint32_t, Party> marching;
    void update(float seconds) {
        crossings.clear();
        if (!(seconds > 0) || !std::isfinite(seconds)) {
            ++tick;
            return;
        }
        const auto steps = stepsOf(seconds);
        for (int i = 0; i < steps.count; ++i)
            advance(steps.seconds);
    }
    void advance(float dt) { // One step of up to 0.1 s.
        auto& m = world();
        ++tick;
        keepUp();
        round = std::uint32_t(tick / std::uint64_t(2 / dt + .5f));
        fresh.clear(), lately.clear();
        for (const auto& [number_, mark] : m.marks)
            if (mark.what != 'z' && (mark.batch > m.reached || mark.turn > m.turnsDone)) {
                lately.push_back(&mark);
                if (mark.what == 'o' && mark.batch > m.reached)
                    fresh.push_back(&mark);
            }
        if (std::exchange(seen, m.changes) != m.changes)
            for (auto& w : all) {
                if (w.doing == Doing::crossing)
                    continue;
                settle(w);
                if ((w.doing == Doing::going || w.doing == Doing::waiting) && !w.ticket && (w.why != Why::nothing || !m.fresh(w.path, w.set.who)))
                    ask(w);
                else if (w.doing == Doing::stopped && w.goalOn != nobody)
                    w.doing = Doing::going, ask(w);
            }
        reconsider();
        marching.clear();
        for (auto& w : all) {
            hear(w);
            if (!w.ticket && w.next && (w.doing == Doing::going || w.doing == Doing::waiting) && between(w.aim, target(w)) > 1e-4f)
                ask(w); // The goal has changed.
            if (w.follows) {
                const auto at = where.find(w.follows);
                if (at == where.end())
                    halt(w);
                else if (const auto& whom = all[at->second]; w.doing != Doing::crossing) {
                    const float apart = length(flat(seenBy(w, placeOf(whom))) - flat(w.at)) - w.distance;
                    w.asked += dt;
                    const bool left_ = between(placeOf(whom), w.goal) > std::max(.3f, apart * .1f), rests = w.doing != Doing::going && w.doing != Doing::waiting;
                    if (rests ? apart > .5f && (w.why == Why::nothing || left_ || w.asked > 2) : left_ && w.asked > .25f) // At the nearest reachable point it waits, and tries again every two seconds.
                        depart(w, placeOf(whom), {.stop = w.distance, .pace = 1}), w.asked = 0;
                }
            }
            if (w.party) {
                auto& party = marching[w.party];
                const float speed = w.set.speed * w.how.pace;
                party.speed = party.count ? std::min(party.speed, speed) : speed, ++party.count, party.left += w.left;
            }
        }
        // Level of detail by distance from `eye`.
        const unsigned often = std::max(1u, unsigned(.05f / dt + .5f)); // Steps between two decisions, at 20 Hz.
        if (eye && all.size() > set.near) {
            std::vector<std::pair<float, std::uint32_t>> order;
            for (std::uint32_t i = 0; i < all.size(); ++i)
                if (const auto away = flat(m.seenFrom(0, placeOf(all[i])) - *eye); true)
                    order.emplace_back(dot(away, away), i);
            detail::sort(order);
            for (std::uint32_t i = 0; i < order.size(); ++i)
                all[order[i].second].care = i < set.near ? 0 : i < set.near + set.middle ? 1 : 2;
        } else
            for (auto& w : all)
                w.care = 0;
        grids();
        for (std::uint32_t i = 0; i < all.size(); ++i) {
            auto& w = all[i];
            const auto every = often << w.care;
            w.before = flat(w.at);
            if ((tick + w.number) % every == 0 || w.nears > 8)
                neighbours(w, i), edges(w);
            steer(w, dt);
        }
        for (auto& w : all)
            if (w.doing != Doing::crossing && (tick + w.number) % (often << w.care) == 0)
                choose(w);
            else if (dot(w.desired, w.desired) < 1e-6f && !w.nears)
                w.wanted = w.desired;
        for (auto& w : all) {
            if (w.doing == Doing::crossing || w.set.driven)
                continue;
            auto change = w.wanted - w.velocity;
            const float size = length(change), limit = w.set.acceleration * dt;
            if (size > limit)
                change *= limit / size;
            w.velocity += change;
            slide(w, flat(w.at) + w.velocity * dt);
        }
        for (int pass = 0; pass < 5; ++pass) { // Resolves overlaps.
            for (auto& w : all) {
                w.push = glm::vec2(0);
                if (w.doing == Doing::crossing || w.set.driven)
                    continue;
                float count = 0;
                const float mine = weight(w);
                for (std::uint32_t k = 0; k < w.nears; ++k) {
                    const auto& o = all[w.near[k].index];
                    auto apart = flat(w.at) - flat(o.at);
                    const float size = length(apart), deep = w.set.radius + o.set.radius - size;
                    if (deep <= 0 || o.doing == Doing::crossing)
                        continue;
                    apart = size > 1e-4f ? apart / size : w.number > o.number ? glm::vec2(1, 0) : glm::vec2(-1, 0);
                    w.push += apart * (deep * weight(o) / (mine + weight(o))), ++count;
                }
                if (count > 2)
                    w.push /= std::sqrt(count - 1);
            }
            for (auto& w : all)
                if (!(w.push == glm::vec2(0)))
                    slide(w, flat(w.at) + w.push);
        }
        for (auto& w : all)
            finish(w, dt);
        count();
        for (std::uint32_t i = 0; i < all.size(); ++i)
            show(i);
    }
    // Under a low ceiling, or about to be. The look-ahead leaves time to crouch.
    std::vector<std::uint32_t> under; // Scratch buffer of ducks().
    bool ducks(const Walker& w) {
        const auto& m = world();
        const auto low = [&](std::uint32_t polygon) { return m.poly(polygon).kind >= crouch; };
        if (!(m.used >> crouch) || w.polygon == nobody || !m.there(w.polygon) || w.doing == Doing::crossing)
            return false;
        if (low(w.polygon))
            return true;
        auto polygon = w.polygon;
        under.clear();
        const float sight = std::max(length(w.wanted) * .3f, w.set.radius) + (detours(w) ? w.set.radius : 0); // A detour can enter from the side.
        (void)m.walk(polygon, flat(w.at), flat(w.at) + unit(w.wanted) * sight, w.set.who, &under);
        return std::ranges::any_of(under, low);
    }
    void finish(Walker& w, float dt) {
        w.crouched = ducks(w);
        if (w.doing != Doing::crossing && !w.set.driven) { // Velocity from the actual change of position. Far from the origin it is kept where float precision is coarser than the change.
            const auto did = (flat(w.at) - w.before) / dt;
            const float finest = 2.5e-7f * std::max(std::abs(w.at.x), std::abs(w.at.z)) / dt;
            if (w.set.acceleration * dt > finest * 4 || !(length(did - w.velocity) < finest))
                w.velocity = did;
        }
        const float speed = length(w.velocity);
        if (speed > .1f) { // Turns towards the velocity at a limited rate.
            const auto to = w.velocity / speed;
            const float limit = w.set.turning * dt;
            const auto gap = to - w.facing;
            const float size = length(gap);
            const auto part = size > limit ? w.facing + (dot(w.facing, to) < -.99f ? turned(w.facing) : gap / size) * limit : to;
            w.facing = unit(part) == glm::vec2(0) ? to : unit(part);
        }
        w.idle = (speed < .1f || w.free) && w.doing != Doing::going ? w.idle + dt : 0; // Seconds without being pushed.
        if (w.doing == Doing::going || w.doing == Doing::waiting || w.doing == Doing::crossing)
            crossing(w, dt);
        if (w.doing != Doing::going && w.doing != Doing::waiting)
            return;
        if (!w.next)
            return;
        w.left = left(w);
        const float expected = std::max(w.hurry, .1f) * dt;
        w.progress += ((w.last - w.left) / expected - w.progress) * std::min(1.f, dt / .5f);
        w.last = w.left;
        const float was = w.held;
        w.held = w.progress < .2f ? w.held + dt : std::max(0.f, w.held - 3 * dt);
        // While blocked it searches again every four seconds. After the first time only a link ahead can change the answer.
        if (!w.ticket && w.doing == Doing::going && std::floor(w.held / 4) > std::floor(was / 4) && (was < 4 || std::ranges::any_of(w.path.corners, &Corner::leaves)))
            ask(w);
        if (w.held >= 2 && w.doing == Doing::going && std::floor(w.held) > std::floor(was))
            squeeze(w);
        else if (w.held == 0)
            w.leans = false;
        if (w.next + 1 != w.path.corners.size() || w.direct || between(w.aim, target(w)) > .01f)
            return;
        const float away = length(flat(w.path.corners.back().at) - flat(w.at));
        const auto there = [&] {
            const auto goal = w.why;
            if (w.returning) {
                const auto post = w.post;
                w.returning = false, rest(w, w.was), w.post = post;
                if (away > .5f)
                    fail(w);
            } else if (w.follows)
                rest(w, Doing::arrived);
            else
                rest(w, goal == Why::nothing ? Doing::arrived : Doing::stopped), w.why = goal;
        };
        const auto later = [&] { // It stops here and keeps the goal as its post, to go on when the others have left.
            const auto place = w.path.corners.back().at;
            const bool own = !w.returning && !w.follows && w.why == Why::nothing;
            there();
            if (own)
                w.post = place;
        };
        if (away <= (w.returning ? .1f : w.how.stop) + .02f || (w.returning && w.held > 3))
            return there();
        if (w.held > 2 && away < w.how.stop + w.set.radius * 4)
            for (std::uint32_t k = 0; k < w.nears; ++k) // The goal is occupied. Standing next to it counts as arrival.
                if (const auto& o = all[w.near[k].index]; o.doing != Doing::going && o.doing != Doing::waiting && length(flat(o.at) - flat(w.path.corners.back().at)) < w.set.radius + o.set.radius) {
                    return between(o.goal, w.goal) > w.set.radius ? later() : there();
                }
        const auto atWall = [&] { // A wall is within one radius, and no agent is close.
            if (w.walls.empty() || std::ranges::any_of(std::span(w.near).first(w.nears), [&](const Near& one) { return length(flat(all[one.index].at) - flat(w.at)) < (w.set.radius + all[one.index].set.radius) * 1.5f; }))
                return false;
            const auto [a, b] = w.walls.front(); // The nearest.
            const auto edge = b - a, from = flat(w.at) - a;
            return length(from - edge * std::clamp(dot(from, edge) / std::max(dot(edge, edge), 1e-9f), 0.f, 1.f)) < w.set.radius;
        };
        if (away < w.how.stop + w.set.radius && (w.held > 6 || (w.held > 2 && (!w.nears || w.why != Why::nothing || atWall())))) // Blocked by a wall or by other agents.
            return there();
        if (w.held > 8 && away < w.how.stop + w.set.radius * (w.why != Why::nothing ? 10 : 6)) // Blocked by agents that cannot get closer either.
            for (std::uint32_t k = 0; k < w.nears; ++k) {
                const auto& o = all[w.near[k].index];
                const bool blocks = w.why != Why::nothing || (o.doing != Doing::going && o.doing != Doing::waiting && length(flat(w.path.corners.back().at) - flat(o.at)) < away);
                if (blocks && length(flat(o.at) - flat(w.at)) < (w.set.radius + o.set.radius) * 1.5f)
                    return later();
            }
        // Contact with agents that have arrived at the same goal counts as arrival.
        bool touches = false;
        for (std::uint32_t k = 0; k < w.nears && !touches; ++k) {
            const auto& o = all[w.near[k].index];
            touches = (o.doing == Doing::arrived || o.doing == Doing::stopped) && between(o.goal, w.goal) < w.set.radius && length(flat(o.at) - flat(w.at)) < (w.set.radius + o.set.radius) * (length(w.velocity) < w.set.speed * .1f ? 1.8f : 1.25f);
        }
        w.touching = touches ? w.touching + dt : 0;
        if (w.touching > .3f) {
            float count = 1;
            for (const auto& o : all)
                count += (o.doing == Doing::arrived || o.doing == Doing::stopped) && between(o.goal, w.goal) < w.set.radius;
            if (away < w.how.stop + w.set.radius * (1.5f + 1.6f * std::sqrt(count / .7f)))
                there();
        }
    }
    void show(const Walker& w) { show(where[w.number]); } // Updates the public state at once after a new goal.
    void show(std::uint32_t i) {
        const auto& w = all[i];
        auto& out = agents[i];
        out = {{w.number, id}, w.set.tag, w.at, lift(w.velocity), lift(w.wanted), lift(w.facing), w.returning && w.doing != Doing::crossing ? w.was : w.doing, w.why, w.returning ? 0 : w.left, w.held, {}, w.crouched};
        if (w.space) {
            const auto& s = world().spaces[w.space];
            out.at = World::outOf(s, w.at), out.velocity = s.turn * out.velocity, out.wanted = s.turn * out.wanted, out.facing = s.turn * out.facing, out.on = world().handle(w.space);
        }
        if (w.doing == Doing::crossing)
            out.wanted = glm::vec3(0);
    }
};
} // namespace detail
} // namespace raysynapse::navigation
