#include "map.hpp"

#include <cmath>
#include <utility>

// Any-angle search over polygons. A node is the interval of an edge that is visible from the last corner of the path, as in
// Polyanya (Cui, Harabor and Grastien, 2017), so on ground of one price the path is optimal. Where the price changes, the
// path crosses at one of several sampled points. Links connect nodes directly.
namespace raysynapse::navigation::detail {
struct Node {
    glm::vec2 root{0}, left{0}, right{0}; // The last corner, and the ends of the interval that it sees of the edge into `polygon`.
    float g = 0, f = 0;                   // Cost to the root, and lower bound of the whole path.
    std::uint32_t polygon = 0, from = nobody, parent = nobody; // From nobody: the root is inside the polygon.
    std::uint32_t key = 0;                // Of the root in Scratch::table.
    std::uint32_t rightKey = 0, leftKey = 0; // Of the ends if they are vertices, with `turns` if a path can bend around them.
    glm::vec2 bend{0};      // Between the root of the parent and this one.
    std::uint32_t link = 0; // That led to the root, or `jumped` and the number of a jump.
    glm::vec2 off{0};       // Where the jump begins if the root is where it ends, or the other way around.
    glm::vec2 in{0};        // Direction in which the path reached the root, and the side to which it turned there.
    float turn = 0;
    bool bent = false;
    bool arrives = false; // Leads straight to the goal. `f` is the cost of that.
};
struct Scratch {
    std::vector<Node> nodes;
    std::vector<std::pair<float, std::uint32_t>> heap;
    struct Best { // The shortest known path to a place.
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
constexpr std::uint32_t turns = 1u << 31, split = 1u << 30; // `split`: a known distance is not valid on all sides of the vertex.
constexpr std::uint32_t jumped = 1u << 31;
constexpr std::uint32_t perLeap = 7; // Sampled points per jump: the best one for a straight path, and others at fixed distances.
constexpr float same = 1e-3f; // Metres. Ends within this distance of a corner are the corner.
bool near(glm::vec2 a, glm::vec2 b) { return dot(a - b, a - b) < same * same; }
// Intervals below this width are dropped. It is well below `same`, so that the adjacent interval includes the corner.
bool thin(glm::vec2 a, glm::vec2 b) { return dot(a - b, a - b) < same * same / 16; }

// The shortest path from a root through an edge to a point behind it. `bend` is the end of the edge that it goes around.
float through(const Node& n, glm::vec2 goal, const glm::vec2** bend = nullptr) {
    if (n.from == nobody)
        return length(goal - n.root);
    const auto edge = n.left - n.right;
    if (cross(edge, goal - n.right) > 0) { // On the side of the root: as far as its mirror image in the edge.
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

// With `many` it spreads from the common goal, against the direction of the links, and keeps the best path for each start.
// A start is done when no remaining node can be shorter.
template <bool many> bool World::spread(Search& one, Crowded* all_, unsigned mostSearched) const {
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
    // Order of the keys: vertices, then sampled points on every side for changes of price, then links.
    const auto home = space(many ? from.polygon : to.polygon); // The space of the goal.
    float cheapest = never, dearest = 0;
    const auto goalBlind = many ? 0 : poly(to.polygon).blind, startBlind = poly(from.polygon).blind;
    const auto& over = many ? arrivals : ends;
    std::array<float, 2 * crouch> prices{}; // Of every kind that exists, with a minimum above 0.
    for (std::size_t kind = 0; kind < prices.size(); ++kind)
        if (used >> kind & 1)
            if (prices[kind] = std::max(priceOf(kind, who), 1e-3f); prices[kind] < never)
                cheapest = std::min(cheapest, prices[kind]), dearest = std::max(dearest, prices[kind]);
    const std::uint32_t perSide = cheapest == dearest ? 0 : 7;
    const auto firstSide = std::uint32_t(corners.size()), firstLink = firstSide + sideRanges.end * perSide, firstLeap = firstLink + std::uint32_t(over.size());
    // The path can also bend at corners of ground of another kind and of closed doors.
    bool plain = cheapest == dearest;
    for (std::size_t kind = 0; kind < prices.size(); ++kind)
        plain = plain && !(used >> kind & 1 && !(prices[kind] < never));
    for (auto at = marks.begin(); plain && at != marks.end() && at->first <= 0xffff; ++at)
        plain = doorOpen(at->first, who);
    struct Quick { // Links that are faster than walking the same distance.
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
        for (const auto& end : over) {
            if (end.body != who.body)
                continue;
            const auto& link = links.at(end.link);
            const auto& on = anchorOf(end);
            const auto a = from2(end.back ? Place{on.end, on.endIn} : Place{on.start, on.startIn}), b = from2(end.back ? Place{on.start, on.startIn} : Place{on.end, on.endIn});
            const float cost = (link.set.wait + link.set.seconds) * who.speed;
            if (link.open && who.links >> link.set.kind & 1 && cost < length(b - a) * cheapest)
                v.quick.push_back({a, cost + length(v.goal - b) * cheapest});
        }
        return v;
    };
    const auto goal = many ? glm::vec2(0) : view(home).goal;
    const auto estimate = [&](Node& n) {
        if constexpr (many) { // Distance to the visible interval, or to the bounds of all starts.
            const auto edge = n.left - n.right;
            const float t = n.from == nobody ? 0 : std::clamp(dot(n.root - n.right, edge) / std::max(dot(edge, edge), 1e-12f), 0.f, 1.f);
            const float near_ = n.from == nobody ? 0 : length(n.right + edge * t - n.root);
            const auto off = glm::max(glm::max(all_->low - n.root, n.root - all_->high), glm::vec2(0));
            n.f = n.g + std::max(near_, all_->boxed ? length(off) : 0) * cheapest;
        } else {
            const auto& from_ = view(one.spaces.empty() ? 0 : space(n.polygon));
            float h = through(n, from_.goal) * cheapest;
            for (const auto& q : from_.quick)
                h = std::min(h, through(n, q.from) * cheapest + q.rest);
            n.f = n.g + h;
        }
    };
    const auto push = [&](std::uint32_t node) {
        s.heap.emplace_back(-s.nodes[node].f, ~node); // Smallest `f` first, and the older of equal ones.
        std::ranges::push_heap(s.heap);
    };
    // Tolerance for the rounding errors of long sums.
    const auto slack = [](float g) { return 1e-4f + g * 2e-6f; };
    std::uint32_t last = nobody; // The node that has arrived.
    if (!s.started) {
        s.clear(firstLeap + leaps.size() * perLeap);
        Node start;
        start.root = flat(from.at), start.polygon = from.polygon, start.key = 0;
        s.best(0) = 0;
        estimate(start);
        s.nodes.push_back(start), push(0);
    }
    const auto most = mostNodes ? mostNodes : 4096 + 64 * slots.size() * 8; // Bounds the memory of one search.
    const auto enough = std::uint64_t(out.searched) + mostSearched;
    // Marks the starts whose path can no longer be improved.
    const auto settle = [&](float least) {
        auto& met = all_->met;
        while (!met.empty() && -met.front().first <= least) {
            const auto start = ~met.front().second;
            std::ranges::pop_heap(met), met.pop_back();
            if (auto& its = all_->starts[start]; !std::exchange(its.found, true))
                --all_->left, all_->finished.push_back(start);
        }
    };
    while (!s.heap.empty() && last == nobody && s.nodes.size() < most) {
        if constexpr (many) {
            settle(-s.heap.front().first);
            if (!all_->left)
                break;
        }
        if (out.searched >= enough)
            return false;
        auto index = ~s.heap.front().second;
        std::ranges::pop_heap(s.heap), s.heap.pop_back();
        while (s.nodes.size() < most) { // A single successor is expanded without the heap.
            // More than one polygon can add, so that the reference `n` stays valid.
            if (const auto room = 1024 + ends.size() + (slotOf(s.nodes[index].polygon).outs.size() + slotOf(s.nodes[index].polygon).ins.size()) * perLeap + poly(s.nodes[index].polygon).count * std::size_t(3 * (perSide + 1)); s.nodes.capacity() - s.nodes.size() < room)
                s.nodes.reserve(s.nodes.capacity() * 2 + room);
            const auto& n = s.nodes[index];
            if (!(n.key & split) && n.g > s.best(n.key) + slack(n.g))
                break;
            const auto& row = rows[n.polygon >> 12];
            const auto& p = row.polys[n.polygon & 0xfff];
            const float price = prices[p.kind];
            const auto begin = std::uint32_t(s.nodes.size());
            if constexpr (many) {
                if (const auto bit = n.polygon * 2654435761u >> 20; all_->near[bit >> 6] >> (bit & 63) & 1)
                    for (auto at = std::ranges::lower_bound(all_->starts, n.polygon, {}, [](const Crowded::Start& start) { return start.from.polygon; }); at != all_->starts.end() && at->from.polygon == n.polygon; ++at)
                        if (const float whole = n.g + through(n, flat(at->from.at)) * price; !at->found && whole < at->cost) {
                            at->cost = whole, at->node = index;
                            all_->met.emplace_back(-whole, ~std::uint32_t(at - all_->starts.begin())), std::ranges::push_heap(all_->met);
                        }
            } else if (n.polygon == to.polygon) {
                const float whole = n.g + through(n, goal) * price;
                if (n.arrives || whole <= n.f + slack(whole)) {
                    last = index;
                    break;
                }
                // Straight on over expensive ground. To leave it, or to take a link from here, can still be cheaper.
                auto m = n;
                m.arrives = true, m.f = whole;
                s.nodes.push_back(m);
            }
            const std::span all(row.sides + p.first, p.count);
            const auto keyOf = [&](const Side& side) { return side.vertex | (side.split ? split : 0) | (side.corner == 1 || (side.corner && !plain) ? turns : 0); };
            // Adds a node for the polygon behind a side, with the interval from `right` to `left` as seen from a root.
            const auto enter = [&](std::size_t side, glm::vec2 right, std::uint32_t rightKey, glm::vec2 left, std::uint32_t leftKey, glm::vec2 root, std::uint32_t key, float g, float turn) {
                const auto target = all[side].to;
                if (target == nobody || thin(left, right))
                    return;
                const auto& q = rows[target >> 12].polys[target & 0xfff];
                if (!allows(q, who))
                    return;
                if (q.blind && q.blind != startBlind && (many ? !std::ranges::binary_search(all_->blinds, q.blind) : q.blind != goalBlind))
                    return;
                Node m;
                m.in = turn != 0 ? root - n.root : n.in, m.turn = turn != 0 ? turn : n.turn;
                // A shortest path bends by less than 180 degrees.
                const auto ahead = [&](glm::vec2 end) { const float off = m.turn * cross(m.in, end - root); return off > 0 || (off > -1e-3f && dot(m.in, end - root) > 0); };
                if (m.turn != 0 && !ahead(left) && !ahead(right))
                    return;
                // Dropped if a known path is shorter, to the corner or along this side from one of its ends.
                const auto margin = slack(g);
                if (key != n.key && !(key & split)) {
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
                if (rightKey && !a.split)
                    bestRight = std::min(bestRight, toRight);
                if (leftKey && !b.split)
                    bestLeft = std::min(bestLeft, toLeft);
                if (near(left, root) || near(right, root)) // Around the root, but never in a circle.
                    for (auto i = index; i != nobody && s.nodes[i].key == key; i = s.nodes[i].parent)
                        if (s.nodes[i].polygon == target)
                            return;
                m.polygon = target, m.from = n.polygon, m.parent = index;
                const float beyond = prices[q.kind];
                if (beyond == price) {
                    m.root = root, m.key = key, m.g = g, m.right = right, m.left = left, m.rightKey = rightKey, m.leftKey = leftKey;
                    estimate(m);
                    s.nodes.push_back(m);
                    return;
                }
                // Where the price changes a path can bend anywhere on the side. It is sampled at the best point for
                // a straight path to the goal, and at fixed distances.
                const auto keys = firstSide + (slotOf(n.polygon).firstSide + p.first + std::uint32_t(side)) * perSide;
                const auto parts = std::min(std::uint32_t(a.length / 1.5f) + 1, perSide - 2);
                const auto fixed = [&](std::uint32_t i) { return a.at + (b.at - a.at) * (float(i) / float(parts)); };
                m.bend = root, m.bent = !(root == n.root), m.in = glm::vec2(0), m.turn = 0;
                m.right = a.at, m.left = b.at, m.rightKey = keyOf(a), m.leftKey = keyOf(b);
                const auto across = [&](std::uint32_t place, glm::vec2 x) {
                    m.root = x, m.g = g + length(x - root) * price, m.key = keys + place;
                    for (std::uint32_t i = 0; i <= parts; ++i) // Skipped if walking along the side from another sample is as short.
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
                const auto cost = [&](float t) { const auto x = right + along * t; return length(x - root) * price + (many ? 0 : length(goal - x) * beyond); };
                for (int i = 0; i < 16; ++i) {
                    const float u = low + (high - low) * .382f, v = low + (high - low) * .618f;
                    (cost(u) <= cost(v) ? high : low) = cost(u) <= cost(v) ? v : u;
                }
                across(perSide - 1, right + along * ((low + high) * .5f));
                for (std::uint32_t i = 0; i <= parts; ++i)
                    if (const float t = on(fixed(i)); t > -1e-4f && t < 1 + 1e-4f)
                        across(i, fixed(i));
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
                    entry = (entry + 1) % count, --steps; // Collinear edges.
                // From an end of the edge itself, or a rounding error beside it, that end hides nothing.
                const bool atRight = near(n.right, n.root), atLeft = near(n.left, n.root);
                const auto right = atRight ? glm::vec2(0) : n.right - n.root, left = atLeft ? glm::vec2(0) : n.left - n.root;
                const float rightSize = length(right), leftSize = length(left);
                auto a = (entry + 1) % count;
                { // A shorter path can be known by now.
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
                    // If the path can bend at an end of the edge, it still can in here.
                    const auto same_ = [&](std::uint32_t key, std::uint32_t end) { return key == (end & ~turns) ? end : key; };
                    const auto ka = same_(keyOf(all[a]), n.rightKey), kb = same_(keyOf(all[b]), n.leftKey);
                    if (all[a].to != nobody && all[a].to != n.from) {
                        // The visible part: to the left of the right ray and to the right of the left one.
                        auto start = pa, end = pb;
                        auto startKey = ka, endKey = kb;
                        const bool hiddenRight = !atRight && aRight <= 0 && bRight <= 0, hiddenLeft = !atLeft && aLeft >= 0 && bLeft >= 0;
                        bool seen = !hiddenRight && !hiddenLeft, partRight = seen && aRight < 0, partLeft = seen && bLeft > 0;
                        if (partRight) {
                            start = pa + (pb - pa) * (aRight / (aRight - bRight)), startKey = 0;
                            if (near(start, pa))
                                start = pa, startKey = ka | turns, partRight = false; // The dropped part can be wide further on, so the path can bend here instead.
                            else if (thin(start, pb))
                                seen = false;
                        }
                        if (partLeft) {
                            end = pa + (pb - pa) * (aLeft / (aLeft - bLeft)), endKey = 0;
                            if (near(end, pb))
                                end = pb, endKey = kb | turns, partLeft = false;
                            else if (thin(end, pa))
                                seen = false;
                        }
                        if (n.rightKey & turns && (hiddenRight || partRight))
                            enter(a, pa, ka, partRight && seen ? start : pb, partRight && seen ? startKey : kb, n.right, n.rightKey & ~turns, n.g + rightSize * price, -1);
                        if (seen)
                            enter(a, start, startKey, end, endKey, n.root, n.key, n.g, 0);
                        // A wall blocks the view, with an opening behind its end. The path bends there, and not at
                        // the end of the edge.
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
                for (auto end = std::ranges::lower_bound(over, n.polygon, {}, &End::polygon); end != over.end() && end->polygon == n.polygon; ++end) {
                    const auto& link = links.at(end->link);
                    const bool other = end->back != many; // From its end to its start.
                    const auto& on = anchorOf(*end);
                    const auto target = other ? on.from : on.to;
                    if (!link.open || !(who.links >> link.set.kind & 1) || !allows(poly(target), who))
                        continue;
                    const glm::vec2* bend = nullptr;
                    Node m;
                    m.g = n.g + through(n, flat(other ? on.end : on.start), &bend) * price + link.seconds() * who.speed;
                    m.root = flat(other ? on.start : on.end), m.polygon = target, m.parent = index;
                    m.link = end->link << 1 | std::uint32_t(end->back), m.key = firstLink + std::uint32_t(end - over.begin());
                    if (bend)
                        m.bend = *bend, m.bent = true;
                    auto& best = s.best(m.key);
                    if (m.g + 1e-5f >= best)
                        continue;
                    best = m.g;
                    estimate(m), s.nodes.push_back(m);
                }
            if (p.leaps && who.jumping < never) {
                const auto& slot = slotOf(n.polygon);
                const auto& all_leaps = many ? slot.ins : slot.outs;
                for (auto at = std::ranges::lower_bound(all_leaps, std::pair(n.polygon & 0xfff, 0u)); at != all_leaps.end() && at->first == (n.polygon & 0xfff); ++at) {
                    const auto& leap_ = leaps[at->second];
                    const auto target = many ? leap_.from : leap_.to;
                    if (!allows(poly(target), who))
                        continue;
                    const auto &here = many ? leap_.end : leap_.start, &there_ = many ? leap_.start : leap_.end;
                    const auto a = flat(here[0]), along_ = flat(here[1]) - a, c = flat(there_[0]), beyond = flat(there_[1]) - c;
                    const float size = dot(along_, along_), wide = std::sqrt(size);
                    const auto keys = firstLeap + at->second * perLeap;
                    const auto parts = size > 0 ? std::min(std::uint32_t(wide / 1.5f) + 1, perLeap - 2) : 0;
                    const auto go_ = [&](std::uint32_t place_, float t) {
                        const auto x = a + along_ * t, y = c + beyond * t;
                        const glm::vec2* bend = nullptr;
                        Node m; // Never less than walking the same distance, so that the heuristic stays admissible.
                        m.g = n.g + through(n, x, &bend) * price + std::max(leap_.seconds * who.jumping * who.speed, length(y - x) * cheapest * 1.0001f);
                        for (std::uint32_t i = 0; i <= parts; ++i)
                            if (m.g + 1e-5f >= s.best(keys + i) + std::abs(t - (parts ? float(i) / float(parts) : 0)) * wide * price)
                                return;
                        auto& best = s.best(keys + place_);
                        if (m.g + 1e-5f >= best)
                            return;
                        best = m.g;
                        m.root = y, m.off = x, m.polygon = target, m.parent = index, m.link = jumped | at->second, m.key = keys + place_;
                        if (bend)
                            m.bend = *bend, m.bent = true;
                        estimate(m), s.nodes.push_back(m);
                    };
                    if (size > 0) { // Straight from the root to the goal, as if both sides of the jump were one line.
                        float t = dot(n.root - a, along_) / size;
                        if (!many) {
                            const auto next = view(one.spaces.empty() ? 0 : space(target)).goal - c;
                            const float side_ = std::abs(cross(along_, n.root - a)), other = std::abs(cross(along_, next)), sum = side_ + other;
                            t += (dot(next, along_) / size - t) * (sum > 0 ? side_ / sum : 0);
                        }
                        go_(perLeap - 1, std::clamp(t, 0.f, 1.f));
                    }
                    for (std::uint32_t i = 0; i <= parts; ++i)
                        go_(i, parts ? float(i) / float(parts) : 0);
                }
            }
            const auto added = std::uint32_t(s.nodes.size()) - begin;
            if (added == 1 && (many ? s.heap.empty() || s.nodes[begin].f <= -s.heap.front().first : s.nodes[begin].polygon != to.polygon)) { // A node that arrives has to be the best of all.
                index = begin;
                continue;
            }
            for (std::uint32_t i = 0; i < added; ++i)
                push(begin + i);
            break;
        }
    }

    if constexpr (many) {
        settle(1e30f);
    } else {
        if (last == nobody)
            out.is = Is::none;
        else
            trace(one, last, to, true, out), out.is = one.whole ? Is::complete : one.far ? Is::notLoaded : Is::ends;
        const bool full = last == nobody && s.nodes.size() >= most;
        const std::scoped_lock hold(scratchLock);
        if (full && stopped.empty()) {
            const auto text = [&](const Found& end) {
                const auto p = seenFrom(0, {end.at, space(end.polygon)});
                return number(double(p.x)) + ", " + number(double(p.y)) + ", " + number(double(p.z));
            };
            stopped = "The search from " + text(from) + " to " + text(to) + " ended at its limit of " + std::to_string(most) + " nodes without a path. Search to a nearer goal first";
        }
        scratches.push_back(std::move(one.scratch));
    }
    return true;
}

// The corners from the last node back to the first one. `back`: that is from the goal to the start, so they are turned around.
void World::trace(const Search& one, std::uint32_t last, const Found& to, bool back, Path& out) const {
    const auto& s = *one.scratch;
    const auto& who = one.request.who;
    const auto place = [&](glm::vec2 at, std::uint32_t polygon) { return glm::vec3(at.x, height(polygon, at), at.y); };
    auto target = to.at;
    const auto push = [&](glm::vec3 at, Link link, std::uint32_t in) { out.corners.push_back({at, link, handle(in), at, false, 0}); };
    std::vector<std::uint32_t> jumps;
    push(to.at, {}, space(to.polygon));
    const auto walked = [&](glm::vec3 at) { out.length += length(target - at), target = at; };
    const auto corner = [&](glm::vec3 at, std::uint32_t in) {
        walked(at);
        if (near(flat(out.corners.back().at), flat(at)) && !out.corners.back().leaves())
            out.corners.back().at = out.corners.back().local = at;
        else
            push(at, {}, in);
    };
    {
        const glm::vec2* bend = nullptr;
        const auto& n = s.nodes[last];
        through(n, flat(to.at), &bend);
        if (bend)
            corner(place(*bend, n.polygon), space(n.polygon));
    }
    for (auto index = last; index != nobody; index = s.nodes[index].parent) {
        const auto& n = s.nodes[index];
        out.polygons.push_back(n.polygon);
        const auto* parent = n.parent == nobody ? nullptr : &s.nodes[n.parent];
        if (!parent) {
            walked(one.from.at);
            push(one.from.at, {}, space(one.from.polygon));
            break;
        }
        if (n.from == nobody && n.link & jumped) {
            const auto number_ = n.link & ~jumped;
            const auto& leap_ = leaps[number_];
            corner(place(n.root, n.polygon), space(n.polygon));
            target = place(n.off, parent->polygon);
            push(target, {}, space(parent->polygon));
            auto& from = out.corners[out.corners.size() - (back ? 1 : 2)];
            from.jumps = true, from.top = leap_.top, jumps.push_back(number_);
        } else if (n.from == nobody) { // Over a link.
            const auto& link = links.at(n.link >> 1);
            const auto& on = link.of(who.body);
            const bool atStart = bool(n.link & 1) == back; // The end of it that is in this polygon.
            corner(atStart ? on.start : on.end, atStart ? on.startIn : on.endIn);
            target = atStart ? on.end : on.start;
            if (!back)
                out.corners.back().link = {n.link >> 1, id};
            push(target, back ? Link{n.link >> 1, id} : Link{}, atStart ? on.endIn : on.startIn);
            out.seconds += link.seconds();
        } else { // Through the edge, at the height that it has there.
            const auto all = sides(n.from);
            std::size_t side = 0;
            while (side < all.size() && all[side].to != n.polygon)
                ++side;
            const auto &a = all[side], &b = all[(side + 1) % all.size()];
            const auto edge = b.at - a.at, way_ = n.root - flat(target);
            const float slope = cross(edge, way_), at = std::abs(slope) > 1e-9f ? std::clamp(cross(flat(target) - a.at, way_) / slope, 0.f, 1.f) : 0;
            const auto x = a.at + edge * at;
            if (std::abs(slope) > 1e-9f)
                walked({x.x, a.y + (b.y - a.y) * at, x.y});
            if (!(n.root == parent->root))
                corner(place(n.root, n.from), space(n.from));
        }
        if (n.bent)
            corner(place(n.bend, parent->polygon), space(parent->polygon));
    }
    if (back)
        std::ranges::reverse(out.corners), std::ranges::reverse(out.polygons), std::ranges::reverse(jumps);
    for (std::size_t i = 0, next = 0; next < jumps.size(); ++i)
        if (out.corners[i].jumps)
            tighten(out, i, leaps[jumps[next++]], who), out.seconds += secondsOf(out.corners[i].at, out.corners[i + 1].at, out.corners[i].top);
    out.seconds += out.length / std::max(who.speed, 1e-3f);
}
// Refines the sampled point of a jump to the best one for the straight paths before and after it.
void World::tighten(Path& out, std::size_t i, const Leap& leap_, const Who& who) const {
    auto& all = out.corners;
    const auto a = flat(leap_.start[0]), along_ = flat(leap_.start[1]) - a, b = flat(leap_.end[0]), beyond = flat(leap_.end[1]) - b;
    if (!i || all[i - 1].leaves() || all[i + 1].leaves() || !(dot(along_, along_) > 0))
        return;
    const auto before = flat(all[i - 1].at), after = i + 2 < all.size() ? flat(all[i + 2].at) : flat(all[i + 1].at);
    const auto cost = [&](float t) { return length(a + along_ * t - before) + length(after - b - beyond * t); };
    float low = 0, high = 1;
    for (int k = 0; k < 24; ++k) {
        const float u = low + (high - low) * .382f, v = low + (high - low) * .618f;
        (cost(u) <= cost(v) ? high : low) = cost(u) <= cost(v) ? v : u;
    }
    const float now = std::clamp(dot(flat(all[i].at) - a, along_) / dot(along_, along_), 0.f, 1.f), old = length(flat(all[i].at) - before) + length(after - flat(all[i + 1].at));
    std::vector<std::uint32_t> through_;
    const auto free = [&](std::uint32_t polygon, glm::vec2 from, glm::vec2 to) {
        const auto first = polygon;
        return !walk(polygon, from, to, who, &through_).wall && std::ranges::all_of(through_, [&](std::uint32_t p) { return priceOf(poly(p).kind, who) == priceOf(poly(first).kind, who); });
    };
    for (const float part : {1.f, .5f, .25f}) {
        const float t = now + ((low + high) * .5f - now) * part;
        const auto x = a + along_ * t, y = b + beyond * t;
        if (cost(t) > old - 1e-3f)
            return;
        through_.assign({leap_.from, leap_.to});
        if (!free(leap_.from, x, before) || !free(leap_.to, y, after))
            continue;
        out.length += cost(t) - old, out.polygons.insert(out.polygons.end(), through_.begin(), through_.end());
        all[i].at = all[i].local = {x.x, height(leap_.from, x), x.y};
        if (i + 2 < all.size())
            all[i + 1].at = all[i + 1].local = {y.x, height(leap_.to, y), y.y};
        else // It ends beside the place where it lands.
            all.insert(all.begin() + std::ptrdiff_t(i) + 1, {{y.x, height(leap_.to, y), y.y}, {}, all[i].on, {y.x, height(leap_.to, y), y.y}, false, 0});
        return;
    }
}
// The jump from one place to the other, or null if it no longer exists.
const Leap* World::leapAt(const Place& from, const Place& to, std::uint32_t body_) const {
    if (from.space != to.space)
        return nullptr;
    const auto off = [&](const std::array<glm::vec3, 2>& line, std::uint32_t polygon, glm::vec3 at) { // The ground is not as straight as the line.
        const auto a = flat(line[0]), way_ = flat(line[1]) - a, p = flat(at);
        const float size = dot(way_, way_);
        return std::max(length(a + way_ * (size > 0 ? std::clamp(dot(p - a, way_) / size, 0.f, 1.f) : 0) - p), std::abs(height(polygon, clamp(polygon, p)) - at.y));
    };
    const Leap* best = nullptr;
    float least = body(body_).step;
    for (const auto index : slotsAround(flat(from.at), .1f, from.space, body_))
        for (const auto& [polygon, number_] : slots[index].outs)
            if (const auto& leap_ = leaps[number_]; leap_.from != nobody && leap_.to != nobody) {
                const float away = off(leap_.start, leap_.from, from.at) + off(leap_.end, leap_.to, to.at);
                if (away < least)
                    best = &leap_, least = away;
            }
    return best;
}
} // namespace raysynapse::navigation::detail

namespace raysynapse::navigation {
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
        if ((!from.space || from.space == nobody) && missing(from.at, reach.side, who.body))
            one.out.is = Is::notLoaded, one.out.missing = from.at, one.out.rest = to.space && to.space != nobody ? 0 : length(to.at - from.at);
        return;
    }
    one.to = nearest(to, reach, who);
    one.whole = one.to.polygon != nobody && way(one.from.polygon, one.to.polygon, who) == Way::yes;
    if (!one.whole && !(one.far = beyond(one))) { // To the nearest point that can be reached, without a search that would fail.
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
// Requests with goals close together share one search. It starts at the goal and spreads until it has reached all starts.
bool World::gather() {
    if (crowded || requests.size() < 16 || alone)
        return false;
    const auto& first = requests.front();
    const auto fits = [&](const Request& a) { // A short path is as fast alone.
        if (a.to.space != first.to.space || !(a.who == first.who))
            return false;
        const float off = length(a.to.at - first.to.at);
        return off < .01f || (off < 8 && std::abs(a.to.at.y - first.to.at.y) < 1 && off * 8 < length(a.from.at - first.to.at));
    };
    // A shared search covers a circle around all starts, and a separate one only a narrow part of it. In towns and
    // houses a shared one takes about as long as 150 separate ones. They are shared when the estimate for that is lower.
    double wide = 0, sum = 0;
    std::size_t count = 0;
    glm::vec3 middle(0);
    for (const auto& a : requests)
        if (fits(a)) {
            middle += a.to.at;
            const auto away = double(length(flat(a.from.at) - flat(first.to.at)));
            wide = std::max(wide, away), sum += away * away, ++count;
        }
    if (count < 16 || sum * .015 < wide * wide) {
        alone = unsigned(requests.size() / 8);
        return false;
    }
    auto& all = crowded.emplace();
    all.one.request = first, middle /= float(count);
    for (const auto& a : requests)
        if (fits(a)) {
            all.starts.emplace_back().request = a;
            if (length(a.to.at - middle) < length(all.one.request.to.at - middle)) // The goal nearest to the middle becomes the common one.
                all.one.request.to = a.to;
        }
    std::erase_if(requests, [&](const Request& a) { return std::ranges::binary_search(all.starts, a.number, {}, [](const Crowded::Start& start) { return start.request.number; }); });
    begin(all), searched += unsigned(all.starts.size()) * 4;
    return true;
}
void World::begin(Crowded& all) {
    auto& one = all.one;
    const auto& who = one.request.who;
    const auto far = [&](const Request& a) { return length(a.to.at - one.request.to.at) >= .01f; };
    std::erase_if(all.starts, [](const Crowded::Start& start) { return start.done; });
    one.out = {}, one.out.version = changes, one.spaces.clear(), one.from = {};
    if (spaces.size() > 1)
        one.spaces = spaces;
    if (one.scratch)
        one.scratch->started = false;
    const auto goal = nearest(one.request.to, one.request.reach, who);
    std::map<std::uint32_t, bool> known; // By piece.
    const auto fits = [&](std::uint32_t from, const auto& test) {
        if (from == nobody)
            return false;
        const auto [its, fresh] = known.try_emplace(poly(from).piece);
        if (fresh)
            its->second = test(from);
        return its->second;
    };
    std::size_t can = 0;
    for (auto& start : all.starts) {
        start.cost = 1e30f, start.node = nobody, start.to = {}, start.found = false;
        start.from = nearest(start.request.from, start.request.reach, who);
        start.done = goal.polygon == nobody || !fits(start.from.polygon, [&](std::uint32_t from) { return way(from, goal.polygon, who) == Way::yes; });
        can += !start.done;
    }
    all.whole = can * 2 >= all.starts.size() || overviewOf(who.body) || !unloaded.empty();
    if (all.whole)
        one.from = goal;
    else if (const auto mark = std::ranges::find_if(all.starts, [](const Crowded::Start& start) { return start.done && start.from.polygon != nobody; }); mark != all.starts.end()) {
        // Most starts cannot reach the goal. Those connected with the first of them share the nearest point that it can reach.
        std::vector<bool> places_;
        (void)way(mark->from.polygon, mark->from.polygon, who, &places_);
        one.from = nearestOf(one.request.to, places_), known.clear();
        for (auto& start : all.starts)
            start.done = far(start.request) || !fits(start.from.polygon, [&](std::uint32_t from) { return way(from, mark->from.polygon, who) == Way::yes && way(mark->from.polygon, from, who) == Way::yes; });
    }
    unsigned others = 0;
    for (auto& start : all.starts) {
        if (!start.done && all.whole && far(start.request)) {
            start.to = nearest(start.request.to, start.request.reach, who);
            start.done = start.to.polygon == nobody || way(goal.polygon, start.to.polygon, who) != Way::yes;
        }
        if (start.done)
            again(start.request), ++others;
    }
    // The others are answered by separate searches, in their turn.
    std::erase_if(all.starts, [](const Crowded::Start& start) { return start.done; });
    alone = std::max(alone, others);
    detail::sort(all.starts, [](const Crowded::Start& a, const Crowded::Start& b) { return a.from.polygon != b.from.polygon ? a.from.polygon < b.from.polygon : a.request.number < b.request.number; });
    all.met.clear(), all.finished.clear(), all.blinds.clear(), all.near = {}, all.left = all.starts.size();
    all.low = glm::vec2(1e30f), all.high = glm::vec2(-1e30f);
    for (const auto& start : all.starts) {
        const auto bit = start.from.polygon * 2654435761u >> 20;
        all.near[bit >> 6] |= std::uint64_t(1) << (bit & 63);
        all.low = glm::min(all.low, flat(start.from.at)), all.high = glm::max(all.high, flat(start.from.at));
        if (const auto blind = poly(start.from.polygon).blind)
            all.blinds.push_back(blind);
    }
    std::ranges::sort(all.blinds);
    all.boxed = one.spaces.empty() && std::ranges::none_of(links, [&](const auto& entry) { // A link that is faster than walking can lead there from outside the bounds.
        const auto& link = entry.second;
        const auto& on = link.of(who.body);
        return on.from != nobody && link.set.wait + link.set.seconds < length(flat(on.end) - flat(on.start)) / std::max(who.speed, 1e-3f);
    });
}
bool World::go(Crowded& all, unsigned most) {
    const auto start = searched;
    const auto left = [&](unsigned of) { return of - std::min(of, searched - start); };
    const auto give = [&](unsigned of) { // Answers the starts that are found, within a part of the work of a step.
        std::size_t count = 0;
        for (; count < all.finished.size() && left(of); ++count) {
            auto& one = all.starts[all.finished[count]];
            if (std::exchange(one.done, true)) // Nobody waits for it any more.
                continue;
            searched += 8;
            if (auto path = answer(all, one))
                searched += path->searched, path->searched += all.one.out.searched / unsigned(all.starts.size()), answers[one.request.number] = std::move(*path);
            else
                again(one.request), ++alone;
        }
        all.finished.erase(all.finished.begin(), all.finished.begin() + std::ptrdiff_t(count));
    };
    give(most / 2 + 1);
    const auto before = all.one.out.searched;
    const bool found = !all.left || (left(most) && spread<true>(all.one, &all, left(most) / 2 + 1));
    searched += (all.one.out.searched - before) * 2; // A polygon of a shared search counts twice, since it takes longer.
    give(most);
    if (!found || !all.finished.empty())
        return false;
    if (all.one.scratch) {
        const std::scoped_lock hold(scratchLock);
        scratches.push_back(std::move(all.one.scratch));
    }
    return true;
}
void World::again(Request request) { requests.insert(std::ranges::lower_bound(requests, request.number, {}, &Request::number), std::move(request)); }
std::optional<Path> World::answer(const Crowded& all, const Crowded::Start& start) const {
    Path out;
    out.version = all.one.out.version;
    if (start.node == nobody)
        return std::nullopt;
    trace(all.one, start.node, start.from, false, out);
    out.is = all.whole ? Is::complete : Is::ends;
    if (start.to.polygon == nobody)
        return out;
    // The last metres lead to its own place.
    const auto& who = start.request.who;
    const float speed = std::max(who.speed, 1e-3f), walked = out.length;
    auto& all_ = out.corners;
    std::vector<std::uint32_t> through;
    const auto sees = [&](const Found& from, glm::vec3 to) {
        auto polygon = from.polygon;
        through.assign(1, polygon);
        const auto hit = walk(polygon, flat(from.at), flat(to), who, &through);
        return !hit.wall && std::abs(hit.at.y - to.y) < .5f && std::ranges::all_of(through, [&](std::uint32_t p) { return priceOf(poly(p).kind, who) == priceOf(poly(from.polygon).kind, who); });
    };
    const auto ground = [&](std::size_t i) { return nearest(all_[i].at, {.side = .5f, .up = .5f, .down = .5f}, who, indexOf(all_[i].on.number)); };
    const auto leg = [&](std::size_t i) { return length(all_[i + 1].at - all_[i].at); };
    const auto in = space(start.to.polygon);
    std::size_t last = all_.size() - 1;
    float metres = 0;
    while (last && !all_[last - 1].leaves()) { // Straight from the last corners that see it.
        const auto from = ground(last - 1);
        if (from.polygon == nobody || space(from.polygon) != in || !sees(from, start.to.at))
            break;
        metres += leg(--last);
        out.polygons.insert(out.polygons.end(), through.begin(), through.end());
    }
    // The path still has to bend around the last of them, to the same side as before.
    const auto bends = [&] {
        if (!last || all_[last - 1].leaves() || !(all_[last - 1].on == all_[last].on))
            return true;
        const auto at = flat(all_[last].at), in_ = at - flat(all_[last - 1].at);
        return cross(in_, flat(all_[last + 1].at) - at) * cross(in_, flat(start.to.at) - at) >= 0;
    };
    if (last + 1 < all_.size() && bends()) {
        all_.resize(last + 1), all_.push_back({start.to.at, {}, handle(in), start.to.at});
        out.length += leg(last) - metres, out.seconds += (out.length - walked) / speed;
        return out;
    }
    // From a point on the way that is a few times as far from the goal as its own place.
    const float off = length(start.request.to.at - all.one.request.to.at), before = std::max(4.f, 6 * off);
    while (last && !all_[last - 1].leaves() && metres < before)
        metres += leg(--last);
    Search end;
    end.request = {0, {}, {}, who, start.request.reach}, end.out.version = out.version, end.to = start.to, end.whole = true;
    if (spaces.size() > 1)
        end.spaces = spaces;
    end.from = ground(last);
    if (end.from.polygon == nobody || way(end.from.polygon, end.to.polygon, who) != Way::yes)
        return std::nullopt;
    const auto corner = end.from;
    const bool further = metres > before; // Not from the corner, but from further on.
    if (further) {
        const auto next = flat(all_[last + 1].at), at = flat(corner.at);
        end.from.at = walk(end.from.polygon, at, at + (next - at) * ((metres - before) / std::max(leg(last), 1e-6f)), who).at;
    }
    (void)search(end, ~0u);
    if (end.out.is != Is::complete)
        return std::nullopt;
    const auto on = all_[last].on;
    auto& rest = end.out;
    all_.resize(last + 1);
    out.length += rest.length - metres, out.polygons.insert(out.polygons.end(), rest.polygons.begin(), rest.polygons.end());
    if (further) {
        const auto to = rest.corners[1].at;
        const float bent = length(end.from.at - corner.at);
        out.length += bent;
        if (!rest.corners[0].leaves() && rest.corners[1].on == on && sees(corner, to)) // Then without that point.
            out.length += length(to - corner.at) - bent - length(to - end.from.at), out.polygons.insert(out.polygons.end(), through.begin(), through.end());
        else
            all_.push_back(rest.corners[0]);
    } else
        all_.back().link = rest.corners[0].link, all_.back().jumps = rest.corners[0].jumps, all_.back().top = rest.corners[0].top;
    all_.insert(all_.end(), rest.corners.begin() + 1, rest.corners.end());
    if (out.length > walked + off * 1.1f + .1f) // It leads around something, so a separate search can find a better path.
        return std::nullopt;
    out.seconds += (out.length - walked - rest.length) / speed + rest.seconds, out.searched += rest.searched;
    return out;
}
// Every request gets a part of the step. One that needs more goes on in the next steps, beside the others.
void World::serve() {
    searched = 0;
    const auto all = std::max(settings.searched, 1u), least = std::max(all / 4, 1u);
    const auto work = [&](const Search& one) { return one.whole ? 8 : 8 + unsigned(slots.size() / 16); }; // Estimated cost of begin(), in polygons. To find the nearest point that can be reached it visits all slots.
    const auto run = [&](Search& one, unsigned most) {
        const auto before = one.out.searched;
        const bool done = one.to.polygon == nobody || search(one, most);
        searched += one.out.searched - before;
        if (done)
            answers[one.request.number] = std::move(one.out);
        return done;
    };
    const auto go = [&](unsigned most) { // Continues the long search.
        if (!running && !longer.empty()) {
            running.emplace().request = std::move(longer.front()), longer.pop_front();
            begin(*running), searched += work(*running);
        }
        if (!running)
            return;
        if (running->out.version != changes) // Restarts with more work in each step, so that it finishes while the map keeps changing.
            begin(*running), ++running->again;
        if (run(*running, most << std::min(running->again, 8u)))
            running.reset();
    };
    const auto spreadOut = [&](unsigned most) { // Continues the shared search.
        if (crowded->one.out.version != changes)
            begin(*crowded), ++crowded->again;
        if (this->go(*crowded, most << std::min(crowded->again, 8u)))
            crowded.reset();
    };
    if (crowded || gather())
        spreadOut(all / 2);
    go(requests.empty() && !crowded ? all : all / 2);
    while (!requests.empty() && searched < all) {
        if (gather()) {
            spreadOut(all > searched ? all - searched : least);
            continue;
        }
        alone -= alone > 0;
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
    if (crowded && searched < all)
        spreadOut(all - searched);
}
bool World::fresh(const Path& path, const Who& who) const {
    for (const auto polygon : path.polygons)
        if (!there(polygon) || slotOf(polygon).version > path.version || !allows(poly(polygon), who))
            return false;
    return std::ranges::all_of(path.corners, [&](const Corner& corner) {
        const auto at = links.find(corner.link.number);
        if (corner.jumps) {
            const auto& next = *(&corner + 1);
            const auto in = indexOf(corner.on.number);
            return who.jumping < never && in != nobody && leapAt({corner.local, in}, {next.local, in}, who.body);
        }
        return !corner.link || (at != links.end() && at->second.open && at->second.of(who.body).from != nobody);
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
    checked(*world, who);
    auto out = world->path({from, nobody}, {to, nobody}, who, reach);
    world->show(out);
    return out;
}
Ticket Map::find(glm::vec3 from, glm::vec3 to, const Who& who, const Reach& reach) {
    checked(*world, who);
    return {world->ask({from, nobody}, {to, nobody}, who, reach), world->id};
}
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
    if (world->crowded)
        for (auto& start : world->crowded->starts)
            if (its(start.request) && !std::exchange(start.done, true) && !std::exchange(start.found, true))
                --world->crowded->left;
}
bool Map::fresh(const Path& path, const Who& who) const { return world->fresh(path, who); }
} // namespace raysynapse::navigation
