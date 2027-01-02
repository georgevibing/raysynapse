#include "crowd.hpp"

#include "notes.hpp"
#include "walkers.hpp"

#include <cmath>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace raysynapse::navigation {
using namespace detail;
namespace {
AgentSettings checked(AgentSettings s, const World& world) {
    detail::checked(world, s.who);
    const auto& body = world.body(s.who.body);
    const auto refuse = [](const std::string& why) { throw std::invalid_argument("Navigation: " + why); };
    if (s.radius == 0)
        s.radius = body.radius;
    if (!number(s.at))
        refuse("AgentSettings::at must be a finite position within 1,000 km of the origin");
    if (!(s.radius > 0) || s.radius > body.radius * 1.001f)
        refuse("AgentSettings::radius is " + number(double(s.radius)) + " m, and its body has " + number(double(body.radius)) + " m. Give the map a larger one in Settings::others, and choose it with Who::body");
    if (!(s.speed >= 0) || !(s.acceleration > 0) || !(s.weight > 0) || !(s.turning > 0) || !std::isfinite(s.speed) || !std::isfinite(s.acceleration) || !std::isfinite(s.weight))
        refuse("An agent needs a speed of 0 or more, and an acceleration, a turning and a weight of more than 0");
    if (!(s.creep > 0) || !std::isfinite(s.creep))
        refuse("AgentSettings::creep must be more than 0");
    s.who.speed = std::max(s.speed, .01f);
    return s;
}
std::uint32_t nextCrowd() {
    static std::atomic<std::uint32_t> count = 0;
    return ++count | 0x80000000;
}
} // namespace
const char* name(Doing doing) {
    constexpr const char* names[]{"standing", "going", "waiting", "crossing", "arrived", "stopped"};
    return names[std::size_t(doing)];
}
const char* name(Why why) {
    constexpr const char* names[]{"nothing", "unreachable", "no ground", "not loaded"};
    return names[std::size_t(why)];
}

Crowd::Crowd(Map& map, const CrowdSettings& settings) : walkers(std::make_unique<Walkers>()) {
    if (!settings.most)
        throw std::invalid_argument("Navigation: CrowdSettings::most must be 1 or more");
    walkers->map = &map, walkers->set = settings, walkers->id = nextCrowd();
    walkers->lives = walkers->world().alive, walkers->opened = walkers->world().opened;
}
Crowd::~Crowd() = default;
Crowd::Crowd(Crowd&&) noexcept = default;
Crowd& Crowd::operator=(Crowd&&) noexcept = default;

Member Crowd::add(const AgentSettings& settings) {
    auto& c = *walkers;
    if (c.all.size() >= c.set.most)
        throw std::invalid_argument("Navigation: The crowd has " + std::to_string(c.set.most) + " members already. CrowdSettings::most allows more");
    Walker w;
    auto& m = c.world();
    const auto on = m.indexOf(settings.on, "add");
    w.set = checked(settings, m), w.number = ++c.numbers;
    const auto where = settings.on && on != nobody ? Place{settings.at, on} : c.whereIs(settings.at, w.set.who);
    w.space = where.space, w.on = m.spaces[where.space].number, w.at = w.post = where.at, c.aimFor(w, where);
    const auto found = m.nearest(w.at, c.reach(w.set.who), w.set.who, w.space);
    if (found.polygon != nobody)
        w.at = w.post = found.at, w.polygon = found.polygon;
    c.where[w.number] = std::uint32_t(c.all.size());
    c.all.push_back(std::move(w)), c.agents.emplace_back(), c.show(std::uint32_t(c.all.size() - 1));
    return {c.numbers, c.id};
}
void Crowd::remove(Member member) {
    auto& c = *walkers;
    auto* w = c.need(member, "remove");
    if (!w)
        return;
    c.release(*w), c.forget(*w);
    const auto at = std::ptrdiff_t(c.where[member.number]);
    c.all.erase(c.all.begin() + at), c.agents.erase(c.agents.begin() + at), c.where.erase(member.number);
    for (std::size_t i = std::size_t(at); i < c.all.size(); ++i)
        c.where[c.all[i].number] = std::uint32_t(i);
    for (auto& other : c.all)
        other.nears = 0;
}
void Crowd::change(Member member, const AgentSettings& settings) {
    if (auto* w = walkers->need(member, "change"))
        w->set = checked(settings, walkers->world());
}
void Crowd::go(Member member, glm::vec3 goal, const Go& how) {
    auto* w = walkers->need(member, "go");
    if (!w || !number(goal))
        return;
    const auto on = walkers->world().indexOf(how.on, "go");
    if (on == nobody)
        return;
    w->follows = 0, w->party = 0, walkers->depart(*w, how.on ? Place{goal, on} : walkers->whereIs(goal, w->set.who), how), walkers->show(*w);
}
void Crowd::go(std::span<const Member> members, glm::vec3 goal_, const Go& how) {
    auto& c = *walkers;
    std::vector<Walker*> who;
    for (const auto member : members)
        if (auto* w = c.need(member, "go"); w && std::ranges::find(who, w) == who.end())
            who.push_back(w);
    if (who.empty() || !number(goal_))
        return;
    if (who.size() == 1)
        return go(Member{who[0]->number, c.id}, goal_, how);
    const auto on = c.world().indexOf(how.on, "go");
    if (on == nobody)
        return;
    const auto& widest = (*std::ranges::max_element(who, {}, [&](const Walker* w) { return c.bodyOf(*w).radius; }))->set.who; // The widest member decides, since the others fit where it does.
    const auto [goal, space] = how.on ? Place{goal_, on} : c.whereIs(goal_, widest); // The rest is in that space.
    const auto seen = [&, in = space](const Walker* w) { return flat(c.world().seenFrom(in, c.placeOf(*w))); };
    glm::vec2 middle(0);
    float wide = 0;
    for (const auto* w : who)
        middle += seen(w), wide = std::max(wide, w->set.radius);
    middle /= float(who.size());
    // Goals in rows across the direction of the path, one per member.
    const auto spot = c.world().nearest(goal, c.reach(widest), widest, space);
    auto forward = unit(flat(goal) - middle);
    if (forward == glm::vec2(0))
        forward = {0, 1};
    const auto side = turned(forward);
    const float gap = wide * 2.6f;
    std::vector<std::pair<glm::vec2, glm::vec3>> places; // Along and across, and where that is.
    const int reach = int(std::ceil(std::sqrt(float(who.size())))) + 2;
    std::vector<std::pair<float, std::pair<int, int>>> cells;
    for (int row = -reach; row <= reach; ++row)
        for (int i = -reach; i <= reach; ++i) {
            const glm::vec2 at(float(row) * gap * .866f, (float(i) + (row & 1 ? .5f : 0)) * gap);
            cells.push_back({dot(at, at), {row, i}});
        }
    detail::sort(cells);
    for (const auto& [away, at] : cells) {
        if (places.size() == who.size() || spot.polygon == nobody)
            break;
        const glm::vec2 local(float(at.first) * gap * .866f, (float(at.second) + (at.first & 1 ? .5f : 0)) * gap);
        const auto there = flat(spot.at) + forward * local.x + side * local.y;
        auto polygon = spot.polygon;
        if (const auto hit = c.world().walk(polygon, flat(spot.at), there, widest); !hit.wall)
            places.emplace_back(local, hit.at);
    }
    while (places.size() < who.size())
        places.emplace_back(glm::vec2(0), goal);
    // Assigns the goals by the position in the group, so that the paths do not cross.
    const auto rows = std::size_t(std::ceil(std::sqrt(float(who.size()))));
    detail::sort(who, [&](const Walker* a, const Walker* b) { const float x = dot(seen(a) - middle, side), y = dot(seen(b) - middle, side); return x != y ? x < y : a->number < b->number; });
    detail::sort(places, [](const auto& a, const auto& b) { return a.first.y != b.first.y ? a.first.y < b.first.y : a.first.x < b.first.x; });
    for (std::size_t i = 0; i < who.size(); i += rows) {
        const auto end = std::min(i + rows, who.size());
        detail::sort(std::span(who).subspan(i, end - i), [&](const Walker* a, const Walker* b) { const float x = dot(seen(a), forward), y = dot(seen(b), forward); return x != y ? x < y : a->number < b->number; });
        detail::sort(std::span(places).subspan(i, end - i), [](const auto& a, const auto& b) { return a.first.x != b.first.x ? a.first.x < b.first.x : a.first.y < b.first.y; });
    }
    const auto party = ++c.parties;
    for (std::size_t i = 0; i < who.size(); ++i)
        who[i]->follows = 0, c.depart(*who[i], {places[i].second, space}, how), who[i]->party = party, c.show(*who[i]);
}
void Crowd::follow(Member member, Member whom, float distance) {
    auto* w = walkers->need(member, "follow");
    if (w && walkers->need(whom, "follow") && member.number != whom.number)
        w->follows = whom.number, w->distance = std::max(distance, w->set.radius * 2), w->asked = 1, w->party = 0;
}
void Crowd::stop(Member member) {
    if (auto* w = walkers->need(member, "stop"))
        walkers->halt(*w), walkers->show(*w);
}
void Crowd::place(Member member, glm::vec3 at) {
    auto* w = walkers->need(member, "place");
    if (!w || !number(at))
        return;
    walkers->release(*w), w->follows = 0, w->why = Why::nothing, w->doing = Doing::standing;
    const auto where = walkers->whereIs(at, w->set.who);
    const auto found = walkers->world().nearest(where, walkers->reach(w->set.who), w->set.who);
    walkers->enter(*w, where.space);
    w->polygon = found.polygon, w->at = found.polygon == nobody ? where.at : found.at, w->velocity = w->wanted = glm::vec2(0), w->nears = 0, w->walled = glm::vec2(1e9f);
    walkers->rest(*w, Doing::standing), walkers->show(*w);
}
void Crowd::update(float seconds) { walkers->update(seconds); }
void Crowd::moved(Member member, glm::vec3 at_, glm::vec3 velocity) {
    auto* w = walkers->find(member);
    if (!w || !number(at_) || !number(velocity))
        return;
    const auto& m = walkers->world();
    const auto at = m.seenFrom(w->space, {at_, 0});
    w->velocity = flat(w->space ? glm::conjugate(m.spaces[w->space].turn) * velocity : velocity);
    if (w->doing == Doing::crossing) {
        w->at = at;
        return;
    }
    const auto& body = walkers->bodyOf(*w);
    walkers->current(*w);
    if (w->polygon != nobody && length(flat(at) - flat(w->at)) < body.radius * 2) { // Along the ground, so that it stays on its floor.
        const auto spot = m.slide(w->polygon, flat(w->at), flat(at), w->set.who);
        if (std::abs(spot.at.y - at.y) < body.step * 2 && length(flat(spot.at) - flat(at)) < body.radius) {
            w->polygon = spot.polygon, w->at = spot.at;
            return;
        }
    }
    // It can have moved onto a platform, or off one.
    const auto found = m.nearest(Place{at_, nobody}, {.side = body.radius * 2, .up = body.step * 2, .down = body.height}, w->set.who);
    if (found.polygon != nobody)
        walkers->enter(*w, m.space(found.polygon));
    w->at = found.polygon == nobody ? at : found.at, w->polygon = found.polygon, w->walled = glm::vec2(1e9f);
}
void Crowd::look(glm::vec3 from) {
    if (number(from))
        walkers->eye = from;
}
std::span<const Agent> Crowd::agents() const { return walkers->agents; }
Agent Crowd::state(Member member) const {
    const auto at = walkers->where.find(member.number);
    return member.map != walkers->id || at == walkers->where.end() ? Agent{} : walkers->agents[at->second];
}
std::span<const Crossing> Crowd::crossings() const { return walkers->crossings; }
glm::vec3 Crossing::along(float t) const { return jumps ? thrown(from, to, top, t) : from + (to - from) * t; }
void Crowd::finish(Member member) {
    if (auto* w = walkers->need(member, "finish"); w && w->doing == Doing::crossing)
        walkers->land(*w, walkers->cornerOf(w->path, w->next + 1));
}
void Crowd::abort(Member member, glm::vec3 at) {
    auto* w = walkers->need(member, "abort");
    if (!w || w->doing != Doing::crossing || !number(at))
        return;
    const auto where = walkers->whereIs(at, w->set.who);
    walkers->release(*w), walkers->enter(*w, where.space), w->at = where.at, w->doing = Doing::going, w->next = 0;
    walkers->settle(*w), walkers->depart(*w, w->goal, w->how);
}
unsigned Crowd::waiting(Link link) const {
    const auto at = walkers->uses.find(link.number);
    return link.map != walkers->world().id || at == walkers->uses.end() ? 0 : unsigned(at->second.queue.size());
}
std::uint32_t Crowd::id() const { return walkers->id; }

namespace {
constexpr std::uint32_t crowdSave = 0x34434e52; // RNC4
void note(Notes& n, Walker& w, const World& m) {
    auto& s = w.set;
    n(w.number, s.radius, s.speed, s.acceleration, s.turning, s.weight, s.creep, s.who.body, s.who.keys, s.who.links, s.who.speed, s.driven, s.crosses, s.tag);
    const auto priced = [&](float& price) { // Stored as -1, since `never` is infinity.
        float value = price < never ? price : -1;
        n(value);
        price = value < 0 ? never : value;
    };
    for (auto& price : s.who.price)
        priced(price);
    priced(s.who.crouching), priced(s.who.jumping);
    n(w.on, w.at, w.velocity, w.wanted, w.facing, w.doing, w.why, w.goalOn, w.goal.at, w.post, w.how.stop, w.how.pace, w.follows, w.party, w.distance, w.held, w.progress, w.last, w.idle, w.free, w.tries, w.returning, w.was, w.crouched);
    // A link that it is on, or a jump.
    std::uint32_t link = 0, on = 0;
    glm::vec3 from(0), to(0);
    bool jumps = false;
    float top = 0;
    if (n.writing() && w.doing == Doing::crossing)
        jumps = w.path.corners[w.next].jumps, top = w.path.corners[w.next].top, link = w.path.corners[w.next].link.number, from = w.path.corners[w.next].local, to = w.path.corners[w.next + 1].local, on = w.path.corners[w.next + 1].on.number;
    n(link, w.back, w.crossed, from, to, on, jumps, top);
    if (n.writing())
        return;
    if (w.doing == Doing::crossing)
        w.path.corners = {{from, {link, link ? m.id : 0}, {w.on, w.on ? m.id : 0}, from, jumps, top}, {to, {}, {on, on ? m.id : 0}, to}};
    w.space = m.indexOf(w.on), w.goal.space = w.goalOn == nobody ? 0 : m.indexOf(w.goalOn);
    if (w.space == nobody || w.goal.space == nobody || m.indexOf(on) == nobody)
        w.doing = Doing(255); // Invalid: its platform does not exist.
}
} // namespace
std::vector<std::byte> Crowd::save() const {
    auto& c = *walkers;
    c.keepUp();
    Notes n;
    auto kind = crowdSave, numbers = c.numbers, parties = c.parties;
    auto tick = c.tick;
    n(kind, numbers, parties, tick);
    n.count(c.all.size(), 1);
    for (const auto& w : c.all) {
        auto copy = w;
        note(n, copy, c.world());
    }
    return n.sealed();
}
bool Crowd::restore(std::span<const std::byte> bytes) {
    auto& c = *walkers;
    Notes n(bytes);
    std::uint32_t kind = 0, numbers = 0, parties = 0, last = 0;
    std::uint64_t tick = 0;
    n(kind, numbers, parties, tick);
    if (!n.good() || kind != crowdSave)
        return false;
    std::vector<Walker> all(n.count(0, 200));
    for (auto& w : all) {
        note(n, w, c.world());
        const auto& s = w.set;
        if (!n.good() || w.number <= last || w.number > numbers || w.doing > Doing::stopped || w.was > Doing::stopped || w.why > Why::notLoaded || !number(w.at) || !(w.crossed >= 0 && w.crossed < 1e9f) || !number(w.goal.at) || !number(w.post) || !number(lift(w.velocity)) || !number(lift(w.wanted)) || !number(lift(w.facing)) ||
            s.who.body >= c.world().recipes.size() || !(s.radius > 0) || s.radius > c.world().body(s.who.body).radius * 1.001f || !(s.speed >= 0) || !(s.acceleration > 0) || !(s.weight > 0) || !(s.turning > 0) || !(s.creep > 0) || !(w.how.stop >= 0) || !(w.how.pace >= 0) || !(w.held >= 0) || (w.doing == Doing::crossing && !(number(w.path.corners[0].at) && number(w.path.corners[1].at) && w.path.corners[0].top >= 0 && w.path.corners[0].top < 1e4f)))
            return false;
        last = w.number;
    }
    if (!n.done() || all.size() > c.set.most)
        return false;
    for (auto& w : c.all)
        c.forget(w);
    c.all = std::move(all), c.numbers = std::max(c.numbers, numbers), c.parties = parties, c.tick = tick, c.seen = c.world().changes, c.opened = c.world().opened;
    c.where.clear(), c.uses.clear(), c.crossings.clear(), c.agents.assign(c.all.size(), {});
    for (std::uint32_t i = 0; i < c.all.size(); ++i) {
        auto& w = c.all[i];
        c.where[w.number] = i;
        if (w.doing == Doing::crossing) {
            w.after.assign(2, 0), w.aim = c.cornerOf(w.path, 1); // The rest of the path is searched at the other end.
            if (const auto link = w.path.corners[0].link) {
                auto& use = c.uses[link.number];
                ++use.count, use.back = w.back;
            }
        } else {
            c.settle(w);
            if (w.doing == Doing::going || w.doing == Doing::waiting) {
                const auto keep = std::tuple(w.why, w.doing);
                w.doing = Doing::going;
                if (w.returning)
                    c.home(w);
                else
                    c.depart(w, w.goal, w.how);
                std::tie(w.why, w.doing) = keep;
            }
        }
        c.show(i);
    }
    c.count();
    return true;
}
} // namespace raysynapse::navigation
