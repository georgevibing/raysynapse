#include "flock.hpp"

#include "air.hpp"
#include "notes.hpp"

#include <raysynapse/render/debug.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace raysynapse::navigation {
namespace detail {
namespace {
float cubeRoot(float of) { // For values above 1. std::cbrt differs between platforms.
    double root = of;
    for (int i = 0; i < 40; ++i)
        root = (2 * root + double(of) / (root * root)) / 3;
    return float(root);
}
constexpr float ahead = 2.5f, aheadWall = .5f; // Avoidance time horizon for other agents and for walls, s.
constexpr std::size_t around = 8;              // Maximum number of neighbours per agent.
constexpr glm::vec3 none{0};
glm::vec3 unit(glm::vec3 a) {
    const float size = length(a);
    return size > 1e-6f ? a / size : none;
}
glm::vec3 leftOf(glm::vec3 a) { // Horizontal, and at a right angle to `a`.
    const auto out = unit({a.z, 0, -a.x});
    return out == none ? glm::vec3(1, 0, 0) : out;
}
bool real(glm::vec3 p) { return std::abs(p.x) < 1e6f && std::abs(p.y) < 1e6f && std::abs(p.z) < 1e6f; }
// Sample directions: six along the axes of a body, and eight diagonals.
constexpr float edge = .57735027f;
constexpr float directions[14][3]{{1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}, {-1, 0, 0}, {edge, edge, edge}, {edge, edge, -edge}, {edge, -edge, edge}, {edge, -edge, -edge}, {-edge, edge, edge}, {-edge, edge, -edge}, {-edge, -edge, edge}, {-edge, -edge, -edge}};
} // namespace

struct Wing { // A member of the flock.
    std::uint32_t number = 0;
    FlyerSettings set;
    glm::vec3 at{0}, velocity{0}, desired{0}, wanted{0}, facing{0, 0, 1}, before{0}, push{0};
    glm::vec3 post{0}; // Resting position while it has no goal.
    glm::vec3 goal{0}; // In the space of its platform.
    std::uint32_t on = 0; // Number of that platform.
    Go how;
    Doing doing = Doing::standing;
    Why why = Why::nothing;
    bool aims = false; // It has a goal, including one that could not be reached.
    std::vector<glm::vec3> line; // Its route, and the index of the next corner.
    std::uint32_t next = 0;
    glm::vec3 aimed{0}, asks{0}; // The goal of its route, and the goal of the pending request.
    std::uint32_t ticket = 0;
    std::uint64_t since = 0; // Step of the request.
    bool part = false;       // The route is partial. The pending request continues from its end.
    unsigned parts = 0;      // Number of partial routes in a row.
    std::uint32_t follows = 0;
    std::uint32_t party = 0; // Those that were sent together have one number.
    float distance = 0, asked = 0;
    float left = 0, held = 0, progress = 1, last = 0, touching = 0, hurry = 0;
    float soon = 0; // Seconds until it changes direction. Later collisions on this line do not count.
    bool stale = false, better = false; // The route can be blocked, or a better one can exist.
    bool within = false, exits = false; // It is inside an obstacle, and whether the way out is known.
    glm::vec3 exit{0};                  // End of the way out.
    bool inSight = false;               // The way out crosses no wall of the level.
    bool beside = false;                // The next corner is not in line of sight.
    std::array<std::pair<float, std::uint32_t>, around> near{};
    std::uint32_t nears = 0;
    std::array<float, 6> room{}; // Distance to the walls along the axes, as in `sidesOf`.
};

struct Flyers {
    Air* air = nullptr;
    std::shared_ptr<bool> lives; // False once the volume is gone.
    FlockSettings settings;
    std::vector<Wing> wings;
    std::vector<Flyer> out;
    std::unordered_map<std::uint32_t, std::uint32_t> where;
    std::uint32_t id = 0, numbers = 0, parties = 0;
    std::uint64_t tick = 0, seen = 0, opened = 0;
    std::uint32_t turn = 0; // The member to start with when only some are checked in a step.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> grid;
    float cell = 1;

    Wing* find(Member member) {
        const auto at = where.find(member.number);
        return member.map != id || at == where.end() ? nullptr : &wings[at->second];
    }
    Wing* need(Member member, const char* what) {
        auto* w = *lives ? find(member) : nullptr;
        if (!w && *lives)
            air->world->problem(std::string(what) + "() was given a member that is not in the flock");
        return w;
    }
    std::optional<glm::vec3> goalOf(const Wing& w) const { // In the world, now.
        const auto space = air->world->indexOf(w.on);
        return space == nobody ? std::nullopt : std::optional(space ? World::outOf(air->world->spaces[space], w.goal) : w.goal);
    }

    // ---- Goals and routes ----
    void forget(Wing& w) {
        w.part = false;
        if (const auto number = std::exchange(w.ticket, 0))
            air->forget(number);
    }
    // Takes a finished answer first. A queued request keeps its turn. A running search continues for at least 30 steps
    // before it is replaced, so a caller can change the goal in every step. `hurry`: a partial route is accepted.
    void ask(Wing& w, glm::vec3 goal, bool hurry = true) {
        hear(w);
        const auto quick = !hurry ? Air::Asked::no : w.line.empty() || w.next + 1 == w.line.size() ? Air::Asked::now : Air::Asked::soon;
        w.doing = Doing::going, w.better = false, w.asked = 0;
        const float within = std::max(2.f, w.how.stop);
        if (w.ticket) {
            if (auto* waits = air->waits(w.ticket)) {
                w.part = w.part && length(goal - w.asks) < .3f * length(goal - w.line.back()); // A partial route stays valid when the new goal is close to the old one.
                if (!w.part)
                    waits->from = w.at, waits->quick = quick, w.parts = 0;
                waits->to = w.asks = goal, waits->within = within;
                return;
            }
            if (tick < w.since + 30 || length(goal - w.asks) < .1f * length(goal - w.at))
                return;
            forget(w);
        }
        w.asks = goal, w.since = tick, w.parts = 0, w.ticket = air->ask(w.at, goal, within, quick);
    }
    bool straight(Wing& w, glm::vec3 goal) {
        if (!air->clear(w.at, goal) || !air->free(Air::cellOf(air->local(goal))))
            return false;
        forget(w), take(w, {w.at, goal}, goal);
        return true;
    }
    void take(Wing& w, std::vector<glm::vec3> line, glm::vec3 goal) {
        w.line = std::move(line), w.next = std::min<std::uint32_t>(1, std::uint32_t(w.line.size()) - 1), w.aimed = goal, w.part = w.stale = w.better = false, w.why = Why::nothing, w.left = leftOf_(w), w.last = w.left;
    }
    static float leftOf_(const Wing& w) {
        float sum = length(w.line[w.next] - w.at) + (w.part ? length(w.asks - w.line.back()) : 0);
        for (std::size_t i = w.next; i + 1 < w.line.size(); ++i)
            sum += length(w.line[i + 1] - w.line[i]);
        return sum;
    }
    void rest(Wing& w, Doing doing) {
        forget(w);
        w.doing = doing, w.post = w.at, w.line.clear(), w.next = 0, w.left = w.held = w.touching = 0, w.progress = 1;
    }
    void halt(Wing& w) { w.follows = w.party = 0, w.aims = false, w.on = 0, w.why = Why::nothing, rest(w, Doing::standing); }
    void depart(Wing& w, glm::vec3 goal, std::uint32_t on, const Go& how) {
        const bool goes = w.doing == Doing::going;
        w.goal = goal, w.on = on, w.how = how, w.aims = true;
        const auto there = goalOf(w);
        if (!there)
            return halt(w);
        if (goes && length(*there - (w.ticket ? w.asks : w.aimed)) < 1e-3f)
            return; // It is on its way there.
        if (!goes)
            w.doing = Doing::going, w.line.clear(), w.held = w.touching = 0, w.progress = 1;
        w.why = Why::nothing;
        if (w.line.empty() || w.next + 1 == w.line.size() || w.asked > .25f) {
            if (straight(w, *there))
                return;
            if (!w.ticket || w.asked > .25f)
                ask(w, *there);
        }
        if (w.line.empty())
            w.left = length(*there - w.at); // Estimate until the route is known.
    }
    void hear(Wing& w) {
        if (!w.ticket)
            return;
        std::vector<glm::vec3> line;
        auto is = Is::none;
        const auto at = air->answers.find(w.ticket);
        const bool all = at != air->answers.end();
        if (all) {
            line = std::move(at->second.corners), is = at->second.is;
            air->answers.erase(at), w.ticket = 0;
        } else if (const auto first = air->stretches.find(w.ticket); first != air->stretches.end()) {
            line = std::move(first->second), ++w.parts;
            air->stretches.erase(first);
        } else {
            if (w.part && w.parts < 4 && w.left - length(w.asks - w.line.back()) < w.set.speed) // Close to the end of the partial route.
                if (auto* waits = air->waits(w.ticket))
                    waits->quick = Air::Asked::soon;
            return;
        }
        if (all && (is == Is::none || line.empty())) {
            w.why = Why::noGround, w.part = false, w.line.clear();
            return rest(w, Doing::stopped);
        }
        if (w.part) { // Continues from the end of the partial route.
            if (!(line[0] == w.line.back()) && !air->clear(w.line.back(), line[0]))
                return w.part = false, ask(w, w.asks);
            w.line.insert(w.line.end(), line.begin() + (line[0] == w.line.back()), line.end());
            w.aimed = w.asks, w.part = !all, w.left = w.last = leftOf_(w);
        } else {
            if (line.size() > 1 && air->clear(w.at, line[1]))
                line[0] = w.at;
            else if (!air->clear(w.at, line[0])) // The agent has moved since the request.
                return ask(w, w.asks);
            else
                line.insert(line.begin(), w.at);
            take(w, std::move(line), w.asks), w.part = !all, w.left = w.last = leftOf_(w);
        }
        w.why = !all || is == Is::complete ? Why::nothing : is == Is::notLoaded ? Why::notLoaded : Why::unreachable;
    }
    void lead(Wing& w, float dt) { // Follows changes of its goal and of the level.
        w.asked += dt;
        if (w.follows) {
            const auto at = where.find(w.follows);
            if (at == where.end())
                return halt(w);
            const auto& whom = wings[at->second];
            const float apart = length(whom.at - w.at) - w.distance;
            const float moved = length(whom.at - w.goal);
            if (w.doing == Doing::standing ? apart > .5f : w.doing == Doing::going ? moved > std::max(.3f, apart * .1f) : apart > .5f && moved > .3f)
                depart(w, whom.at, 0, {.stop = w.distance, .pace = 1});
        }
        const bool rides = w.on && w.doing == Doing::arrived; // It stays with its platform.
        if (w.doing != Doing::going && !rides)
            return;
        const auto goal = goalOf(w);
        if (!goal)
            return halt(w);
        if (rides) {
            if (length(*goal - w.aimed) < 1e-3f)
                return;
            w.post = w.aimed = *goal;
            if ((tick + w.number) % 32 || air->clear(w.at, w.post))
                return;
            w.doing = Doing::going;
        }
        if (length(*goal - (w.ticket ? w.asks : w.aimed)) > 1e-3f && w.line.size() > 1 && w.why == Why::nothing) { // The end of the route follows a goal that moves.
            if (air->clear(w.line[w.line.size() - 2], *goal) && (w.next + 1 < w.line.size() || air->clear(w.at, *goal)))
                forget(w), w.line.back() = w.aimed = *goal;
            else if (w.asked > .25f)
                straight(w, *goal) ? void() : ask(w, *goal);
        } else if (!w.ticket && length(*goal - w.aimed) > std::max(.3f, w.left * .1f) && w.asked > .25f)
            ask(w, *goal);
        if (w.line.empty() && !w.ticket && !straight(w, *goal))
            ask(w, *goal);
    }
    void renew() { // Checks at most 64 routes per step, since the level can change in every step.
        if (std::exchange(seen, air->changes) != air->changes)
            for (auto& w : wings)
                w.stale = true, w.within = !air->free(Air::cellOf(air->local(w.at)));
        if (std::exchange(opened, air->opened) != air->opened)
            for (auto& w : wings)
                w.better = w.aims && (w.doing == Doing::stopped || (w.doing == Doing::going && (w.line.size() > 2 || w.why != Why::nothing)));
        int checks = 64;
        for (std::size_t i = 0; i < wings.size() && checks > 0; ++i) {
            auto& w = wings[(turn + i) % wings.size()];
            if (w.stale && w.doing == Doing::going && !w.line.empty()) {
                --checks;
                for (std::size_t k = w.next; k < w.line.size(); ++k) // Starting at its position.
                    if (!air->clear(k == w.next ? w.at : w.line[k - 1], w.line[k])) {
                        if (const auto goal = goalOf(w); goal && (!w.ticket || std::exchange(w.part, false)))
                            ask(w, *goal);
                        break;
                    }
            }
            w.stale = false;
            if (w.better && air->asked.size() < 8) {
                --checks, w.better = false;
                const auto goal = goalOf(w);
                if (goal && !w.ticket)
                    ask(w, *goal, w.line.empty());
            }
            if (checks <= 0)
                turn = std::uint32_t((turn + i + 1) % wings.size());
        }
    }

    // ---- One step ----
    static std::uint64_t place(int x, int y, int z) { return std::uint64_t(std::uint32_t(x + (1 << 20))) << 42 | std::uint64_t(std::uint32_t(y + (1 << 20))) << 21 | std::uint32_t(z + (1 << 20)); }
    glm::ivec3 cellAt(glm::vec3 p) const { return {int(std::floor(p.x / cell)), int(std::floor(p.y / cell)), int(std::floor(p.z / cell))}; }
    void sortOut() {
        cell = 0;
        float largest = 0;
        for (const auto& w : wings)
            cell = std::max(cell, w.set.radius * 5 + w.set.speed * .6f), largest = std::max(largest, w.set.radius);
        cell = std::clamp(cell, 1.f, std::max(64.f, largest * 5)); // A high speed alone does not widen it further.
        grid.clear();
        for (std::uint32_t i = 0; i < wings.size(); ++i) {
            const auto c = cellAt(wings[i].at);
            grid.emplace_back(place(c.x, c.y, c.z), i);
        }
        detail::sort(grid);
    }
    void neighbours(Wing& w, std::uint32_t self) {
        w.nears = 0;
        const auto c = cellAt(w.at);
        for (int x = c.x - 1; x <= c.x + 1; ++x)
            for (int y = c.y - 1; y <= c.y + 1; ++y) {
                auto at = std::ranges::lower_bound(grid, std::pair(place(x, y, c.z - 1), 0u));
                for (const auto end = place(x, y, c.z + 1); at != grid.end() && at->first <= end; ++at) {
                    if (at->second == self)
                        continue;
                    const auto& other = wings[at->second];
                    const float away = std::max(length(other.at - w.at) - other.set.radius, 0.f); // Distance to the surface of the other body.
                    if (away > cell || (w.nears == around && away >= w.near[around - 1].first))
                        continue;
                    std::size_t i = w.nears < around ? w.nears++ : around - 1; // The nearest first.
                    for (; i && w.near[i - 1].first > away; --i)
                        w.near[i] = w.near[i - 1];
                    w.near[i] = {away, at->second};
                }
            }
        for (std::size_t side = 0; w.nears && side < 6; ++side) {
            const float far = w.set.speed * aheadWall + .1f;
            w.room[side] = far * float(air->trace(air->local(w.at), air->local(w.at + glm::vec3(sidesOf[side]) * far)).t);
        }
    }
    // Preferred velocity, without avoidance.
    void steer(Wing& w, float dt) {
        w.desired = none, w.soon = ahead, w.exits = w.exits && w.within;
        const auto to = [&](glm::vec3 there, float speed) {
            const auto way = there - w.at;
            const float size = length(way);
            w.desired = size > 1e-6f ? way * (std::min(speed, size / dt) / size) : none;
        };
        if (w.within) { // Leaves an obstacle that was placed over it. Where nothing is loaded it waits.
            if (air->gone(Air::cellOf(air->local(w.at)))) {
                if (!w.set.driven)
                    w.velocity = none;
                return;
            }
            if (!w.exits || (tick + w.number) % 16 == 0)
                std::tie(w.exit, w.inSight) = air->wayOut(w.at), w.exits = true;
            return to(w.exit, w.set.speed);
        }
        const float brake = w.set.acceleration * .7f;
        if (w.doing != Doing::going || w.line.empty()) {
            if (const float away = length(w.post - w.at); w.doing != Doing::going && away > w.set.radius * .2f) { // It was pushed away.
                // Measures progress. Another agent can occupy the post.
                w.touching = dot(w.velocity, w.post - w.at) > .1f * w.set.speed * away ? std::max(0.f, w.touching - dt * .5f) : w.touching + dt;
                if (!w.on && (w.touching > 1.5f || ((tick + w.number) % 32 == 0 && !air->clear(w.at, w.post))))
                    w.post = w.at, w.touching = 0;
                else
                    to(w.post, std::min(w.set.speed * (w.on ? 1 : .5f), std::sqrt(2 * brake * away)));
            } else if (w.doing != Doing::going)
                w.touching = 0;
            return;
        }
        const float top = w.set.speed * w.how.pace, near_ = std::max(length(w.velocity), top * .3f) * .5f + w.set.radius;
        if ((tick + w.number) % 8 == 0)
            w.beside = !air->clear(w.at, w.line[w.next]);
        for (int i = 0; i < 4 && w.next + 1 < w.line.size(); ++i) {
            const float away = length(w.line[w.next] - w.at);
            if (away > std::max(length(w.velocity) * dt, air->skin.cell * .2f) && ((away > near_ && (tick + w.number) % 8 != std::uint64_t(i)) || !air->clear(w.at, w.line[w.next + 1])))
                break;
            ++w.next, w.beside = false;
        }
        // Aims at a visible point further along the route, which turns its corners into curves.
        const auto corner = w.line[w.next];
        const float away = length(corner - w.at);
        auto aim = corner;
        if (w.beside && w.next) { // Back to the line that it was pushed away from, and along it.
            const auto from = w.line[w.next - 1], way = corner - from;
            const float size = length(way), along = size > 0 ? std::clamp(dot(w.at - from, way) / size, 0.f, size) : 0;
            aim = from + way * (along / std::max(size, 1e-6f));
            if (!air->clear(w.at, aim)) {
                if (const auto goal = goalOf(w); goal && !w.ticket)
                    ask(w, *goal);
            } else
                for (float part = std::min(near_, size - along); part > air->skin.cell * .25f; part *= .5f)
                    if (const auto there = from + way * ((along + part) / std::max(size, 1e-6f)); air->clear(w.at, there)) {
                        aim = there;
                        break;
                    }
        } else if (w.next + 1 < w.line.size() && away < near_) {
            const auto way = w.line[w.next + 1] - corner;
            const float size = length(way);
            for (float part = std::min(near_ - away, size); part > air->skin.cell * .25f; part *= .5f)
                if (const auto there = corner + way * (part / std::max(size, 1e-6f)); air->clear(w.at, there)) {
                    aim = there;
                    break;
                }
        }
        // Speed limit from the braking distance to the next corners and to the goal.
        float speed = top, along = away;
        auto from = unit(corner - w.at);
        for (std::size_t i = w.next; i < w.line.size() && speed * speed > 2 * brake * along; ++i) {
            const bool ends = i + 1 == w.line.size();
            const auto then = ends ? none : unit(w.line[i + 1] - w.line[i]);
            const float turn_ = length(then - from), slow = ends ? 0 : std::sqrt(3 * w.set.acceleration * std::max(w.set.radius, .3f)) / std::max(turn_, .01f);
            speed = std::min(speed, std::sqrt(slow * slow + 2 * brake * (!ends || w.part ? along : std::max(along - w.how.stop * .5f, 0.f))));
            if (!ends)
                along += length(w.line[i + 1] - w.line[i]), from = then;
        }
        w.hurry = speed, w.soon = std::clamp(away / std::max(speed, .05f * top) + .3f, .7f, ahead);
        to(aim, std::max(speed, .05f * top));
    }
    // Samples velocities around the last choice. The cost is the deviation from the preferred velocity and the time to
    // collision.
    void choose(Wing& w) {
        struct Other {
            glm::vec3 at, base; // Relative position, and the offset of the relative velocity.
            float share, c, size, later;
        };
        std::array<Other, around> others;
        std::size_t count = 0;
        const bool stands = dot(w.desired, w.desired) < 1e-4f;
        for (std::size_t i = 0; i < w.nears; ++i) {
            const auto& o = wings[w.near[i].second];
            const float share = o.set.weight / (w.set.weight + o.set.weight);
            if (share < .02f || (stands && dot(o.velocity, o.velocity) < .01f))
                continue;
            if (w.held > 3 && o.doing != Doing::going && o.set.weight < w.set.weight * 4) // A resting agent is ignored while it blocks the route. It is pushed aside, and returns later.
                continue;
            const auto at = o.at - w.at;
            const float size = (w.set.radius + o.set.radius) * 1.05f, mine = std::max(share, .5f); // Right of way delays the reaction. The share stays at one half or more.
            others[count++] = {at, w.velocity * (1 / mine - 1) + o.velocity, 1 / mine, dot(at, at) - size * size, size, std::max(1.f, .5f / share)};
        }
        w.wanted = w.desired;
        if (!count || w.within) // An agent that leaves an obstacle does not avoid others.
            return;
        const float top = std::max(w.set.speed * std::max(1.f, w.how.pace), .1f);
        const float hurry = stands ? 0 : std::min(2.5f, std::max(0.f, w.held - .5f)); // Cost of standing still, which grows while it is blocked.
        const auto score = [&](glm::vec3 v, float worst, bool walls) {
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
                const float disc = b * b - a * o.c, soon = 1 - b / (a * w.soon);
                if (soon > 0) { // Others are to pass on the left. A near miss on the other side costs most.
                    const auto miss = o.at - to * (b / a) - leftOf(to) * (-.5f * o.size);
                    side += soon * std::max(0.f, 1 - length(miss) / (1.5f * o.size));
                }
                if (const float t = disc > 0 ? (b - std::sqrt(disc)) / a : ahead; t < w.soon)
                    first = std::min(first, t * o.later);
            }
            cost += settings.sideways * side / float(count);
            for (std::size_t k = 0; walls && k < 6; ++k)
                if (const float into = dot(v, glm::vec3(sidesOf[k])); into > .01f * top && w.room[k] < into * aheadWall)
                    first = std::min(first, std::max(w.room[k] / into, .05f) * ahead / aheadWall);
            return cost + 2.5f * (1 / (.1f + first / ahead) - 1 / 1.1f);
        };
        auto best = w.desired;
        float least = score(best, 1e30f, false); // The preferred direction is known to be free.
        const auto consider = [&](glm::vec3 v) {
            const float size = length(v);
            if (size > top)
                v *= top / size;
            if (const float cost = score(v, least, true); cost < least)
                least = cost, best = v;
        };
        if (least > .05f) {
            consider(w.velocity), consider(none);
            auto forward = unit(w.desired);
            if (forward == none)
                forward = unit(w.velocity);
            if (forward == none)
                forward = {1, 0, 0};
            const auto left = leftOf(forward);
            const glm::vec3 up(forward.y * left.z - forward.z * left.y, forward.z * left.x - forward.x * left.z, forward.x * left.y - forward.y * left.x);
            const auto ring = [&](glm::vec3 centre, float radius) {
                for (const auto& d : directions)
                    consider(centre + (forward * d[0] + left * d[1] + up * d[2]) * radius);
            };
            ring(none, top), ring(none, top * .5f);
            for (float radius = top * .3f; radius > top * .04f; radius *= .5f)
                ring(best, radius);
        }
        if (stands && dot(best, best) < .25f && score(none, 1e30f, true) < least + .2f)
            best = none; // Standing agents ignore small gains.
        w.wanted = best;
    }
    void update(float seconds) {
        if (!(seconds > 0) || !std::isfinite(seconds) || !*lives || wings.empty()) {
            ++tick;
            return;
        }
        const auto steps = stepsOf(seconds);
        for (int i = 0; i < steps.count; ++i)
            advance(steps.seconds);
    }
    void advance(float dt) { // One step of up to 0.1 s.
        ++tick;
        renew();
        for (auto& w : wings)
            hear(w), lead(w, dt);
        sortOut();
        const unsigned often = std::max(1u, unsigned(.05f / dt + .5f)); // Steps between two decisions, at 20 Hz.
        for (std::uint32_t i = 0; i < wings.size(); ++i) {
            auto& w = wings[i];
            w.before = w.at;
            if ((tick + w.number) % often == 0)
                neighbours(w, i);
            steer(w, dt);
        }
        for (auto& w : wings)
            if ((tick + w.number) % often == 0)
                choose(w);
            else if (!w.nears)
                w.wanted = w.desired;
        for (auto& w : wings) {
            if (w.set.driven)
                continue;
            auto change = w.wanted - w.velocity;
            const float size = length(change), limit = w.set.acceleration * dt;
            if (size > limit)
                change *= limit / size;
            w.velocity += change;
            const auto to = w.at + w.velocity * dt;
            w.at = !w.within ? air->slide(w.at, to) : w.exits && w.inSight ? air->slide(w.at, to, true) : to;
        }
        for (int pass = 0; pass < 4; ++pass) { // Resolves overlaps.
            for (auto& w : wings) {
                w.push = none;
                float count = 0;
                for (std::uint32_t k = 0; k < w.nears && !w.set.driven && !w.within; ++k) { // An agent that leaves an obstacle is not pushed.
                    const auto& o = wings[w.near[k].second];
                    auto apart = w.at - o.at;
                    const float size = length(apart), deep = w.set.radius + o.set.radius - size;
                    if (deep <= 0)
                        continue;
                    apart = size > 1e-4f ? apart / size : w.number > o.number ? glm::vec3(1, 0, 0) : glm::vec3(-1, 0, 0);
                    w.push += apart * (deep * o.set.weight / (w.set.weight + o.set.weight)), ++count;
                }
                if (count > 2)
                    w.push /= std::sqrt(count - 1);
            }
            for (auto& w : wings)
                if (!(w.push == none))
                    w.at = w.within ? w.at + w.push : air->slide(w.at, w.at + w.push);
        }
        for (std::uint32_t i = 0; i < wings.size(); ++i)
            finish(wings[i], dt), show(i);
    }
    void finish(Wing& w, float dt) {
        if (w.within)
            w.within = !air->free(Air::cellOf(air->local(w.at)));
        if (!w.set.driven) { // Velocity from the actual change of position. Far from the origin it is kept where float precision is coarser than the change.
            const auto did = (w.at - w.before) / dt;
            const float finest = 2.5e-7f * std::max({std::abs(w.at.x), std::abs(w.at.y), std::abs(w.at.z)}) / dt;
            if (w.set.acceleration * dt > finest * 4 || !(length(did - w.velocity) < finest))
                w.velocity = did;
        }
        const float speed = length(w.velocity);
        if (speed > .1f) { // Turns towards the velocity at a limited rate.
            const auto to = w.velocity / speed, gap = to - w.facing;
            const float limit = w.set.turning * dt, size = length(gap);
            const auto part = unit(size > limit ? w.facing + (dot(w.facing, to) < -.99f ? leftOf(w.facing) : gap / size) * limit : to);
            w.facing = part == none ? to : part;
        }
        if (w.doing != Doing::going || w.line.empty())
            return;
        w.left = leftOf_(w);
        const float expected = std::max(w.hurry, .1f) * dt;
        w.progress += ((w.last - w.left) / expected - w.progress) * std::min(1.f, dt / .5f), w.last = w.left;
        const float was = w.held;
        w.held = w.progress < .2f ? w.held + dt : std::max(0.f, w.held - 3 * dt);
        if (!w.ticket && std::floor(w.held / 2) > std::floor(was / 2))
            if (const auto goal = goalOf(w))
                ask(w, *goal);
        const auto end = w.line.back();
        const float away = length(end - w.at);
        const auto there = [&](bool own) { // `own`: it keeps the goal as its post, to go on when the others have left.
            const auto why = w.why;
            rest(w, why == Why::nothing ? Doing::arrived : Doing::stopped), w.why = why;
            if (own)
                w.post = end;
        };
        if (w.held > 6 && !w.part && (w.why != Why::nothing || away < w.how.stop + w.set.radius * 4)) // Blocked by a wall or by other agents.
            return there(true);
        if (w.next + 1 != w.line.size() || w.ticket)
            return;
        if (away <= w.how.stop + .02f)
            return there(false);
        if (w.held > 1 && away < w.how.stop + w.set.radius * 1.5f)
            return there(true);
        const auto far = [](glm::vec3 a, glm::vec3 b) { return dot(a - b, a - b); }; // Squared distances, so that the exchanges below terminate.
        if (w.party && w.held > .7f) // Blocked by a member of its own group: the two exchange their goals.
            for (std::uint32_t k = 0; k < w.nears; ++k)
                if (auto& o = wings[w.near[k].second]; o.party == w.party && o.doing == Doing::arrived && length(o.at - w.at) < (w.set.radius + o.set.radius) * 2 && far(o.at, end) + far(w.at, o.post) < .95f * (far(w.at, end) + far(o.at, o.post))) {
                    const auto mine = w.goal, theirs = o.goal;
                    depart(o, mine, o.on, o.how), depart(w, theirs, w.on, w.how);
                    w.held = 0, w.progress = 1;
                    return;
                }
        // Contact with agents that have arrived at the same goal counts as arrival.
        bool touches = false;
        for (std::uint32_t k = 0; k < w.nears && !touches; ++k) {
            const auto& o = wings[w.near[k].second];
            touches = o.doing != Doing::going && (length(o.at - end) < w.set.radius + o.set.radius || (o.aims && length(o.goal - w.goal) < w.set.radius)) && length(o.at - w.at) < (w.set.radius + o.set.radius) * (speed < w.set.speed * .1f ? 1.8f : 1.25f);
        }
        w.touching = touches ? w.touching + dt : 0;
        if (w.touching > .3f) {
            float count = 1;
            for (const auto& o : wings)
                count += o.doing != Doing::going && o.aims && length(o.goal - w.goal) < w.set.radius;
            if (away < w.how.stop + w.set.radius * (1.5f + 1.3f * cubeRoot(count / .5f)))
                there(false);
        }
    }
    void show(std::uint32_t i) {
        const auto& w = wings[i];
        out[i] = {{w.number, id}, w.set.tag, w.at, w.velocity, w.wanted, w.facing, w.doing, w.why, w.left, w.held};
    }
    void show(const Wing& w) { show(where[w.number]); } // Updates the public state at once after a new goal.
};
namespace {
FlyerSettings checked(FlyerSettings s, const Air& air) {
    const auto refuse = [](const std::string& why) { throw std::invalid_argument("Navigation: " + why); };
    const float most = air.settings.radius;
    if (s.radius == 0)
        s.radius = most;
    if (!real(s.at))
        refuse("FlyerSettings::at must be a finite position within 1,000 km of the origin");
    if (!(s.radius > 0) || s.radius > most * 1.001f)
        refuse("FlyerSettings::radius is " + number(double(s.radius)) + " m, and its volume was made for " + number(double(most)) + " m. Make a volume with a larger radius for it");
    if (!(s.speed >= 0) || !(s.acceleration > 0) || !(s.weight > 0) || !(s.turning > 0) || !std::isfinite(s.speed) || !std::isfinite(s.acceleration) || !std::isfinite(s.weight))
        refuse("A flyer needs a speed of 0 or more, and an acceleration, a turning and a weight of more than 0");
    return s;
}
std::uint32_t nextFlock() {
    static std::atomic<std::uint32_t> count = 0;
    return ++count | 0xc0000000;
}
constexpr std::uint32_t flockSave = 0x31464e52; // RNF1
void note(Notes& n, Wing& w) {
    auto& s = w.set;
    n(w.number, s.radius, s.speed, s.acceleration, s.turning, s.weight, s.driven, s.tag);
    n(w.at, w.velocity, w.wanted, w.facing, w.post, w.goal, w.on, w.how.stop, w.how.pace, w.doing, w.why, w.aims, w.follows, w.party, w.distance, w.held, w.progress);
}
} // namespace
} // namespace detail

using namespace detail;

Flock::Flock(Volume& volume, const FlockSettings& settings) : all(std::make_unique<Flyers>()) {
    if (!settings.most)
        throw std::invalid_argument("Navigation: FlockSettings::most must be 1 or more");
    auto& air = VolumeAccess::of(volume);
    all->air = &air, all->lives = air.alive, all->settings = settings, all->id = nextFlock(), all->seen = air.changes, all->opened = air.opened;
}
Flock::~Flock() {
    if (all && *all->lives)
        for (auto& w : all->wings)
            all->forget(w);
}
Flock::Flock(Flock&&) noexcept = default;
Flock& Flock::operator=(Flock&& other) noexcept {
    std::swap(all, other.all);
    return *this;
}

Member Flock::add(const FlyerSettings& settings) {
    auto& f = *all;
    if (f.wings.size() >= f.settings.most)
        throw std::invalid_argument("Navigation: The flock has " + std::to_string(f.settings.most) + " members already. FlockSettings::most allows more");
    Wing w;
    w.set = checked(settings, *f.air), w.number = ++f.numbers;
    w.at = w.post = f.air->nearest(settings.at, w.set.radius * 2).value_or(settings.at), w.within = !f.air->free(Air::cellOf(f.air->local(w.at)));
    f.where[w.number] = std::uint32_t(f.wings.size());
    f.wings.push_back(std::move(w)), f.out.emplace_back(), f.show(std::uint32_t(f.wings.size() - 1));
    return {f.numbers, f.id};
}
void Flock::remove(Member member) {
    auto& f = *all;
    auto* w = f.need(member, "remove");
    if (!w)
        return;
    f.forget(*w);
    const auto at = std::ptrdiff_t(f.where[member.number]);
    f.wings.erase(f.wings.begin() + at), f.out.erase(f.out.begin() + at), f.where.erase(member.number);
    for (std::size_t i = std::size_t(at); i < f.wings.size(); ++i)
        f.where[f.wings[i].number] = std::uint32_t(i);
    for (auto& other : f.wings)
        other.nears = 0;
}
void Flock::change(Member member, const FlyerSettings& settings) {
    if (auto* w = all->need(member, "change"))
        w->set = checked(settings, *all->air);
}
void Flock::go(Member member, glm::vec3 goal, const Go& how) {
    auto* w = all->need(member, "go");
    if (!w || !real(goal) || all->air->world->indexOf(how.on, "go") == nobody)
        return;
    w->follows = w->party = 0, all->depart(*w, goal, how.on.number, how), all->show(*w);
}
void Flock::go(std::span<const Member> members, glm::vec3 goal, const Go& how) {
    auto& f = *all;
    std::vector<Wing*> who;
    for (const auto member : members)
        if (auto* w = f.need(member, "go"); w && std::ranges::find(who, w) == who.end())
            who.push_back(w);
    if (who.empty() || !real(goal))
        return;
    if (who.size() == 1)
        return go(Member{who[0]->number, f.id}, goal, how);
    auto& world = *f.air->world;
    const auto space = world.indexOf(how.on, "go");
    if (space == nobody)
        return;
    const auto centre = space ? World::outOf(world.spaces[space], goal) : goal;
    glm::vec3 middle(0);
    float wide = 0, slowest = 1e30f;
    for (const auto* w : who)
        middle += w->at / float(who.size()), wide = std::max(wide, w->set.radius), slowest = std::min(slowest, w->set.speed);
    // Goals on a face-centred cubic lattice, one per member.
    const auto spot = f.air->nearest(centre, 4).value_or(centre);
    auto forward = unit(spot - middle);
    if (forward == none)
        forward = {0, 0, 1};
    const auto side = leftOf(forward);
    const glm::vec3 up(forward.y * side.z - forward.z * side.y, forward.z * side.x - forward.x * side.z, forward.x * side.y - forward.y * side.x);
    const float gap = wide * 3 * .70710678f;
    int reach = 2;
    while (std::size_t(reach * reach * reach) * 2 < who.size() * 3)
        ++reach;
    std::vector<std::pair<int, glm::ivec3>> cells;
    for (int z = -reach; z <= reach; ++z)
        for (int y = -reach; y <= reach; ++y)
            for (int x = -reach; x <= reach; ++x)
                if (((x + y + z) & 1) == 0)
                    cells.push_back({x * x + y * y + z * z, {x, y, z}});
    detail::sort(cells, [](const auto& a, const auto& b) { return a.first != b.first ? a.first < b.first : a.second.z != b.second.z ? a.second.z < b.second.z : a.second.y != b.second.y ? a.second.y < b.second.y : a.second.x < b.second.x; });
    struct Spot {
        glm::vec3 local, at;
    };
    std::vector<Spot> places;
    for (const auto& [far, v] : cells) {
        if (places.size() == who.size())
            break;
        const auto local = glm::vec3(v) * gap;
        if (const auto at = spot + side * local.x + up * local.y + forward * local.z; f.air->clear(spot, at) && f.air->free(Air::cellOf(f.air->local(at))))
            places.push_back({local, at});
    }
    while (places.size() < who.size())
        places.push_back({glm::vec3(0), spot});
    // Assigns the goals by the position in the group, so that the routes do not cross.
    const auto seenAs = [&](const Wing* w) { const auto off = w->at - middle; return glm::vec3(dot(off, side), dot(off, up), dot(off, forward)); };
    const auto by = [&](int axis, std::size_t from, std::size_t count) {
        detail::sort(std::span(who).subspan(from, count), [&](const Wing* a, const Wing* b) { const float x = seenAs(a)[axis], y = seenAs(b)[axis]; return x != y ? x < y : a->number < b->number; });
        detail::sort(std::span(places).subspan(from, count), [&](const Spot& a, const Spot& b) {
            for (int k = 0; k < 3; ++k)
                if (const float x = a.local[(axis + k) % 3], y = b.local[(axis + k) % 3]; x != y)
                    return x < y;
            return false;
        });
    };
    std::size_t row = 1;
    while (row * row * row < who.size())
        ++row;
    by(0, 0, who.size());
    for (std::size_t i = 0; i < who.size(); i += row * row) {
        const auto slab = std::min(row * row, who.size() - i);
        by(1, i, slab);
        for (std::size_t k = 0; k < slab; k += row)
            by(2, i + k, std::min(row, slab - k));
    }
    const auto party = ++f.parties;
    for (std::size_t i = 0; i < who.size(); ++i) {
        auto own = how;
        own.pace *= slowest / std::max(who[i]->set.speed, 1e-6f);
        who[i]->follows = 0, who[i]->party = party, f.depart(*who[i], space ? world.seenFrom(space, {places[i].at, 0}) : places[i].at, how.on.number, own), f.show(*who[i]);
    }
}
void Flock::follow(Member member, Member whom, float distance) {
    auto* w = all->need(member, "follow");
    if (!w || !all->need(whom, "follow") || member.number == whom.number)
        return;
    distance = std::max(distance, w->set.radius * 2);
    if (w->doing != Doing::going && (w->follows != whom.number || w->distance != distance)) // The distance can be shorter than before.
        all->rest(*w, Doing::standing);
    w->follows = whom.number, w->party = 0, w->distance = distance, w->asked = 1;
}
void Flock::stop(Member member) {
    if (auto* w = all->need(member, "stop"))
        all->halt(*w), all->show(*w);
}
void Flock::place(Member member, glm::vec3 at) {
    auto* w = all->need(member, "place");
    if (!w || !real(at))
        return;
    w->at = all->air->nearest(at, w->set.radius * 2).value_or(at), w->within = !all->air->free(Air::cellOf(all->air->local(w->at)));
    w->velocity = w->wanted = none, w->nears = 0, all->halt(*w), all->show(*w);
}
void Flock::update(float seconds) { all->update(seconds); }
void Flock::moved(Member member, glm::vec3 at, glm::vec3 velocity) {
    auto* w = *all->lives ? all->find(member) : nullptr;
    if (w && real(at) && real(velocity))
        w->at = at, w->velocity = velocity, w->within = !all->air->free(Air::cellOf(all->air->local(at)));
}
std::span<const Flyer> Flock::flyers() const { return all->out; }
Flyer Flock::state(Member member) const {
    const auto at = all->where.find(member.number);
    return member.map != all->id || at == all->where.end() ? Flyer{} : all->out[at->second];
}
std::uint32_t Flock::id() const { return all->id; }

void Flock::draw(render::DebugLines& lines, glm::vec3 eye, float distance) const {
    for (const auto& w : all->wings) {
        if (length(w.at - eye) > distance)
            continue;
        const glm::vec4 colour = w.doing == Doing::stopped ? glm::vec4(1, .2f, .2f, 1) : w.held > 1 ? glm::vec4(1, .7f, .1f, 1) : w.doing == Doing::going ? glm::vec4(.2f, 1, .4f, 1) : glm::vec4(.8f, .8f, .8f, 1);
        for (int axis = 0; axis < 3; ++axis) {
            glm::vec3 a(0), b(0);
            a[(axis + 1) % 3] = b[(axis + 2) % 3] = w.set.radius;
            auto last = w.at + a;
            for (const auto to : {(a + b) * .70710678f, b, (b - a) * .70710678f, -a, (a + b) * -.70710678f, -b, (a - b) * .70710678f, a})
                lines.line(last, w.at + to, colour, 1), last = w.at + to;
        }
        lines.line(w.at, w.at + w.velocity * .5f, {1, 1, 1, 1}, 2);
        auto last = w.at;
        for (std::size_t i = w.next; i < w.line.size(); ++i)
            lines.line(last, w.line[i], {colour.r, colour.g, colour.b, .5f}, 1), last = w.line[i];
    }
}

std::vector<std::byte> Flock::save() const {
    auto& f = *all;
    Notes n;
    auto kind = flockSave, numbers = f.numbers, parties = f.parties;
    auto tick = f.tick;
    n(kind, numbers, parties, tick);
    n.count(f.wings.size(), 1);
    for (const auto& w : f.wings) {
        auto copy = w;
        note(n, copy);
    }
    return n.sealed();
}
bool Flock::restore(std::span<const std::byte> bytes) {
    auto& f = *all;
    Notes n(bytes);
    std::uint32_t kind = 0, numbers = 0, parties = 0, last = 0;
    std::uint64_t tick = 0;
    n(kind, numbers, parties, tick);
    if (!n.good() || kind != flockSave || !*f.lives)
        return false;
    std::vector<Wing> wings(n.count(0, 100));
    for (auto& w : wings) {
        note(n, w);
        const auto& s = w.set;
        if (!n.good() || w.number <= last || w.number > numbers || w.doing > Doing::stopped || w.why > Why::notLoaded || !real(w.at) || !real(w.velocity) || !real(w.wanted) || !real(w.facing) || !real(w.post) || !real(w.goal) ||
            !(s.radius > 0) || s.radius > f.air->settings.radius * 1.001f || !(s.speed >= 0) || !(s.acceleration > 0) || !(s.weight > 0) || !(s.turning > 0) || !(w.how.stop >= 0) || !(w.how.pace >= 0) || !(w.held >= 0) ||
            !std::isfinite(s.speed) || !std::isfinite(s.acceleration) || !std::isfinite(s.weight) || !std::isfinite(w.how.stop) || !std::isfinite(w.how.pace) || !std::isfinite(w.distance))
            return false;
        last = w.number;
    }
    if (!n.done() || wings.size() > f.settings.most)
        return false;
    for (auto& w : f.wings)
        f.forget(w);
    f.wings = std::move(wings), f.numbers = std::max(f.numbers, numbers), f.parties = parties, f.tick = tick, f.seen = f.air->changes, f.opened = f.air->opened, f.turn = 0;
    f.where.clear(), f.out.assign(f.wings.size(), {});
    for (std::uint32_t i = 0; i < f.wings.size(); ++i) {
        auto& w = f.wings[i];
        f.where[w.number] = i, w.within = !f.air->free(Air::cellOf(f.air->local(w.at)));
        if (w.doing == Doing::going) { // The route is not saved. It is searched again.
            const auto why = w.why;
            if (const auto goal = f.goalOf(w); !goal)
                f.halt(w);
            else if (!f.straight(w, *goal))
                f.ask(w, *goal), w.left = length(*goal - w.at), w.why = why;
        }
        f.show(i);
    }
    return true;
}
} // namespace raysynapse::navigation
