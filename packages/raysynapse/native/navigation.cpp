// The navigation module as the npm package calls it. ../src/navigation.ts owns the public API and checks its inputs.
//
// TypeScript writes the options of a call into the structs that given() holds. See navigation.gen.hpp. Places cross as
// ten numbers: position, rotation and scale. A path, a hit and the agents of a crowd come back as a row of doubles.

#include "navigation.gen.hpp"
#include "desk.hpp"
#include "sheet.hpp"

#include <raysynapse/render/debug.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace {
using namespace emscripten;
using namespace raysynapse::navigation;
using package::address, package::given, package::keep, package::Address, package::view, package::bytes, package::array;

package::Row row; // Until the next call that answers with one.

struct Place {
    Pose pose;
    glm::vec3 scale;
    explicit Place(Address at) {
        const auto n = view<float>(at, 10);
        pose = {.at = {n[0], n[1], n[2]}, .turn = {n[6], n[3], n[4], n[5]}}, scale = {n[7], n[8], n[9]};
    }
};
Shape shape(unsigned kind, Address numbers, unsigned count) {
    const auto n = view<float>(numbers, count);
    return kind == 0 ? box({n[0], n[1], n[2]}) : kind == 1 ? cylinder(n[0], n[1]) : hull(view<glm::vec3>(numbers, count / 3));
}
void prices(Address from, unsigned count) { std::ranges::copy(view<float>(from, std::min(count, unsigned(kinds))), given<Who>().price.begin()); }
Address shown(const Path& path) {
    row.start().add(path.is, path.length, path.seconds, path.searched, path.version, path.corners.size(), path.polygons.size(), path.rest).add(path.missing);
    for (const auto& corner : path.corners)
        row.add(corner.at).add(corner.link.number, corner.on.number).add(corner.local).add(corner.jumps, corner.top);
    for (const auto polygon : path.polygons)
        row.add(polygon);
    return row.at();
}
Address shown(const Hit& hit) { return row.start().add(hit.wall, hit.distance).add(hit.at).add(hit.normal).at(); }
Address shown(const std::optional<Spot>& spot) { return spot ? row.start().add(spot->at).add(spot->polygon, spot->kind, spot->on.number, spot->low).at() : 0; }
Address shown(const Route& route) {
    row.start().add(route.is, route.length, route.searched, route.corners.size());
    for (const auto corner : route.corners)
        row.add(corner);
    return row.at();
}
Address shown(const std::optional<glm::vec3>& at) { return at ? row.start().add(*at).at() : 0; }
auto rolls(const val& roll) { // The largest double below 1 is 1 as a float.
    return [&roll] { return std::clamp(float(roll().as<double>()), 0.f, 0x1.fffffep-1f); };
}
Address drawn(const auto& draw) {
    return package::sheet.draw([&](auto& draws) {
        raysynapse::render::DebugLines lines;
        draw(lines), draws.add(lines);
    });
}
Spot spot(float x, float y, float z, unsigned polygon) { return {.at = {x, y, z}, .polygon = polygon}; }

class Ways {
    Map map{Settings(given<Settings>())};
    std::uint32_t own() const { return map.id(); }

  public:
    Map& inside() { return map; }

    unsigned add(Address points, unsigned count, Address indices, unsigned corners, unsigned kind, bool walkable, Address place, unsigned on, unsigned of) {
        const Place at(place);
        const auto s = at.scale;
        auto from = view<glm::vec3>(points, count);
        auto order = view<std::uint32_t>(indices, indices ? corners : 0);
        if (s.x == s.y && s.y == s.z && s.x > 0)
            return map.add({from, order, std::uint8_t(kind), walkable}, at.pose, s.x, {on, of}).number;
        std::vector<glm::vec3> scaled(from.begin(), from.end());
        std::vector<std::uint32_t> turned(order.begin(), order.end());
        for (auto& p : scaled)
            p *= s;
        if (s.x * s.y * s.z < 0) { // A mirror image. Its triangles face the other way.
            for (std::size_t i = 0; i + 2 < turned.size(); i += 3)
                std::swap(turned[i + 1], turned[i + 2]);
            for (std::size_t i = 0; turned.empty() && i + 2 < scaled.size(); i += 3)
                std::swap(scaled[i + 1], scaled[i + 2]);
        }
        return map.add({scaled, turned, std::uint8_t(kind), walkable}, at.pose, 1, {on, of}).number;
    }
    unsigned block(unsigned kind, Address numbers, unsigned count, Address place, unsigned on, unsigned of, bool saved) { return map.block(shape(kind, numbers, count), Place(place).pose, saved, {on, of}).number; }
    unsigned mark(unsigned kind, Address numbers, unsigned count, Address place, unsigned on, unsigned of, unsigned ground) { return map.mark(shape(kind, numbers, count), Place(place).pose, std::uint8_t(std::min(ground, 255u)), {on, of}).number; }
    unsigned door(unsigned kind, Address numbers, unsigned count, Address place, unsigned on, unsigned of, unsigned keys) { return map.door(shape(kind, numbers, count), Place(place).pose, keys, {on, of}).number; }
    unsigned link(unsigned from, unsigned fromMap, unsigned to, unsigned toMap) {
        auto set = given<LinkSettings>();
        set.fromOn = {from, fromMap}, set.toOn = {to, toMap};
        return map.link(set).number;
    }
    unsigned platform(Address place) { return map.platform(Place(place).pose).number; }
    void drive(unsigned number, unsigned of, Address place) { map.drive({number, of}, Place(place).pose); }
    Address pose(unsigned number, unsigned of) const {
        const auto [at, turn] = map.pose({number, of});
        return row.start().add(at).add(turn.x, turn.y, turn.z, turn.w).at();
    }
    void remove(unsigned what, unsigned number, unsigned of) { // In the order of `handles` in the script.
        switch (what) {
        case 0: return map.remove(Ground{number, of});
        case 1: return map.remove(Obstacle{number, of});
        case 2: return map.remove(Zone{number, of});
        case 3: return map.remove(Door{number, of});
        case 4: return map.remove(Link{number, of});
        default: return map.remove(Platform{number, of});
        }
    }
    void open(bool link, unsigned number, unsigned of, bool open) { link ? map.open(Link{number, of}, open) : map.open(Door{number, of}, open); }
    bool isOpen(unsigned number, unsigned of) const { return map.isOpen(Door{number, of}); }

    void update() { map.update(); }
    void finish() { map.finish(); }
    val bake(float x0, float z0, float x1, float z1, unsigned on, unsigned of) const { return array(map.bake({{x0, z0}, {x1, z1}}, {on, of})); }
    val load(Address at, unsigned size, unsigned on, unsigned of) { return told(map.load(bytes(at, size), {on, of})); }
    val stream(Address at, unsigned size) {
        const auto all = bytes(at, size);
        return told(map.stream({all.begin(), all.end()}));
    }
    void unload(float x0, float z0, float x1, float z1) { map.unload({{x0, z0}, {x1, z1}}); }
    bool loaded(float x, float y, float z, float side) const { return map.loaded({x, y, z}, side); }
    val bakeOverview(float side) const { return array(map.bakeOverview(side, given<Who>())); }
    val loadOverview(Address at, unsigned size) { return told(map.loadOverview(bytes(at, size))); }
    static val told(const Report& report) {
        auto out = val::object(), refused = val::array();
        for (const auto& [x, z, why] : report.refused) {
            auto one = val::object();
            one.set("x", x), one.set("z", z), one.set("why", why);
            refused.call<void>("push", one);
        }
        out.set("ok", bool(report)), out.set("tiles", report.tiles), out.set("refused", refused), out.set("why", report.why);
        return out;
    }
    val save() const { return array(map.save()); }
    bool restore(Address at, unsigned size) { return map.restore(bytes(at, size)); }

    // The next call asks for given<Who>() and given<Reach>().
    Address nearest(float x, float y, float z) const { return shown(map.nearest({x, y, z}, given<Reach>(), given<Who>())); }
    Address path(float x, float y, float z, float a, float b, float c) const { return shown(map.path({x, y, z}, {a, b, c}, given<Who>(), given<Reach>())); }
    unsigned find(float x, float y, float z, float a, float b, float c) { return map.find({x, y, z}, {a, b, c}, given<Who>(), given<Reach>()).number; }
    Address take(unsigned ticket) {
        const auto path = map.take(Ticket{ticket, own()});
        return path ? shown(*path) : 0;
    }
    bool fresh(Address polygons, unsigned count, Address links, unsigned crossed, Address jumps, unsigned jumped, double version) const {
        const auto all = view<std::uint32_t>(polygons, count);
        Path path{.is = Is::complete, .corners = {}, .polygons = {all.begin(), all.end()}, .version = std::uint64_t(version)};
        for (const auto link : view<std::uint32_t>(links, crossed))
            path.corners.push_back({.at = {}, .link = {link, own()}, .on = {}, .local = {}});
        const auto over = view<float>(jumps, jumped * 7); // Both ends of each, and its platform.
        for (std::size_t i = 0; i < over.size(); i += 7) {
            const Platform on{std::uint32_t(over[i + 6]), over[i + 6] > 0 ? own() : 0};
            path.corners.push_back({.at = {}, .link = {}, .on = on, .local = {over[i], over[i + 1], over[i + 2]}, .jumps = true});
            path.corners.push_back({.at = {}, .link = {}, .on = on, .local = {over[i + 3], over[i + 4], over[i + 5]}});
        }
        return map.fresh(path, given<Who>());
    }
    bool reaches(float x, float y, float z, float a, float b, float c) const { return map.reaches({x, y, z}, {a, b, c}, given<Who>(), given<Reach>()); }
    Address line(float x, float y, float z, unsigned polygon, float a, float b, float c) const { return shown(map.line(spot(x, y, z, polygon), {a, b, c}, given<Who>())); }
    Address wall(float x, float y, float z, unsigned polygon, float within) const { return shown(map.wall(spot(x, y, z, polygon), within, given<Who>())); }
    Address slide(float x, float y, float z, unsigned polygon, float a, float b, float c) const { return shown(std::optional(map.slide(spot(x, y, z, polygon), {a, b, c}, given<Who>()))); }
    Address random(const val& roll, bool near, float x, float y, float z, float within) const {
        return shown(near ? map.random(rolls(roll), {x, y, z}, within, given<Who>()) : map.random(rolls(roll), given<Who>()));
    }

    unsigned id() const { return own(); }
    Address stats() const { return keep(map.stats()); }
    Address draw() const { return drawn([&](auto& lines) { map.draw(lines, given<Picture>()); }); }
    unsigned problems() const { return unsigned(map.problems().size()); }
    std::string problem(unsigned index) const { return index < map.problems().size() ? map.problems()[index] : std::string(); }
};

class People {
    Crowd crowd;
    Member member(unsigned number) const { return {number, crowd.id()}; }
    static AgentSettings settings(Platform on = {}) {
        auto out = given<AgentSettings>();
        out.who = given<Who>(), out.on = on;
        return out;
    }
    static void list(const Agent& a) { // In the order of `columns` in the script.
        row.add(a.member.number, a.tag).add(a.at).add(a.velocity).add(a.wanted).add(a.facing).add(a.doing, a.why, a.left, a.held, a.on.number, a.crouched);
    }

  public:
    explicit People(Ways& ways) : crowd(ways.inside(), CrowdSettings(given<CrowdSettings>())) {}

    unsigned add(unsigned on, unsigned of) { return crowd.add(settings({on, of})).number; }
    void remove(unsigned number) { crowd.remove(member(number)); }
    void change(unsigned number) { crowd.change(member(number), settings()); }
    void go(Address numbers, unsigned count, float x, float y, float z, unsigned on, unsigned of) {
        auto how = given<Go>();
        how.on = {on, of};
        std::vector<Member> all;
        for (const auto number : view<std::uint32_t>(numbers, count))
            all.push_back(member(number));
        all.size() == 1 ? crowd.go(all.front(), {x, y, z}, how) : crowd.go(all, {x, y, z}, how);
    }
    void follow(unsigned number, unsigned whom, float distance) { crowd.follow(member(number), member(whom), distance); }
    void stop(unsigned number) { crowd.stop(member(number)); }
    void place(unsigned number, float x, float y, float z) { crowd.place(member(number), {x, y, z}); }
    void moved(unsigned number, float x, float y, float z, float vx, float vy, float vz) { crowd.moved(member(number), {x, y, z}, {vx, vy, vz}); }
    void finish(unsigned number) { crowd.finish(member(number)); }
    void abort(unsigned number, float x, float y, float z) { crowd.abort(member(number), {x, y, z}); }
    void look(float x, float y, float z) { crowd.look({x, y, z}); }
    void update(float seconds) { crowd.update(seconds); }
    unsigned waiting(unsigned link, unsigned of) const { return crowd.waiting(Link{link, of}); }

    unsigned count() const { return unsigned(crowd.agents().size()); }
    Address agents() const {
        row.start();
        for (const auto& agent : crowd.agents())
            list(agent);
        return row.at();
    }
    Address state(unsigned number) const {
        row.start(), list(crowd.state(member(number)));
        return row.at();
    }
    Address draw(float x, float y, float z, float distance) const { return drawn([&](auto& lines) { crowd.draw(lines, {x, y, z}, distance); }); }
    Address crossings() const {
        const auto all = crowd.crossings();
        row.start().add(all.size());
        for (const auto& c : all)
            row.add(c.member.number, c.link.number, c.kind, c.seconds).add(c.from).add(c.to).add(c.jumps, c.top);
        return row.at();
    }
    val save() const { return array(crowd.save()); }
    bool restore(Address at, unsigned size) { return crowd.restore(bytes(at, size)); }
};

class Space {
    Volume volume;

  public:
    explicit Space(Ways& ways) : volume(ways.inside(), VolumeSettings(given<VolumeSettings>())) {}
    Volume& inside() { return volume; }

    Address path(float x, float y, float z, float a, float b, float c, float within) const { return shown(volume.path({x, y, z}, {a, b, c}, within)); }
    unsigned find(float x, float y, float z, float a, float b, float c, float within) { return volume.find({x, y, z}, {a, b, c}, within).number; }
    Address take(unsigned ticket) {
        const auto route = volume.take(Ticket{ticket, volume.id()});
        return route ? shown(*route) : 0;
    }
    bool fresh(Address corners, unsigned count) const {
        const auto all = view<glm::vec3>(corners, count);
        return volume.fresh(Route{.is = Is::complete, .corners = {all.begin(), all.end()}});
    }
    bool reaches(float x, float y, float z, float a, float b, float c, float within) const { return volume.reaches({x, y, z}, {a, b, c}, within); }
    Address nearest(float x, float y, float z, float within) const { return shown(volume.nearest({x, y, z}, within)); }
    Address line(float x, float y, float z, float a, float b, float c) const { return shown(volume.line({x, y, z}, {a, b, c})); }
    Address slide(float x, float y, float z, float a, float b, float c) const { return shown(std::optional(volume.slide({x, y, z}, {a, b, c}))); }
    Address random(const val& roll, float x, float y, float z, float within) const { return shown(volume.random(rolls(roll), {x, y, z}, within)); }
    val bake(float x0, float z0, float x1, float z1) const { return array(volume.bake({{x0, z0}, {x1, z1}})); }
    val load(Address at, unsigned size) { return Ways::told(volume.load(bytes(at, size))); }
    val stream(Address at, unsigned size) {
        const auto all = bytes(at, size);
        return Ways::told(volume.stream({all.begin(), all.end()}));
    }
    void unload(float x0, float z0, float x1, float z1) { volume.unload({{x0, z0}, {x1, z1}}); }
    Address draw(float x, float y, float z, float distance) const { return drawn([&](auto& lines) { volume.draw(lines, {x, y, z}, distance); }); }
    Address stats() const { return keep(volume.stats()); }
};

class Birds {
    Flock flock;
    Member member(unsigned number) const { return {number, flock.id()}; }
    static void list(const Flyer& f) { // In the order of `columns` in volume.ts.
        row.add(f.member.number, f.tag).add(f.at).add(f.velocity).add(f.wanted).add(f.facing).add(f.doing, f.why, f.left, f.held);
    }

  public:
    explicit Birds(Space& space) : flock(space.inside(), FlockSettings(given<FlockSettings>())) {}

    unsigned add() { return flock.add(given<FlyerSettings>()).number; }
    void remove(unsigned number) { flock.remove(member(number)); }
    void change(unsigned number) { flock.change(member(number), given<FlyerSettings>()); }
    void go(Address numbers, unsigned count, float x, float y, float z, unsigned on, unsigned of) {
        auto how = given<Go>();
        how.on = {on, of};
        std::vector<Member> all;
        for (const auto number : view<std::uint32_t>(numbers, count))
            all.push_back(member(number));
        all.size() == 1 ? flock.go(all.front(), {x, y, z}, how) : flock.go(all, {x, y, z}, how);
    }
    void follow(unsigned number, unsigned whom, float distance) { flock.follow(member(number), member(whom), distance); }
    void stop(unsigned number) { flock.stop(member(number)); }
    void place(unsigned number, float x, float y, float z) { flock.place(member(number), {x, y, z}); }
    void moved(unsigned number, float x, float y, float z, float vx, float vy, float vz) { flock.moved(member(number), {x, y, z}, {vx, vy, vz}); }
    void update(float seconds) { flock.update(seconds); }

    unsigned count() const { return unsigned(flock.flyers().size()); }
    Address flyers() const {
        row.start();
        for (const auto& flyer : flock.flyers())
            list(flyer);
        return row.at();
    }
    Address state(unsigned number) const {
        row.start(), list(flock.state(member(number)));
        return row.at();
    }
    Address draw(float x, float y, float z, float distance) const { return drawn([&](auto& lines) { flock.draw(lines, {x, y, z}, distance); }); }
    val save() const { return array(flock.save()); }
    bool restore(Address at, unsigned size) { return flock.restore(bytes(at, size)); }
};
} // namespace

EMSCRIPTEN_BINDINGS(raysynapse_navigation) {
    package::bindDesk();
    function("prices", &prices);
    function("sheetWords", +[](unsigned index) { return package::sheet.words(index); });
#define METHOD(name) .function(#name, &Ways::name)
    class_<Ways>("Ways").constructor<>()
        METHOD(add) METHOD(block) METHOD(mark) METHOD(door) METHOD(link) METHOD(platform) METHOD(drive) METHOD(pose) METHOD(remove) METHOD(open) METHOD(isOpen)
        METHOD(update) METHOD(finish) METHOD(bake) METHOD(load) METHOD(stream) METHOD(unload) METHOD(loaded) METHOD(bakeOverview) METHOD(loadOverview) METHOD(save) METHOD(restore)
        METHOD(nearest) METHOD(path) METHOD(find) METHOD(take) METHOD(fresh) METHOD(reaches) METHOD(line) METHOD(wall) METHOD(slide) METHOD(random)
        METHOD(id) METHOD(draw) METHOD(stats) METHOD(problems) METHOD(problem);
#undef METHOD
#define METHOD(name) .function(#name, &People::name)
    class_<People>("Crowd").constructor<Ways&>()
        METHOD(change) METHOD(go) METHOD(follow) METHOD(stop) METHOD(place) METHOD(moved) METHOD(finish) METHOD(abort) METHOD(look) METHOD(update) METHOD(waiting)
        METHOD(count) METHOD(agents) METHOD(state) METHOD(crossings) METHOD(draw) METHOD(save) METHOD(restore) METHOD(remove) METHOD(add);
#undef METHOD
#define METHOD(name) .function(#name, &Space::name)
    class_<Space>("Volume").constructor<Ways&>()
        METHOD(path) METHOD(find) METHOD(take) METHOD(fresh) METHOD(reaches) METHOD(nearest) METHOD(line) METHOD(slide) METHOD(random)
        METHOD(bake) METHOD(load) METHOD(stream) METHOD(unload) METHOD(draw) METHOD(stats);
#undef METHOD
#define METHOD(name) .function(#name, &Birds::name)
    class_<Birds>("Flock").constructor<Space&>()
        METHOD(change) METHOD(go) METHOD(follow) METHOD(stop) METHOD(place) METHOD(moved) METHOD(update)
        METHOD(count) METHOD(flyers) METHOD(state) METHOD(draw) METHOD(save) METHOD(restore) METHOD(remove) METHOD(add);
#undef METHOD
}
