// SPDX-License-Identifier: MIT
// CPU checks for the Tidal Relay rules, procedural art and actor pools.
#include "gardens.hpp"
#include "reef.hpp"
#include "rules.hpp"

#include <engine/render/gameplay.hpp>

#include <algorithm>
#include <cmath>
#include <exception>
#include <iostream>
#include <limits>
#include <map>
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
        const engine::render::Texture* pixels;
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
                        map.pixels->format == engine::render::Format::srgb8 && map.pixels->levels == 5,
                    "Each tide garden uploads a full sRGB mip chain");
            engine::render::mesh_detail::texture(*map.pixels);
            bound[count++] = map.material;
        }
    }
};

void gardens() {
    engine::render::Scene scene;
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

void scenery() {
    namespace play = engine::render::game;
    auto scenery = art::build();
    auto& scene = scenery.scene;
    require(scenery.font < scene.textures.size() && scenery.dockMaterial < scene.materials.size() &&
                scenery.beacon < scene.nodes.size(),
            "The scenery indices are valid");
    require(scenery.buoys.size() == maxBuoys && scenery.mantas.size() == maxMantas &&
                scenery.pulses.size() == maxPulses && scenery.ropes.size() == maxTow,
            "Every rules slot has an actor slot");
    for (const auto& t : scene.textures)
        engine::render::mesh_detail::texture(t);

    play::World world(scene);
    std::vector<play::Actor> actors;
    for (const auto* roots : {&scenery.tug, &scenery.buoys, &scenery.mantas, &scenery.pulses, &scenery.ropes,
                              &scenery.fish, &scenery.motes}) {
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
        delivery();
        hazards();
        progression();
        robustness();
        soak();
        gardens();
        scenery();
        std::cout << "Tidal Relay checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Tidal Relay check failed. " << e.what() << '\n';
        return 1;
    }
}
