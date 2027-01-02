// The particles module as the npm package calls it. raysynapse/render has the motion, the sorting and the sprites, and
// ../src/particles.ts gives the vertices to a model of the renderer.
#include "particles.gen.hpp"
#include "desk.hpp"
#include "look.hpp"
#include "rows.hpp"

#include <raysynapse/render/fx-runtime.hpp>
#include <raysynapse/render/trail.hpp>
#include <raysynapse/render/weather.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <span>
#include <vector>

namespace {
using namespace raysynapse::render;
using namespace emscripten;
using package::Address;
using package::view;

weather::View seen; // The camera of this update.
void look(float x, float y, float z, float fx, float fy, float fz, float ux, float uy, float uz) { seen = {{x, y, z}, {fx, fy, fz}, {ux, uy, uz}, false}; }

package::Row row;
// Places, normals, texture coordinates and colours, each in one list, until the next call.
struct Out {
    std::vector<glm::vec3> places, normals;
    std::vector<glm::vec2> uvs;
    std::vector<glm::vec4> colours;
    void clear() { places.clear(), normals.clear(), uvs.clear(), colours.clear(); }
    void add(const Vertex& v) { places.push_back(v.position), normals.push_back(v.normal), uvs.push_back(v.uv), colours.push_back(v.color); }
    void addTo(package::Row& to) const {
        to.add(places.size(), reinterpret_cast<Address>(places.data()), reinterpret_cast<Address>(normals.data()), reinterpret_cast<Address>(uvs.data()), reinterpret_cast<Address>(colours.data()));
    }
} out;

// Sprites of one draw: a scene with nothing else in it.
class Sheet {
    Scene scene;
    weather::Stage stage;
    std::uint32_t before = 0;

  protected:
    std::vector<weather::Sprite> sprites;
    // Quads, those without room, those too faint, then the vertices that changed.
    Address write(float nearFade) {
        const auto [quads, dropped, faded] = stage.write(scene, 0, sprites, seen, {.nearFade = nearFade});
        (void)stage.publish(scene);
        out.clear();
        for (const auto& v : std::span(scene.vertices).first(std::size_t(std::max(before, quads)) * 4))
            out.add(v);
        // The first row of a picture is its top, and the corners of a quad start at the bottom.
        for (std::size_t q = 0; q < quads; ++q)
            std::swap(out.uvs[q * 4].y, out.uvs[q * 4 + 3].y), std::swap(out.uvs[q * 4 + 1].y, out.uvs[q * 4 + 2].y);
        before = quads;
        out.addTo(row.start().add(quads, dropped, faded));
        return row.at();
    }

  public:
    explicit Sheet(unsigned capacity) {
        scene.nodes.push_back({"Particles"});
        scene.materials.push_back({.name = "Particles"});
        scene.updateWorld();
        stage = weather::Stage::attach(scene, std::array{weather::Layer{0, 0, capacity}});
    }
};

class Field : public Sheet {
    weather::Field own;
    std::vector<weather::Box> shelters;

  public:
    using Sheet::Sheet;
    Address options() const { return package::address(own); }
    void cover() { shelters = package::given<std::vector<weather::Box>>(); }
    Address draw(double seconds, float x, float y, float z, float nearFade) {
        sprites.clear();
        weather::evaluate(own, seconds, {x, y, z}, sprites, shelters);
        return write(nearFade);
    }
};

class Plume : public Sheet {
    weather::Plume own;

  public:
    using Sheet::Sheet;
    Address options() const { return package::address(own); }
    Address draw(double seconds, float nearFade) {
        sprites.clear();
        weather::evaluate(own, seconds, sprites);
        return write(nearFade);
    }
    Address glow() const {
        const auto [position, intensity] = weather::glow(sprites, own.count);
        row.start().add(position).add(intensity);
        return row.at();
    }
};

class Effect : public Sheet {
    fx::World world;
    fx::Emitter recipe;
    fx::LifetimeCurve curve;
    package::Look own;
    std::vector<fx::Child> chain;
    std::vector<fx::ParticleEvent> events;
    double behind = 0; // Ticks that have not run yet.
    static double key(fx::Handle h) { return h.generation ? double(h.generation) * 1024 + h.slot : 0; }
    static fx::Handle handle(double key) { return {std::uint32_t(std::fmod(key, 1024)), std::uint64_t(key / 1024)}; }
    static std::vector<fx::Source> sources(Address at, unsigned count) { // Seven floats each.
        std::vector<fx::Source> all;
        for (const auto* n = view<float>(at, count * 7).data(); all.size() < count; n += 7)
            all.push_back({{n[0], n[1], n[2]}, {n[3], n[4], n[5]}, n[6]});
        return all;
    }

  public:
    Effect(unsigned capacity, unsigned emitters, unsigned most, unsigned triangles)
        : Sheet(capacity), world(fx::Limits{.particles = capacity, .emitters = emitters, .events = most, .triangles = triangles}) { change(); }
    void change() { // From the desk. Emitters that play keep the motion they started with.
        curve.set(package::given<std::vector<fx::LifetimeKey>>());
        recipe = package::given<fx::Emitter>(), own = package::given<package::Look>(), chain = package::given<std::vector<fx::Child>>();
    }
    double play(Address at, unsigned count, unsigned seed, float x, float y, float z, bool on) {
        const auto from = sources(at, count);
        const auto made = world.play(recipe, {.source = from, .seed = seed, .wind = {x, y, z}, .enabled = on});
        try {
            world.setChain(made, chain);
        } catch (...) {
            world.stop(made, fx::Stop::Kill);
            throw;
        }
        return key(made);
    }
    unsigned emit(float x, float y, float z, unsigned count, unsigned seed, float wx, float wy, float wz) { return world.emit(recipe.particle, {.position = {x, y, z}, .count = count, .seed = seed, .wind = {wx, wy, wz}}); }
    bool alive(double id) const { return world.alive(handle(id)); }
    void attach(double id, Address at, unsigned count) { world.attach(handle(id), sources(at, count)); }
    void wind(double id, float x, float y, float z) { world.setWind(handle(id), {x, y, z}); }
    void enable(double id, bool on) { world.setEnabled(handle(id), on); }
    void pause(double id, bool on) { world.pause(handle(id), on); }
    unsigned burst(double id, unsigned count) { return world.burst(handle(id), count); }
    void restart(double id) { world.restart(handle(id)); }
    void stop(double id, bool now) { world.stop(handle(id), now ? fx::Stop::Kill : fx::Stop::Drain); }
    void collide(Address at, unsigned triangles, float restitution, float friction) { world.setCollider(view<fx::Triangle>(at, triangles), {restitution, friction}); }
    void advance(double seconds) {
        events.clear();
        // A page that was hidden returns after minutes. Limit the time to catch up to a quarter of a second.
        behind = std::min(behind + seconds * fx::ticksPerSecond, 15.);
        for (; behind >= 1; --behind) {
            world.advance();
            events.insert(events.end(), world.events().begin(), world.events().end());
        }
    }
    Address draw(float nearFade) {
        constexpr float tau = 2 * std::numbers::pi_v<float>;
        const auto cells = std::max(1u, own.atlas.columns * own.atlas.rows);
        const auto part = std::clamp(float(behind), 0.f, 1.f);
        sprites.clear();
        for (const auto& p : world.particles()) {
            const auto u = std::min(p.age / p.lifetime, .999999f);
            const auto [radius, colour] = curve.sample(u, p.radius);
            const auto any = [&](std::uint32_t channel) { return fx::detail::hash01(11, p.id, channel); };
            weather::Sprite s;
            s.position = p.interpolate(part), s.velocity = p.velocity;
            s.size = glm::vec2(2 * radius);
            if (own.facing == weather::Facing::streak)
                s.size.y = std::max(s.size.y, glm::length(p.velocity) * own.streakSeconds);
            else
                s.rotation = tau * any(1) + own.spin * (2 * any(2) - 1) * p.age;
            s.color = {glm::vec3(colour), colour.a * weather::detail::lifeFade(own.fade, u)};
            s.uv = weather::detail::cell(own.atlas, std::min(cells - 1, std::uint32_t((own.flipbook ? u : any(3)) * float(cells))));
            s.facing = own.facing;
            sprites.push_back(s);
        }
        return write(nearFade);
    }
    Address happened() const { // Fourteen numbers for each.
        row.start().add(events.size());
        for (const auto& e : events)
            row.add(e.trigger == fx::Trigger::impact, key(e.owner), e.depth, e.triangle == UINT32_MAX ? -1. : double(e.triangle), e.id).add(e.position).add(e.normal).add(e.velocity);
        return row.at();
    }
    Address stats() const {
        const auto all = world.stats();
        row.start().add(all.live, all.active, all.dropped, all.reservedBytes);
        return row.at();
    }
};

class Trail {
    fx::Trail path;
    fx::TrailView own;
    fx::Geometry mesh;
    std::size_t before = 0;

  public:
    explicit Trail(unsigned capacity) : path(capacity) {}
    Address options() const { return package::address(own); }
    void push(double seconds, float x, float y, float z, float width, float r, float g, float b, float a, bool cut) { path.push({{x, y, z}, seconds, width, {r, g, b, a}, cut}); }
    void clear() { path.clear(); }
    unsigned size() const { return unsigned(path.size()); }
    // One quad for each piece, so that the indices of the model stay the same when the path is cut.
    Address draw(double seconds) {
        auto now = own;
        now.eye = seen.eye, now.seconds = seconds;
        path.build(now, mesh);
        const auto quads = mesh.indices.size() / 6;
        out.clear();
        for (std::size_t q = 0; q < quads; ++q)
            for (const auto k : {0, 1, 5, 2})
                out.add(mesh.vertices[mesh.indices[q * 6 + std::size_t(k)]]);
        const Vertex rest{mesh.vertices.empty() ? seen.eye : (mesh.minimum + mesh.maximum) * .5f, {0, 0, 1}, {}, {1, 0, 0, 1}, {0, 0, 0, 0}};
        for (auto q = quads; q < before; ++q)
            for (int k = 0; k < 4; ++k)
                out.add(rest);
        before = quads;
        out.addTo(row.start().add(quads, 0, 0));
        return row.at();
    }
};

// A picture for a surface: the part of its triangles in a box, lifted off a little.
Address project(Address at, unsigned vertices, Address matrix, float x, float y, float z, float nx, float ny, float nz, float width, float height, float depth, float ux, float uy, float uz, float roll) {
    auto spec = package::given<fx::DecalSpec>();
    spec.box = fx::DecalBox::fromNormal({x, y, z}, {nx, ny, nz}, glm::vec3(width, height, depth) * .5f, {ux, uy, uz}, roll);
    const auto places = view<glm::vec3>(at, vertices);
    std::vector<Vertex> source;
    std::vector<std::uint32_t> order;
    for (std::uint32_t i = 0; i + 2 < vertices; i += 3) {
        const auto across = glm::cross(places[i + 1] - places[i], places[i + 2] - places[i]);
        const auto size = glm::length(across);
        if (!(size > 0))
            continue;
        const auto normal = across / size;
        const auto side = Billboard::facing(normal).right;
        for (std::uint32_t k = 0; k < 3; ++k)
            order.push_back(std::uint32_t(source.size())), source.push_back({places[i + k], normal, {0, 0}, {side, 1}, glm::vec4(1)});
    }
    static fx::Geometry made;
    made = fx::projectDecal(source, order, spec, *reinterpret_cast<const glm::mat4*>(matrix), {.maxInputTriangles = 1u << 20, .maxOutputVertices = 1u << 18, .maxOutputIndices = 1u << 19});
    out.clear();
    for (const auto& v : made.vertices)
        out.add(v), out.uvs.back().y = spec.uvMin.y + spec.uvMax.y - v.uv.y; // Upright, as above.
    out.addTo(row.start().add(made.indices.size(), reinterpret_cast<Address>(made.indices.data()), 0));
    return row.at();
}
} // namespace

EMSCRIPTEN_BINDINGS(particles) {
    package::bindDesk();
    function("look", &look);
    function("project", &project);
#define METHOD(name) .function(#name, &Field::name)
    class_<Field>("Field").constructor<unsigned>()
        METHOD(options) METHOD(cover) METHOD(draw);
#undef METHOD
#define METHOD(name) .function(#name, &Plume::name)
    class_<Plume>("Plume").constructor<unsigned>()
        METHOD(options) METHOD(draw) METHOD(glow);
#undef METHOD
#define METHOD(name) .function(#name, &Effect::name)
    class_<Effect>("Effect").constructor<unsigned, unsigned, unsigned, unsigned>()
        METHOD(change) METHOD(play) METHOD(emit) METHOD(alive) METHOD(attach) METHOD(wind) METHOD(enable) METHOD(pause) METHOD(burst) METHOD(restart) METHOD(stop) METHOD(collide)
        METHOD(advance) METHOD(draw) METHOD(happened) METHOD(stats);
#undef METHOD
#define METHOD(name) .function(#name, &Trail::name)
    class_<Trail>("Trail").constructor<unsigned>()
        METHOD(options) METHOD(push) METHOD(clear) METHOD(size) METHOD(draw);
}
