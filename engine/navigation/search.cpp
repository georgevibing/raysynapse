#include "map.hpp"

#include <cmath>
#include <utility>

// The shortest way over polygons. A node is what one can see of an edge from the last corner of the way, as in
// Polyanya (Cui, Harabor and Grastien, 2017), so ground of one price gives the exact answer and not only a good one.
// Where the price of the ground changes the way crosses at one good place, and links are jumps of the search.
namespace engine::navigation::detail {
struct Node {
    glm::vec2 root{0}, left{0}, right{0}; // The last corner, and the ends of what it sees of the edge into `polygon`.
    float g = 0, f = 0;                   // To the root, and the least that the whole way can be.
    std::uint32_t polygon = 0, from = nobody, parent = nobody; // From nobody: the root is inside the polygon.
    std::uint32_t key = 0;                // Of the root in Scratch::table.
    std::uint32_t rightKey = 0, leftKey = 0; // Of the ends if they are vertices, and `turns` if one can go around them.
    glm::vec2 bend{0};      // Between the root of the parent and this one.
    std::uint32_t link = 0; // That led to the root.
    glm::vec2 in{0};        // The direction in which the way came to the root, and to which side it turned there.
    float turn = 0;
    bool bent = false;
    bool arrives = false; // Goes straight to the goal from here, and `f` is what that costs.
};
struct Scratch {
    std::vector<Node> nodes;
    std::vector<std::pair<float, std::uint32_t>> heap;
    struct Best { // The shortest known way to a place.
        std::uint32_t stamp = 0;
        float g = 0;
    };
    std::vector<Best> table;
    std::uint32_t stamp = 0;
    bool started = false;

    void clear(std::size_t places) {
        nodes.clear(), heap.clear(), started = true;
        if (table.size() < places)
            table.resize(places);
        if (!++stamp)
            std::ranges::fill(table, Best()), stamp = 1;
    }
    float& best(std::uint32_t place) {
        auto& out = table[place];
        if (out.stamp != stamp)
            out = {stamp, 1e30f};
        return out.g;
    }
};

namespace {
constexpr std::uint32_t turns = 1u << 31;
constexpr float same = 1e-3f; // Metres. Ends this near to a corner are the corner.
bool near(glm::vec2 a, glm::vec2 b) { return dot(a - b, a - b) < same * same; }

// The shortest way from a root through an edge to a point behind it. `bend` is the end of the edge that it goes around.
float through(const Node& n, glm::vec2 goal, const glm::vec2** bend = nullptr) {
    if (n.from == nobody)
        return length(goal - n.root);
    const auto edge = n.left - n.right;
    if (cross(edge, goal - n.right) > 0) { // On the side of the root: as far as its mirror image.
        const auto away = goal - n.right;
        const float size = dot(edge, edge);
        goal = n.right + edge * (2 * dot(away, edge) / size) - away;
    }
    const auto to = goal - n.root;
    if (cross(n.right - n.root, to) < 0) {
        if (bend)
            *bend = &n.right;
        return length(n.right - n.root) + length(goal - n.right);
    }
    if (cross(n.left - n.root, to) > 0) {
        if (bend)
            *bend = &n.left;
        return length(n.left - n.root) + length(goal - n.left);
    }
    return length(to);
}
} // namespace

bool World::search(Search& one, unsigned mostSearched) const {
    auto& out = one.out;
    const auto &from = one.from, &to = one.to;
    const auto& who = one.request.who;
    if (!one.scratch) {
        const std::scoped_lock hold(scratchLock);
        if (scratches.empty())
            one.scratch = std::make_shared<Scratch>();
        else
            one.scratch = std::move(scratches.back()), scratches.pop_back();
        one.scratch->started = false;
    }
    auto& s = *one.scratch;
    // Vertices come first, then places on every side for ways that go into ground of another price there, then links.
    const auto home = space(to.polygon); // The space of the goal.
    float cheapest = never, dearest = 0;
    const auto goalBlind = poly(to.polygon).blind, startBlind = poly(from.polygon).blind;
    for (std::size_t kind = 0; kind < kinds; ++kind)
        if (used >> kind & 1 && who.price[kind] < never)
            cheapest = std::min(cheapest, std::max(who.price[kind], 1e-3f)), dearest = std::max(dearest, who.price[kind]);
    const std::uint32_t perSide = cheapest == dearest ? 0 : 7;
    const auto firstSide = std::uint32_t(corners.size()), firstLink = firstSide + sideRanges.end * perSide;
    // Every corner of ground of another kind or of a closed door may be a corner of the way.
    bool plain = cheapest == dearest;
    for (std::size_t kind = 0; kind < kinds; ++kind)
        plain = plain && !(used >> kind & 1 && who.price[kind] == never);
    for (auto at = marks.begin(); plain && at != marks.end() && at->first <= 0xffff; ++at)
        plain = doorOpen(at->first, who);
    struct Quick { // Links that are faster than walking beside them.
        glm::vec2 from;
        float rest;
    };
    struct View { // The goal and these links, from one space.
        bool ready = false;
        glm::vec2 goal{0};
        std::vector<Quick> quick;
    };
    std::vector<View> views(std::max<std::size_t>(one.spaces.size(), 1));
    const auto view = [&](std::uint32_t from_) -> const View& {
        auto& v = views[from_];
        if (std::exchange(v.ready, true))
            return v;
        const auto from2 = [&](const Place& place) { return flat(seenFrom(one.spaces, from_, place)); };
        v.goal = from2({to.at, home});
        for (const auto& end : ends) {
            const auto& link = links.at(end.link);
            const auto a = from2(end.back ? Place{link.end, link.endIn} : Place{link.start, link.startIn}), b = from2(end.back ? Place{link.start, link.startIn} : Place{link.end, link.endIn});
            const float cost = (link.set.wait + link.set.seconds) * who.speed;
            if (link.open && who.links >> link.set.kind & 1 && cost < length(b - a) * cheapest)
                v.quick.push_back({a, cost + length(v.goal - b) * cheapest});
        }
        return v;
    };
    const auto goal = view(home).goal;
    const auto estimate = [&](Node& n) {
        const auto& from_ = view(one.spaces.empty() ? 0 : space(n.polygon));
        float h = through(n, from_.goal) * cheapest;
        for (const auto& q : from_.quick)
            h = std::min(h, through(n, q.from) * cheapest + q.rest);
        n.f = n.g + h;
    };
    const auto push = [&](std::uint32_t node) {
        s.heap.emplace_back(-s.nodes[node].f, ~node); // The least first, and of equal ones the older.
        std::ranges::push_heap(s.heap);
    };
    // Sums of many steps differ in their last digits.
    const auto slack = [](float g) { return 1e-4f + g * 2e-6f; };
    std::uint32_t last = nobody; // The node that has arrived.
    if (!s.started) {
        s.clear(firstLink + ends.size());
        Node start;
        start.root = flat(from.at), start.polygon = from.polygon, start.key = 0;
        s.best(0) = 0;
        estimate(start);
        s.nodes.push_back(start), push(0);
    }
    const auto most = 4096 + 64 * slots.size() * 8; // Far more than any way needs.
    const auto enough = std::uint64_t(out.searched) + mostSearched;
    while (!s.heap.empty() && last == nobody && s.nodes.size() < most) {
        if (out.searched >= enough)
            return false;
        auto index = ~s.heap.front().second;
        std::ranges::pop_heap(s.heap), s.heap.pop_back();
        while (s.nodes.size() < most) { // Goes on without the heap while there is only one way.
            // More than one polygon can add, so that `n` stays where it is.
            if (const auto room = 1024 + ends.size() + poly(s.nodes[index].polygon).count * std::size_t(3 * (perSide + 1)); s.nodes.capacity() - s.nodes.size() < room)
                s.nodes.reserve(s.nodes.capacity() * 2 + room);
            const auto& n = s.nodes[index];
            if (n.g > s.best(n.key) + slack(n.g))
                break;
            const auto& row = rows[n.polygon >> 12];
            const auto& p = row.polys[n.polygon & 0xfff];
            const float price = std::max(who.price[p.kind], 1e-3f);
            const auto begin = std::uint32_t(s.nodes.size());
            if (n.polygon == to.polygon) {
                const float whole = n.g + through(n, goal) * price;
                if (n.arrives || whole <= n.f + slack(whole)) {
                    last = index;
                    break;
                }
                // Straight on over dear ground. To leave it, or to take a link from here, can still be better.
                auto m = n;
                m.arrives = true, m.f = whole;
                s.nodes.push_back(m);
            }
            const std::span all(row.sides + p.first, p.count);
            const auto keyOf = [&](const Side& side) { return side.vertex | (side.corner == 1 || (side.corner && !plain) ? turns : 0); };
            // Into the polygon behind a side, seeing it from `right` to `left` from a root.
            const auto enter = [&](std::size_t side, glm::vec2 right, std::uint32_t rightKey, glm::vec2 left, std::uint32_t leftKey, glm::vec2 root, std::uint32_t key, float g, float turn) {
                const auto target = all[side].to;
                if (target == nobody || near(left, right))
                    return;
                const auto& q = rows[target >> 12].polys[target & 0xfff];
                if ((q.blind && q.blind != goalBlind && q.blind != startBlind) || !allows(q, who))
                    return;
                Node m;
                m.in = turn != 0 ? root - n.root : n.in, m.turn = turn != 0 ? turn : n.turn;
                // A short way bends by less than half a circle.
                const auto ahead = [&](glm::vec2 end) { const float off = m.turn * cross(m.in, end - root); return off > 0 || (off > -1e-3f && dot(m.in, end - root) > 0); };
                if (m.turn != 0 && !ahead(left) && !ahead(right))
                    return;
                // Another way that is known to be shorter, to the corner or along this side from one of its ends.
                const auto margin = slack(g);
                if (key != n.key) {
                    auto& best = s.best(key);
                    if (g > best + margin)
                        return;
                    best = std::min(best, g);
                }
                const float toRight = g + length(right - root) * price, toLeft = g + length(left - root) * price;
                const auto &a = all[side], &b = all[side + 1 < all.size() ? side + 1 : 0];
                auto &bestRight = s.best(a.vertex), &bestLeft = s.best(b.vertex);
                if (toLeft > bestRight + (leftKey ? a.length : length(left - a.at)) * price + margin || toRight > bestLeft + (rightKey ? a.length : length(right - b.at)) * price + margin)
                    return;
                if (rightKey)
                    bestRight = std::min(bestRight, toRight);
                if (leftKey)
                    bestLeft = std::min(bestLeft, toLeft);
                if (near(left, root) || near(right, root)) // Around the root, but never in a circle.
                    for (auto i = index; i != nobody && s.nodes[i].key == key; i = s.nodes[i].parent)
                        if (s.nodes[i].polygon == target)
                            return;
                m.polygon = target, m.from = n.polygon, m.parent = index;
                const float beyond = std::max(who.price[q.kind], 1e-3f);
                if (beyond == price) {
                    m.root = root, m.key = key, m.g = g, m.right = right, m.left = left, m.rightKey = rightKey, m.leftKey = leftKey;
                    estimate(m);
                    s.nodes.push_back(m);
                    return;
                }
                // Where the price changes a way can bend anywhere on the side. Some places are tried: the one that is
                // best for a straight way to the goal, and others at fixed distances.
                const auto keys = firstSide + (slotOf(n.polygon).firstSide + p.first + std::uint32_t(side)) * perSide;
                const auto parts = std::min(std::uint32_t(a.length / 1.5f) + 1, perSide - 2);
                const auto fixed = [&](std::uint32_t i) { return a.at + (b.at - a.at) * (float(i) / float(parts)); };
                m.bend = root, m.bent = !(root == n.root), m.in = glm::vec2(0), m.turn = 0;
                m.right = a.at, m.left = b.at, m.rightKey = keyOf(a), m.leftKey = keyOf(b);
                const auto over = [&](std::uint32_t place, glm::vec2 x) {
                    m.root = x, m.g = g + length(x - root) * price, m.key = keys + place;
                    for (std::uint32_t i = 0; i <= parts; ++i) // Not if walking along the side from another one is as good.
                        if (m.g + 1e-5f >= s.best(keys + i) + length(x - fixed(i)) * std::min(price, beyond))
                            return;
                    auto& best = s.best(m.key);
                    if (m.g + 1e-5f >= best)
                        return;
                    best = m.g;
                    estimate(m);
                    s.nodes.push_back(m);
                };
                const auto along = left - right;
                const auto on = [&](glm::vec2 x) { return dot(x - right, along) / dot(along, along); };
                float low = 0, high = 1;
                const auto cost = [&](float t) { const auto x = right + along * t; return length(x - root) * price + length(goal - x) * beyond; };
                for (int i = 0; i < 16; ++i) {
                    const float u = low + (high - low) * .382f, v = low + (high - low) * .618f;
                    (cost(u) <= cost(v) ? high : low) = cost(u) <= cost(v) ? v : u;
                }
                over(perSide - 1, right + along * ((low + high) * .5f));
                for (std::uint32_t i = 0; i <= parts; ++i)
                    if (const float t = on(fixed(i)); t > -1e-4f && t < 1 + 1e-4f)
                        over(i, fixed(i));
            };
            const auto count = all.size();
            if (n.from == nobody) {
                for (std::size_t i = 0; i < count; ++i)
                    enter(i, all[i].at, keyOf(all[i]), all[(i + 1) % count].at, keyOf(all[(i + 1) % count]), n.root, n.key, n.g, 0);
            } else {
                std::size_t entry = 0, steps = count - 1;
                while (entry < count && all[entry].to != n.from)
                    ++entry;
                while (steps && all[(entry + 1) % count].to == n.from)
                    entry = (entry + 1) % count, --steps; // Two edges in one line.
                // From an end of the edge itself, or a rounding error beside it, that end hides nothing.
                const bool atRight = near(n.right, n.root), atLeft = near(n.left, n.root);
                const auto right = atRight ? glm::vec2(0) : n.right - n.root, left = atLeft ? glm::vec2(0) : n.left - n.root;
                const float rightSize = length(right), leftSize = length(left);
                auto a = (entry + 1) % count;
                { // By now a shorter way may be known.
                    const float margin = slack(n.g);
                    if (n.g + leftSize * price > s.best(all[a].vertex) + length(n.left - all[a].at) * price + margin || n.g + rightSize * price > s.best(all[(a + count - 1) % count].vertex) + length(n.right - all[(a + count - 1) % count].at) * price + margin)
                        break;
                }
                ++out.searched;
                float aRight = cross(right, all[a].at - n.root), aLeft = cross(left, all[a].at - n.root);
                for (std::size_t i = 0; i < steps; ++i) { // From the right end of the edge around to the left one.
                    const auto b = (a + 1) % count;
                    const float bRight = cross(right, all[b].at - n.root), bLeft = cross(left, all[b].at - n.root);
                    const auto pa = all[a].at, pb = all[b].at;
                    const auto ka = keyOf(all[a]), kb = keyOf(all[b]);
                    if (all[a].to != nobody && all[a].to != n.from) {
                        // What is seen: to the left of the right ray and to the right of the left one.
                        auto start = pa, end = pb;
                        auto startKey = ka, endKey = kb;
                        const bool hiddenRight = !atRight && aRight <= 0 && bRight <= 0, hiddenLeft = !atLeft && aLeft >= 0 && bLeft >= 0;
                        bool seen = !hiddenRight && !hiddenLeft, partRight = seen && aRight < 0, partLeft = seen && bLeft > 0;
                        if (partRight) {
                            start = pa + (pb - pa) * (aRight / (aRight - bRight)), startKey = 0;
                            if (near(start, pa))
                                start = pa, startKey = ka | (n.rightKey & turns), partRight = false; // What is lost here is wide further on, so one can turn here instead.
                            else if (near(start, pb))
                                seen = false;
                        }
                        if (partLeft) {
                            end = pa + (pb - pa) * (aLeft / (aLeft - bLeft)), endKey = 0;
                            if (near(end, pb))
                                end = pb, endKey = kb | (n.leftKey & turns), partLeft = false;
                            else if (near(end, pa))
                                seen = false;
                        }
                        if (n.rightKey & turns && (hiddenRight || partRight))
                            enter(a, pa, ka, partRight && seen ? start : pb, partRight && seen ? startKey : kb, n.right, n.rightKey & ~turns, n.g + rightSize * price, -1);
                        if (seen)
                            enter(a, start, startKey, end, endKey, n.root, n.key, n.g, 0);
                        // A wall in the line of sight, and the opening behind its end. It turns there, and not where the edge ends.
                        if (hiddenRight && !(n.rightKey & turns) && ka & turns && aRight > -same * rightSize && dot(right, pa - n.right) > 0)
                            enter(a, pa, ka, pb, kb, pa, ka & ~turns, n.g + length(pa - n.root) * price, -1);
                        if (hiddenLeft && !(n.leftKey & turns) && kb & turns && bLeft < same * leftSize && dot(left, pb - n.left) > 0)
                            enter(a, pa, ka, pb, kb, pb, kb & ~turns, n.g + length(pb - n.root) * price, 1);
                        if (n.leftKey & turns && (hiddenLeft || partLeft))
                            enter(a, partLeft && seen ? end : pa, partLeft && seen ? endKey : ka, pb, kb, n.left, n.leftKey & ~turns, n.g + leftSize * price, 1);
                    }
                    a = b, aRight = bRight, aLeft = bLeft;
                }
            }
            if (p.links)
                for (auto end = std::ranges::lower_bound(ends, n.polygon, {}, &End::polygon); end != ends.end() && end->polygon == n.polygon; ++end) {
                    const auto& link = links.at(end->link);
                    const auto target = end->back ? link.from : link.to;
                    if (!link.open || !(who.links >> link.set.kind & 1) || !allows(poly(target), who))
                        continue;
                    const glm::vec2* bend = nullptr;
                    Node m;
                    m.g = n.g + through(n, flat(end->back ? link.end : link.start), &bend) * price + link.seconds() * who.speed;
                    m.root = flat(end->back ? link.start : link.end), m.polygon = target, m.parent = index, m.link = link.set.kind;
                    m.link = end->link << 1 | std::uint32_t(end->back), m.key = firstLink + std::uint32_t(end - ends.begin());
                    if (bend)
                        m.bend = *bend, m.bent = true;
                    auto& best = s.best(m.key);
                    if (m.g + 1e-5f >= best)
                        continue;
                    best = m.g;
                    estimate(m), s.nodes.push_back(m);
                }
            const auto added = std::uint32_t(s.nodes.size()) - begin;
            if (added == 1 && s.nodes[begin].polygon != to.polygon) { // One that arrives has to be the best of all.
                index = begin;
                continue;
            }
            for (std::uint32_t i = 0; i < added; ++i)
                push(begin + i);
            break;
        }
    }

    // From the goal back to the start.
    const auto finish = [&] {
        if (last == nobody) {
            out.is = Is::none;
            return;
        }
        const auto place = [&](glm::vec2 at, std::uint32_t polygon) { return glm::vec3(at.x, height(polygon, at), at.y); };
        auto target = to.at;
        const auto push_ = [&](glm::vec3 at, Link link, std::uint32_t in) { out.corners.push_back({at, link, handle(in), at}); };
        push_(to.at, {}, home);
        double cost = 0;
        const auto walked = [&](glm::vec3 at, float price) { // Walks from there to the target.
            const float metres = length(target - at);
            out.length += metres, cost += double(metres * price), target = at;
        };
        const auto corner = [&](glm::vec3 at, float price, std::uint32_t in) {
            walked(at, price);
            if (near(flat(out.corners.back().at), flat(at)) && !out.corners.back().link)
                out.corners.back().at = out.corners.back().local = at;
            else
                push_(at, {}, in);
        };
        {
            const glm::vec2* bend = nullptr;
            const auto& n = s.nodes[last];
            through(n, goal, &bend);
            if (bend)
                corner(place(*bend, n.polygon), who.price[poly(n.polygon).kind], home);
        }
        for (auto index = last; index != nobody; index = s.nodes[index].parent) {
            const auto& n = s.nodes[index];
            out.polygons.push_back(n.polygon);
            const auto* parent = n.parent == nobody ? nullptr : &s.nodes[n.parent];
            if (!parent) {
                walked(from.at, who.price[poly(n.polygon).kind]);
                push_(from.at, {}, space(from.polygon));
                break;
            }
            const float price = who.price[poly(n.polygon).kind];
            if (n.from == nobody) { // Over a link.
                const auto& link = links.at(n.link >> 1);
                const bool back = n.link & 1;
                corner(back ? link.start : link.end, price, back ? link.startIn : link.endIn);
                target = back ? link.end : link.start;
                push_(target, {n.link >> 1, id}, back ? link.endIn : link.startIn);
                out.seconds += link.seconds();
            } else { // Through the edge, at the height that it has there.
                const auto all = sides(n.from);
                std::size_t side = 0;
                while (side < all.size() && all[side].to != n.polygon)
                    ++side;
                const auto &a = all[side], &b = all[(side + 1) % all.size()];
                const auto edge = b.at - a.at, way = n.root - flat(target);
                const float slope = cross(edge, way), at = std::abs(slope) > 1e-9f ? std::clamp(cross(flat(target) - a.at, way) / cross(edge, way), 0.f, 1.f) : 0;
                const auto x = a.at + edge * at;
                if (std::abs(slope) > 1e-9f)
                    walked({x.x, a.y + (b.y - a.y) * at, x.y}, price);
                if (!(n.root == parent->root))
                    corner(place(n.root, n.from), who.price[poly(n.from).kind], space(n.from));
            }
            if (n.bent)
                corner(place(n.bend, parent->polygon), who.price[poly(parent->polygon).kind], space(parent->polygon));
        }
        std::ranges::reverse(out.corners), std::ranges::reverse(out.polygons);
        out.seconds += out.length / std::max(who.speed, 1e-3f);
        out.is = Is::complete;
    };
    finish();
    if (out.is == Is::complete && !one.whole)
        out.is = one.far ? Is::notLoaded : Is::ends;
    const std::scoped_lock hold(scratchLock);
    scratches.push_back(std::move(one.scratch));
    return true;
}
} // namespace engine::navigation::detail

namespace engine::navigation {
using namespace detail;
void World::begin(Search& one) const { // Finds the ground at both ends.
    const auto& [number_, from, to, who, reach] = one.request;
    one.out = {}, one.out.version = changes, one.far = false;
    one.spaces.clear();
    if (spaces.size() > 1)
        one.spaces = spaces;
    one.from = nearest(from, reach, who), one.to = {};
    if (one.scratch)
        one.scratch->started = false;
    if (one.from.polygon == nobody) {
        if ((!from.space || from.space == nobody) && missing(from.at, reach.side))
            one.out.is = Is::notLoaded, one.out.missing = from.at, one.out.rest = to.space && to.space != nobody ? 0 : length(to.at - from.at);
        return;
    }
    one.to = nearest(to, reach, who);
    one.whole = one.to.polygon != nobody && way(one.from.polygon, one.to.polygon, who) == Way::yes;
    if (!one.whole && !(one.far = beyond(one))) { // As near as it goes, without a search that could only fail.
        std::vector<bool> can;
        (void)way(one.from.polygon, one.from.polygon, who, &can);
        one.to = nearestOf(to, can);
    }
}
Path World::path(const Place& from, const Place& to, const Who& who, const Reach& reach) const {
    Search one;
    one.request = {0, from, to, who, reach};
    begin(one);
    if (one.to.polygon != nobody)
        (void)search(one, ~0u);
    return std::move(one.out);
}
// Every request gets a part of the step. One that needs more goes on in the next steps, beside the others.
void World::serve() {
    searched = 0;
    const auto all = std::max(settings.searched, 1u), least = std::max(all / 4, 1u);
    const auto work = [&](const Search& one) { return one.whole ? 8 : 8 + unsigned(slots.size() / 16); }; // Of begin(). To find how far it gets takes a look at everything.
    const auto run = [&](Search& one, unsigned most) {
        const auto before = one.out.searched;
        const bool done = one.to.polygon == nobody || search(one, most);
        searched += one.out.searched - before;
        if (done)
            answers[one.request.number] = std::move(one.out);
        return done;
    };
    const auto go = [&](unsigned most) { // On with the long one.
        if (!running && !longer.empty()) {
            running.emplace().request = std::move(longer.front()), longer.pop_front();
            begin(*running), searched += work(*running);
        }
        if (!running)
            return;
        if (running->out.version != changes) // From the start again, and with more work in each step, so that it ends.
            begin(*running), ++running->again;
        if (run(*running, most << std::min(running->again, 8u)))
            running.reset();
    };
    go(requests.empty() ? all : all / 2);
    while (!requests.empty() && searched < all) {
        Search one;
        one.request = std::move(requests.front()), requests.pop_front();
        begin(one), searched += work(one);
        if (run(one, std::max(all > searched ? all - searched : 0, least)))
            continue;
        if (!running && longer.empty())
            running = std::move(one);
        else {
            longer.push_back(std::move(one.request));
            const std::scoped_lock hold(scratchLock);
            scratches.push_back(std::move(one.scratch));
        }
    }
    while ((running || !longer.empty()) && searched < all)
        go(all - searched);
}
bool World::fresh(const Path& path, const Who& who) const {
    for (const auto polygon : path.polygons)
        if (!there(polygon) || slotOf(polygon).version > path.version || !allows(poly(polygon), who))
            return false;
    return std::ranges::all_of(path.corners, [&](const Corner& corner) {
        const auto at = links.find(corner.link.number);
        return !corner.link || (at != links.end() && at->second.open && at->second.from != nobody);
    });
}

std::uint32_t World::ask(const Place& from, const Place& to, const Who& who, const Reach& reach) {
    requests.push_back({++tickets, from, to, who, reach});
    return tickets;
}
std::optional<Path> World::take(std::uint32_t ticket) {
    const auto at = answers.find(ticket);
    if (at == answers.end())
        return std::nullopt;
    std::optional<Path> out(std::move(at->second));
    answers.erase(at);
    return out;
}

Path Map::path(glm::vec3 from, glm::vec3 to, const Who& who, const Reach& reach) const {
    auto out = world->path({from, nobody}, {to, nobody}, who, reach);
    world->show(out);
    return out;
}
Ticket Map::find(glm::vec3 from, glm::vec3 to, const Who& who, const Reach& reach) { return {world->ask({from, nobody}, {to, nobody}, who, reach), world->id}; }
std::optional<Path> Map::take(Ticket ticket) {
    auto out = ticket.map == world->id ? world->take(ticket.number) : std::nullopt;
    if (out)
        world->show(*out);
    return out;
}
void Map::forget(Ticket ticket) {
    if (ticket.map != world->id)
        return;
    world->answers.erase(ticket.number);
    const auto its = [&](const Request& request) { return request.number == ticket.number; };
    std::erase_if(world->requests, its), std::erase_if(world->longer, its);
    if (world->running && its(world->running->request))
        world->running.reset();
}
bool Map::fresh(const Path& path, const Who& who) const { return world->fresh(path, who); }
} // namespace engine::navigation
