// SPDX-License-Identifier: MIT
// CPU checks for the Tidal Relay rules, procedural art and actor pools.
#include "gardens.hpp"
#include "reef.hpp"
#include "rules.hpp"
#include "wake.hpp"
#include "water.hpp"

#include <raysynapse/render/gameplay.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace tidal;

void require(bool valid, const std::string& message) {
    if (!valid)
        throw std::runtime_error(message);
}
bool saw(const Rules& r, Kind kind) {
    return std::ranges::any_of(r.events(), [&](const Event& e) { return e.kind == kind; });
}
// A running first tide with no loose buoys.
Rules calm() {
    Rules r;
    r.restart();
    for (auto& b : r.buoys)
        b = {};
    return r;
}
void attach(Rules& r, int count) {
    for (int i = 0; i < count; ++i)
        require(r.addBuoy(r.tug.at + vec2(-.4f + .3f * float(i), .5f)), "Stage a buoy");
    r.step({}, stepSeconds);
    require(r.towed == count, "Nearby buoys join the tow line");
}

void delivery() {
    auto r = calm();
    attach(r, 3);
    r.tug.at = {0, 3};
    r.tug.velocity = {0, 0};
    for (int i = 0; i < 40; ++i)
        r.step({}, 1.f / 60);
    require(r.delivered == 3 && r.towed == 0, "The relay unloads the whole line");
    require(r.score == 50 + 100 + 150, "A longer line pays more per buoy");
    r.restart();
    require(!r.rescued && r.totalRescued == 3, "The pilot keeps its deliveries across restarts");
}

void hazards() {
    auto r = calm();
    require(r.addManta(r.tug.at, {1, 0}, 0), "Stage a manta");
    r.step({}, stepSeconds);
    require(r.hull == hullFull - 1 && saw(r, Kind::hit), "A manta damages the tug");
    r.step({}, stepSeconds);
    require(r.hull == hullFull - 1, "Damage grants a grace period");

    r = calm();
    attach(r, 3);
    for (int i = 0; i < 3; ++i)
        r.buoys[r.tow[std::size_t(i)]].at = r.tug.at - vec2(1.6f + 1.05f * float(i), 0);
    require(r.addManta(r.tug.at - vec2(3.7f, 0), {0, 1}, 0), "Stage a cutting manta");
    r.step({}, stepSeconds);
    require(r.towed == 2 && r.hull == hullFull && saw(r, Kind::severed), "A manta cuts only the line behind it");

    r = calm();
    r.tug.at = {5, 0};
    require(r.addPulse({5, -3}), "Stage a pulse");
    for (int i = 0; i < 60; ++i)
        r.step({}, 1.f / 60);
    require(r.hull == hullFull - 1, "An open pulse damages the tug once");

    r = calm();
    r.tug.at = {5, 0};
    require(r.addPulse({5, -3}), "Stage a pulse to ride");
    for (auto& p : r.pulses)
        p.radius = p.alive ? 2.4f : 0;
    Input ride;
    ride.move = {0, -1};
    ride.dash = true;
    r.step(ride, 1.f / 60);
    ride.dash = false;
    for (int i = 0; i < 12; ++i)
        r.step(ride, 1.f / 60);
    require(r.hull == hullFull && r.score == 50, "A dash rides through a pulse");
    require(!r.totalRescued, "Riding a pulse cannot pass the smoke delivery check");

    require(Rules::sheltered({-6, 0}, {6, 0}) && !Rules::sheltered({5, -3}, {5, 0}), "Reefs block pulses");
}

void progression() {
    auto r = calm();
    for (int tide = 0; tide < tides; ++tide) {
        require(r.phase == Phase::play && r.tide == tide, "Tide " + std::to_string(tide + 1) + " starts");
        for (auto& b : r.buoys)
            b = {};
        r.towed = 0;
        r.delivered = r.quota() - 1;
        r.tug.at = {0, 4.6f};
        r.tug.velocity = {0, 0};
        attach(r, 1);
        r.tug.at = {0, 3};
        for (int i = 0; i < 30 && r.phase == Phase::play; ++i)
            r.step({}, 1.f / 60);
        if (tide + 1 == tides)
            break;
        require(r.phase == Phase::clear, "The quota clears the tide");
        for (int i = 0; i < 240 && r.phase == Phase::clear; ++i)
            r.step({}, 1.f / 60);
    }
    require(r.phase == Phase::won && r.best == r.score, "The last quota wins and records the best score");

    r = calm();
    r.left = .001f;
    r.step({}, 1.f / 60);
    require(r.phase == Phase::lost, "An empty clock loses");
    Input again;
    again.start = true;
    r.step(again, 1.f / 60);
    require(r.phase == Phase::lost, "The result stays up briefly");
    for (int i = 0; i < 60; ++i)
        r.step({}, 1.f / 60);
    r.step(again, 1.f / 60);
    require(r.phase == Phase::play && r.hull == hullFull && r.tide == 0, "Start begins a fresh run");
}

void robustness() {
    const float nan = std::numeric_limits<float>::quiet_NaN(), huge = std::numeric_limits<float>::infinity();
    auto r = calm();
    Input bad;
    bad.move = {nan, huge};
    for (const float dt : {nan, huge, -1.f, 0.f, 1e9f})
        r.step(bad, dt);
    require(finite(r.tug.at) && r.left > tideSeconds - 1, "Bad input and stalls stay bounded");

    Input press;
    press.pause = true;
    const float before = r.left;
    r.step(press, .05f);
    r.step({}, .05f);
    require(r.paused && r.left == before, "Pause holds the clock");
    r.step(press, .05f);
    require(!r.paused && r.left < before, "Pause releases the clock");
}

void soak() {
    for (const std::uint32_t seed : {1u, 2u, 0x71de1u}) {
        Rules a(seed), b(seed);
        int rescued = 0;
        std::uint32_t newest = 0;
        for (int i = 0; i < 60 * 120; ++i) {
            a.step(a.autopilot(), 1.f / 60);
            b.step(b.autopilot(), 1.f / 60);
            require(a.tug.at == b.tug.at && a.score == b.score && a.phase == b.phase, "Equal seeds replay exactly");
            require(finite(a.tug.at) && std::abs(a.tug.at.x) <= arena.x && std::abs(a.tug.at.y) <= arena.y,
                    "The tug stays in the lagoon");
            require(a.towed >= 0 && a.towed <= int(maxTow) && a.hull >= 0 && a.hull <= hullFull, "Counts stay bounded");
            for (int k = 0; k < a.towed; ++k)
                require(a.buoys[a.tow[std::size_t(k)]].state == Float::towed, "The line holds live buoys");
            for (const auto& buoy : a.buoys)
                newest = std::max(newest, buoy.serial);
            rescued = std::max(rescued, a.rescued);
        }
        require(rescued > 0, "The pilot delivers buoys with seed " + std::to_string(seed));
        require(newest > maxBuoys, "Buoys leave and return over a run");
    }
}

// Stand in for Device::setMaterialMaps. Its span is borrowed only for this
// call.
struct MapSink {
    enum class Channel { albedo, normal, orm };
    struct Binding {
        unsigned material;
        Channel channel;
        const raysynapse::render::Texture* pixels;
    };
    bool reject = true;
    std::array<unsigned, 12> bound{};
    unsigned count{};

    void setMaterialMaps(std::span<const Binding> bindings) {
        if (std::exchange(reject, false))
            throw std::length_error("Simulated map pressure");
        require(bindings.size() <= bound.size(), "At most one map per active sector");
        count = 0;
        for (const auto& map : bindings) {
            require(map.channel == Channel::albedo && map.pixels &&
                        map.pixels->format == raysynapse::render::Format::srgb8 && map.pixels->levels == 5,
                    "Each tide garden uploads a full sRGB mip chain");
            raysynapse::render::mesh_detail::texture(*map.pixels);
            bound[count++] = map.material;
        }
    }
};

void gardens() {
    raysynapse::render::Scene scene;
    Gardens garden(scene);
    MapSink sink;
    const auto* vertices = scene.vertices.data();
    const auto* indices = scene.indices.data();
    const auto* materials = scene.materials.data();
    garden.tick(0, false, sink);
    require(!scene.deform.revision && !sink.count, "A rejected map set keeps the previous frame");
    for (unsigned frame = 0; frame < 60 * 24; ++frame) {
        garden.tick(1.f / 60, true, sink);
        unsigned visible = 0;
        for (const auto& draw : scene.draws) {
            if (!scene.nodes[draw.node].visible)
                continue;
            const auto end = sink.bound.begin() + sink.count;
            require(std::find(sink.bound.begin(), end, draw.material) != end, "Map follows a page swap");
            ++visible;
        }
        require(visible == sink.count && (frame < 12 || visible == 12), "Bounded occupancy after startup");
    }
    const auto revision = scene.deform.revision;
    garden.tick(0, false, sink);
    require(revision == scene.deform.revision, "Free flight holds the same petals");
    std::map<std::string, std::uint64_t> counters;
    garden.report([&](const char* name, auto value) { counters[name] = value; });
    require(counters.at("streamRetries") == 1 && counters.at("streamPeakLive") == 12 &&
                counters.at("streamAdds") == 108 && counters.at("streamRemoves") == 96 &&
                counters.at("streamReplacements") == 96 && counters.at("streamPending") == 0 &&
                counters.at("streamPublished") == 204 && counters.at("streamMapBatches") > 96 &&
                counters.at("streamPeakBytes") <= Gardens::budget,
            "Four complete passes through every sector");
    require(vertices == scene.vertices.data() && indices == scene.indices.data() && materials == scene.materials.data(),
            "Garden storage remains fixed");
}

// Independent vertical ray through the actual triangles. A mark's rectangular
// projection can overlap another one even where its stencil is transparent.
double topAt(vec2 point, std::span<const raysynapse::render::Vertex> mesh, std::span<const std::uint32_t> indices,
             const raysynapse::render::Texture* stencil = nullptr) {
    double top = -std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < indices.size(); i += 3) {
        const auto& a = mesh[indices[i]];
        const auto& b = mesh[indices[i + 1]];
        const auto& c = mesh[indices[i + 2]];
        const glm::dvec3 p(a.position), u = glm::dvec3(b.position) - p, v = glm::dvec3(c.position) - p;
        const double det = u.x * v.z - u.z * v.x;
        if (std::abs(det) < 1e-12)
            continue;
        const double x = point.x - p.x, z = point.y - p.z;
        const double s = (x * v.z - z * v.x) / det, t = (z * u.x - x * u.z) / det;
        if (s < -1e-5 || t < -1e-5 || s + t > 1.00001)
            continue;
        if (stencil) {
            const auto uv = a.uv + float(s) * (b.uv - a.uv) + float(t) * (c.uv - a.uv);
            const auto column = unsigned(uv.x * float(stencil->width)), row = unsigned(uv.y * float(stencil->height));
            if (stencil->bytes.at(4 * (row * stencil->width + column) + 3) < 128)
                continue;
        }
        top = std::max(top, p.y + s * u.y + t * v.y);
    }
    return top;
}

void flex() {
    auto wings = art::flexWings();
    const auto stencil = art::mantaStencil();
    const std::vector initial(wings.vertices().begin(), wings.vertices().end());
    const auto left = art::mantaWing(-1), right = art::mantaWing(1);
    for (float time : {.4f, .8f, 1.2f, 0.f}) {
        require(wings.pose(time) && !wings.pose(time), "Each wing pose publishes only once");
        for (unsigned side : {0u, 1u}) {
            const auto& rest = side ? right : left;
            bool root = false;
            float travel = 0;
            for (std::size_t i = 0; i < rest.vertices.size(); ++i) {
                const auto p = rest.vertices[i].position, q = wings.wing(side)[i].position;
                if (std::abs(p.z) < .04001f) {
                    require(p == q, "Flex keeps the wing hinge fixed");
                    root = true;
                }
                travel = std::max(travel, std::abs(p.y - q.y));
            }
            require(root && travel > .01f, "Both wings bend away from the undeformed mesh");
        }
        const vec2 overlap(.045f, .52f);
        double below = topAt(overlap, wings.wing(1), wings.indices(1));
        require(std::isfinite(below), "The overlap probe hits the right wing");
        for (unsigned layer : {0u, 1u}) {
            const auto& ink = wings.mark(layer);
            const float lift = layer ? .0028f : .0013f;
            const auto start = wings.markStart(layer);
            for (std::size_t i = 0; i < ink.vertices.size(); ++i) {
                const auto& v = ink.vertices[i];
                const auto& first = initial.at(start + i);
                const auto anchor = first.position - lift * first.normal;
                const auto p = v.position - lift * v.normal;
                const double y = topAt({anchor.x, anchor.z}, wings.wing(1), wings.indices(1));
                require(v.normal.y > 0 && std::abs(p.x - anchor.x) < 1e-6f && std::abs(p.z - anchor.z) < 1e-6f &&
                            std::abs(p.y - y) < 1e-5 && v.uv == first.uv && wings.vertices()[start + i].position == v.position,
                        "Each published mark stays on the dorsal surface without sliding or leaking through");
            }
            const double above = topAt(overlap, ink.vertices, ink.indices, &stencil);
            require(above > below + .001, "At the painted overlap the pearl sits above the sweep above the skin");
            below = above;
        }
    }
    require(wings.vertices().size() == initial.size() &&
                std::memcmp(initial.data(), wings.vertices().data(), wings.vertices().size_bytes()) == 0,
            "Replaying time zero exactly restores skin, markings and lighting frames");

    auto setup = art::build(true);
    require(setup.wings.has_value(), "The real scene keeps the flex option active");
    Gardens garden(setup.scene, {setup.firstDraw, setup.firstVertex});
    MapSink sink;
    sink.reject = false;
    garden.tick(0, false, sink);
    const auto revision = setup.scene.deform.revision;
    setup.wings->pose(.4f);
    const auto vertices = setup.wings->vertices();
    garden.publishVertices(vertices);
    require(revision && setup.scene.deform.revision == revision + 1 &&
                std::memcmp(setup.scene.vertices.data() + setup.firstVertex, vertices.data(), vertices.size_bytes()) == 0,
            "The live garden stream publishes the whole wing pair and markings after a page update");
}

// The moving surface: it answers a push, whips up foam, keeps its bounds and comes to rest.
void water() {
    Water still([](glm::vec2) { return false; });
    still.step(1);
    require(still.peak() == glm::vec2(0), "Water that nobody touches stays flat");
    const auto run = [] {
        Water pool([](glm::vec2 p) { return glm::length(p) < 2; });
        for (int i = 0; i < 240; ++i) {
            const glm::vec2 p(-8 + float(i) * .05f, 4);
            pool.hull(p, {12, 0}, .6f, 1.5f, 4, 1.f / 60);
            pool.splash({5, -5}, .8f, .4f, 1);
            pool.ring({0, 5}, float(i) * .03f, .4f, .3f, 2, 1.f / 60);
            pool.step(1.f / 60);
        }
        return pool;
    };
    auto a = run(), b = run();
    const auto wild = a.peak();
    require(wild.x > .02f && wild.x <= .34f && wild.y > .2f && wild.y <= 1.25f, "Waves and foam rise within their limits");
    const auto first = a.mesh(), second = b.mesh();
    require(first.size() == second.size() && std::memcmp(first.data(), second.data(), first.size_bytes()) == 0,
            "Equal pushes give equal water");
    for (const auto& v : first)
        require(std::isfinite(v.position.y) && v.normal.y > 0 && v.color.r >= 0 && v.color.r <= 1 && v.color.g >= 0 && v.color.g <= 1,
                "Every vertex of the surface stays valid");
    require(a.surface({0, 0}) == 0, "Rock holds the water down");
    a.hull({std::numeric_limits<float>::quiet_NaN(), 0}, {1, 1}, 1, 1, 1, .1f);
    a.step(20);
    const auto calm = a.peak();
    require(calm.x < .01f && calm.y == 0, "The lagoon comes to rest");
}

// The ribbon behind the tug: hidden at rest, continuous under way, gone after its life.
void wake() {
    Wake trail;
    const auto flat = [](glm::vec2) { return 0.f; };
    const auto open = [](glm::vec2) { return 1.f; };
    const auto shown = [&] {
        float sum = 0;
        for (const auto& v : trail.vertices())
            sum += v.color.r;
        return sum;
    };
    trail.follow({0, 0}, {0, 1}, 3, 0, 0, 1.f / 60, flat, open);
    require(shown() == 0, "A tug at rest leaves no wake");
    for (int i = 0; i < 120; ++i)
        trail.follow({float(i) * .14f, 0}, {0, 1}, 3, 1, 0, 1.f / 60, flat, open);
    require(shown() > 100, "A tug under way draws two arms");
    const auto rows = trail.vertices();
    for (std::size_t j = 0; j + 1 < std::size_t(Wake::prints); ++j) {
        const auto& p = rows[j * Wake::across + Wake::across / 2];
        const auto& q = rows[(j + 1) * Wake::across + Wake::across / 2];
        require(p.position.x >= q.position.x && p.position.x - q.position.x < 1 && p.uv.y <= q.uv.y, "The ribbon has no gap");
    }
    trail.follow({-14, 5}, {0, 1}, 3, 1, 0, 1.f / 60, flat, open);
    for (const auto& v : trail.vertices())
        require(glm::length(glm::vec2(v.position.x + 14, v.position.z - 5)) < 1, "A jump starts a new track");
    for (int i = 0; i < 120; ++i)
        trail.follow({-14 + float(i) * .14f, 5}, {0, 1}, 3, 1, 3, 1.f / 60, flat, open);
    float inner = 0, outer = 0;
    for (const auto& v : trail.vertices())
        (v.uv.x > .1f ? inner : outer) += v.uv.x < -.1f || v.uv.x > .1f ? v.color.r : 0;
    require(inner == 0 && outer > 100, "The arm inside a tight turn stays hidden");
}

void scenery() {
    namespace play = raysynapse::render::game;
    auto scenery = art::build();
    auto& scene = scenery.scene;
    require(scenery.lensMaterial < scene.materials.size() && scenery.dockMaterial < scene.materials.size() &&
                scenery.waterMaterial < scene.materials.size() && scenery.lens < scene.nodes.size(),
            "The scenery indices are valid");
    require(scenery.buoys.size() == maxBuoys && scenery.mantas.size() == maxMantas &&
                scenery.pulses.size() == maxPulses && scenery.ropes.size() == maxTow,
            "Every rules slot has an actor slot");
    for (const auto& t : scene.textures)
        raysynapse::render::mesh_detail::texture(t);

    // The fixed scene, without pooled actors. A phone or a small laptop draws it every frame.
    std::set<std::uint32_t> pooled;
    for (const auto* roots : {&scenery.tug, &scenery.buoys, &scenery.mantas, &scenery.pulses, &scenery.ropes, &scenery.fish,
                              &scenery.motes, &scenery.guests, &scenery.steam, &scenery.collars})
        pooled.insert(roots->begin(), roots->end());
    std::size_t fixed = 0, moving = 0;
    for (const auto& draw : scene.draws) {
        auto node = int(draw.node);
        while (node >= 0 && !pooled.contains(std::uint32_t(node)))
            node = scene.nodes[std::size_t(node)].parent;
        (node < 0 ? fixed : moving) += draw.indexCount / 3;
    }
    std::cout << "Fixed scene " << fixed << " triangles, every pool at once " << moving << '\n';
    require(fixed > 100'000 && fixed < 420'000, "The fixed scene keeps its triangle budget");

    // Rock stands in the water where the rules have it, and the arena between stays open.
    for (const auto& reef : reefs)
        require(scenery.water->surface(reef.at) == 0, "Water stays under the reefs");
    art::pour(scenery);
    require(scene.vertices.size() == scenery.firstVertex + scenery.water->vertices().size() + scenery.trail.vertices().size(),
            "The moving surface ends the vertex range that the game publishes");

    play::World world(scene);
    std::vector<play::Actor> actors;
    for (const auto* roots : {&scenery.tug, &scenery.buoys, &scenery.mantas, &scenery.pulses, &scenery.ropes,
                              &scenery.fish, &scenery.motes, &scenery.guests, &scenery.steam, &scenery.collars}) {
        const auto pool = world.pool(*roots);
        while (const auto actor = world.trySpawn(pool, glm::mat4(1)))
            actors.push_back(*actor);
        require(world.live(pool) == roots->size(), "A pool fills every slot and then refuses");
    }
    require(actors.size() > 500, "The pools hold hundreds of actors");
    world.update();
    for (const auto& actor : actors)
        world.destroy(actor);
    world.update();
    require(!world.alive(actors.front()), "Despawn retires old handles");
    std::cout << "Scene " << scene.vertices.size() << " vertices, " << scene.draws.size() << " draws, " << actors.size()
              << " pooled actors\n";
}
} // namespace

int main() {
    try {
        art::open(std::filesystem::path(ORBIT_ASSETS) / "lagoon.pack");
        delivery();
        hazards();
        progression();
        robustness();
        soak();
        gardens();
        flex();
        water();
        wake();
        scenery();
        std::cout << "Tidal Relay checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Tidal Relay check failed. " << e.what() << '\n';
        return 1;
    }
}
