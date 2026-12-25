// What hangs together: where links begin, which ground is one island and which is a dead end. A change of a few tiles
// looks only at what is near to them, so that it costs as much in a large world as in a small one.
#include "map.hpp"

namespace engine::navigation::detail {
void World::anchor(const std::vector<Key>& placed, std::vector<std::uint32_t>& again, std::vector<std::uint32_t>& tied) {
    if (links.empty() && ends.empty() && joints.empty())
        return;
    const auto changed = [&](glm::vec3 at, float side, std::uint32_t in, std::uint32_t body_) {
        for (int z = tileAt(double(at.z) - double(side)); z <= tileAt(double(at.z) + double(side)); ++z)
            for (int x = tileAt(double(at.x) - double(side)); x <= tileAt(double(at.x) + double(side)); ++x)
                if (std::ranges::binary_search(placed, keyOf(x, z, in, body_)))
                    return true;
        return false;
    };
    const auto flag = [&](bool on) { // Also where a link of one direction ends, since a way leads on from there.
        for (const auto& [number_, link] : links)
            for (const auto& one : link.anchors)
                for (const auto polygon : {one.from, one.to})
                    if (there(polygon))
                        slots[polygon >> 12].polys[polygon & 0xfff].links = on;
    };
    for (const auto polygon : again) // Of links that are gone.
        if (there(polygon))
            slots[polygon >> 12].polys[polygon & 0xfff].links = false;
    flag(false);
    bool any = newLinks;
    for (auto& [number_, link] : links) {
        const auto fromIn = indexOf(link.set.fromOn.number), toIn = indexOf(link.set.toOn.number);
        const bool fresh_ = std::exchange(link.fresh, false);
        bool looked = false, waits = false;
        const Anchor* half = nullptr; // Of the first body for which an end has no ground.
        link.anchors.resize(recipes.size());
        for (std::uint32_t one = 0; one < recipes.size(); ++one) {
            // Its ground can be on another tile than its end, but no further away than its reach.
            if (!fresh_ && !changed(link.set.from, link.set.reach, fromIn, one) && !changed(link.set.to, link.set.reach, toIn, one))
                continue;
            any = looked = true;
            auto& on = link.anchors[one];
            const auto touch = [&] {
                if (on.from != nobody)
                    for (const auto polygon : {on.from, on.to})
                        again.push_back(polygon), tied.push_back(polygon);
            };
            touch();
            for (auto* all : {&ends, &arrivals})
                std::erase_if(*all, [&](const End& end) { return end.link == number_ && end.body == one; });
            Who anybody;
            anybody.body = std::uint8_t(one);
            const float up = body(one).step + link.set.reach;
            const Reach reach{.side = link.set.reach, .up = up, .down = up};
            const auto a = nearest(link.set.from, reach, anybody, fromIn), b = nearest(link.set.to, reach, anybody, toIn);
            on = {a.polygon, b.polygon, a.at, b.at, fromIn, toIn};
            if (a.polygon == nobody || b.polygon == nobody) {
                waits |= (!fromIn && missing(link.set.from, link.set.reach, one)) || (!toIn && missing(link.set.to, link.set.reach, one)); // It comes back with its ground.
                if (!half)
                    half = &on;
                continue;
            }
            touch();
            ends.push_back({a.polygon, number_, one, false}), arrivals.push_back({b.polygon, number_, one, false});
            if (link.set.both)
                ends.push_back({b.polygon, number_, one, true}), arrivals.push_back({a.polygon, number_, one, true});
        }
        if (looked && !waits && half && std::ranges::none_of(link.anchors, [](const Anchor& on) { return on.from != nobody && on.to != nobody; })) {
            const bool starts = half->from == nobody;
            const auto p = starts ? link.set.from : link.set.to;
            problem("Link " + std::to_string(number_) + (starts ? " starts" : " ends") + " at " + number(double(p.x)) + ", " + number(double(p.y)) + ", " + number(double(p.z)) + ", where no ground is within " + number(double(link.set.reach)) + " m. Nobody can use it");
        }
        for (auto& on : link.anchors)
            if (on.from == nobody || on.to == nobody)
                on.from = on.to = nobody;
    }
    if (any) {
        for (auto* all : {&ends, &arrivals})
            detail::sort(*all, [](const End& a, const End& b) { return a.polygon != b.polygon ? a.polygon < b.polygon : a.link < b.link; });
        joints.clear();
        for (const auto& [number_, link] : links)
            for (const auto& on : link.anchors)
                if (on.from != nobody)
                    joints.emplace_back(poly(on.from).piece, poly(on.to).piece), joints.emplace_back(poly(on.to).piece, poly(on.from).piece);
        detail::sort(joints);
    }
    flag(true);
    for (const auto& [number_, link] : links)
        for (const auto& on : link.anchors)
            if (on.from != nobody)
                reopen(on.from, again), reopen(on.to, again);
}

// Pieces around a change that had one label before may be apart now, and others may have come together. Everybody who
// may be apart looks around in turns until they meet, or until one of them has seen all of its ground. So the work is
// that of the smaller part, or of the way around, and not that of the world.
void World::relabel(std::span<const std::uint32_t> seeds, bool linked) {
    const auto label = linked ? &Piece::island : &Piece::together;
    struct List {
        std::uint32_t first = nobody, last = nobody;
    };
    struct Group {
        std::uint32_t parent = 0;
        List seen, open;
        std::vector<std::uint32_t> labels; // That it had before.
    };
    std::vector<Group> groups;
    auto &of = groupOf, &after = nextOf; // The group of a piece from 1, and the next one in its list. 0 outside of here.
    of.resize(pieces.size()), after.resize(pieces.size());
    const auto root = [&](std::uint32_t group) {
        while (groups[group].parent != group)
            group = groups[group].parent = groups[groups[group].parent].parent;
        return group;
    };
    const auto add = [&](List& list, List more) {
        if (more.first == nobody)
            return;
        (list.first == nobody ? list.first : after[list.last]) = more.first, list.last = more.last;
    };
    const auto all = [&](const List& list, const auto& visit) { // `visit` may change the list.
        for (auto piece = list.first; piece != nobody;) {
            const auto next = piece == list.last ? nobody : after[piece];
            visit(piece), piece = next;
        }
    };
    const auto each = [&](std::uint32_t piece, const auto& visit) {
        const auto& p = pieces[piece];
        for (std::uint32_t i = 0; i < p.count; ++i)
            if (const auto next = beside[p.first + i]; linked || (pieces[next].kind == p.kind && pieces[next].door == p.door))
                visit(next);
        if (linked)
            for (auto at = std::ranges::lower_bound(joints, std::pair(piece, 0u)); at != joints.end() && at->first == piece; ++at)
                visit(at->second);
    };
    const auto look = [&](std::uint32_t piece) {
        each(piece, [&](std::uint32_t next) {
            auto a = root(of[piece] - 1);
            if (!of[next]) {
                of[next] = a + 1, add(groups[a].open, {next, next});
                return;
            }
            auto b = root(of[next] - 1);
            if (a == b)
                return;
            if (b < a)
                std::swap(a, b);
            groups[b].parent = a, add(groups[a].seen, groups[b].seen), add(groups[a].open, groups[b].open);
            for (const auto one : groups[b].labels)
                if (std::ranges::find(groups[a].labels, one) == groups[a].labels.end())
                    groups[a].labels.push_back(one);
        });
    };
    for (const auto seed : seeds)
        if (!of[seed]) {
            const auto group = std::uint32_t(groups.size());
            of[seed] = group + 1, groups.push_back({group, {seed, seed}, {}, {}});
            if (pieces[seed].*label)
                groups.back().labels.push_back(pieces[seed].*label);
        }
    for (std::size_t i = 0; i < groups.size(); ++i)
        look(groups[i].seen.first);
    std::vector<std::uint32_t> roots;
    for (std::uint32_t i = 0; i < groups.size(); ++i)
        if (groups[i].parent == i)
            roots.push_back(i);
    constexpr int turn = 16; // Pieces that one group looks at before the others go on.
    for (;;) {
        std::erase_if(roots, [&](std::uint32_t i) { return groups[i].parent != i; });
        const auto going = [&](std::uint32_t i) { return groups[i].parent == i && groups[i].open.first != nobody; };
        std::vector<std::pair<std::uint32_t, std::uint32_t>> who; // The labels of those that have not seen everything.
        for (const auto i : roots)
            if (going(i))
                for (const auto one : groups[i].labels)
                    who.emplace_back(one, i);
        detail::sort(who);
        bool any = false;
        for (std::size_t i = 0; i < who.size(); ++i)
            if ((i && who[i - 1].first == who[i].first) || (i + 1 < who.size() && who[i + 1].first == who[i].first)) {
                any = true;
                for (int k = 0; k < turn && going(who[i].second); ++k) {
                    auto& group = groups[who[i].second];
                    const auto piece = group.open.first;
                    group.open = piece == group.open.last ? List{} : List{after[piece], group.open.last};
                    add(group.seen, {piece, piece}), look(piece);
                }
            }
        if (!any)
            break;
    }
    for (const auto i : roots) {
        auto& group = groups[i];
        if (group.open.first == nobody) { // It is complete, and nobody else has anything of it.
            ++labels;
            all(group.seen, [&](std::uint32_t piece) { pieces[piece].*label = labels, of[piece] = 0; });
            continue;
        }
        // The rest is somewhere out there, and keeps its label. Of several that have come together the largest one stays.
        std::vector<std::vector<std::uint32_t>> parts(group.labels.size());
        const auto sort = [&](std::uint32_t piece) {
            of[piece] = 0;
            for (std::size_t k = 0; k < parts.size(); ++k)
                if (pieces[piece].*label == group.labels[k])
                    parts[k].push_back(piece);
        };
        const auto rest = [&](const auto& visit) { all(group.seen, visit), all(group.open, visit); };
        rest(sort);
        for (auto& part : parts)
            for (const auto piece : part)
                of[piece] = 1;
        std::size_t left = parts.size(), stays = 0;
        std::vector<std::size_t> at(parts.size());
        while (left > 1)
            for (std::size_t k = 0; k < parts.size() && left > 1; ++k) {
                if (at[k] == parts[k].size())
                    continue;
                for (int one = 0; one < turn && at[k] < parts[k].size(); ++one)
                    each(parts[k][at[k]++], [&](std::uint32_t next) {
                        if (!of[next] && pieces[next].*label == group.labels[k])
                            of[next] = 1, parts[k].push_back(next);
                    });
                left -= at[k] == parts[k].size();
            }
        for (std::size_t k = 0; k < parts.size(); ++k)
            if (at[k] < parts[k].size() || parts.size() == 1)
                stays = k;
        for (std::size_t k = 0; k < parts.size(); ++k)
            for (const auto piece : parts[k])
                of[piece] = 0, pieces[piece].*label = group.labels[stays];
        rest([&](std::uint32_t piece) { pieces[piece].*label = group.labels[stays]; });
    }
}

void World::reopen(std::uint32_t polygon, std::vector<std::uint32_t>& again) {
    const auto at = [&](std::uint32_t p) -> std::uint32_t& { return slots[p >> 12].polys[p & 0xfff].blind; };
    const auto number_ = at(polygon);
    if (!number_)
        return;
    at(polygon) = 0;
    std::vector<std::uint32_t> open{polygon};
    while (!open.empty()) {
        const auto one = open.back();
        open.pop_back(), again.push_back(one);
        for (const auto& side : sides(one))
            if (side.to != nobody && at(side.to) == number_)
                at(side.to) = 0, open.push_back(side.to);
    }
}

// Takes away what has one way out, again and again. What remains is where a way can lead through.
void World::blinds(std::vector<std::uint32_t> open) {
    const auto at = [&](std::uint32_t polygon) -> Poly& { return slots[polygon >> 12].polys[polygon & 0xfff]; };
    std::vector<std::uint32_t> ended;
    for (std::size_t i = 0; i < open.size(); ++i) {
        if (!there(open[i]))
            continue;
        auto& p = at(open[i]);
        if (p.blind || p.links)
            continue;
        const auto exits = std::ranges::count_if(sides(open[i]), [&](const Side& side) { return side.to != nobody && !at(side.to).blind; });
        if (exits > 1)
            continue;
        p.blind = nobody, ended.push_back(open[i]);
        for (const auto& side : sides(open[i]))
            if (side.to != nobody && !at(side.to).blind)
                open.push_back(side.to);
    }
    for (const auto end : ended) // One number for all that hangs together, also with what was one before.
        if (at(end).blind == nobody) {
            const auto number_ = ++blindNumbers;
            open.assign(1, end), at(end).blind = number_;
            while (!open.empty()) {
                const auto one = open.back();
                open.pop_back();
                for (const auto& side : sides(one))
                    if (side.to != nobody && at(side.to).blind && at(side.to).blind != number_)
                        at(side.to).blind = number_, open.push_back(side.to);
            }
        }
}
} // namespace engine::navigation::detail
