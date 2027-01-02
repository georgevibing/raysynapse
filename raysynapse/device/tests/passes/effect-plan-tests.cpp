// SPDX-License-Identifier: MIT
#include "../../passes/effect-plan.hpp"
#include "../../clusters.hpp"
#include "../../hidden.hpp"
#include "../../pipeline.hpp"
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using namespace raysynapse::gpu;
namespace fx = passes::effects;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
Quality full() {
    Quality q;
    q.photometric = q.diffuseGrid = q.ambientOcclusion = q.contactShadows = q.occlusionCulling = q.lobes = true;
    q.shadowPages = 64, q.virtualGeometry = 256, q.sceneSamples = 1;
    q.temporalScale = TemporalScale::off;
    return q;
}

void settings() {
    const auto all = fx::plan(full(), {});
    require(all.picks && all.hiding && all.farthest && all.lightPoints && all.bounce && all.contacts && all.air && all.sceneCopy,
            "A setting did not bring its effect");
    require(!all.noClusters && !all.noHiding && !all.hosted && !all.history, "The plan has an effect or a reason that nobody asked for");

    Quality none;
    none.photometric = none.diffuseGrid = none.ambientOcclusion = none.contactShadows = none.occlusionCulling = none.lobes = false;
    none.virtualGeometry = none.shadowPages = 0, none.temporalScale = TemporalScale::off;
    const auto bare = fx::plan(none, {.clusters = "unasked", .hiding = "off"});
    require(!bare.picks && !bare.hiding && !bare.farthest && !bare.lightPoints && !bare.bounce && !bare.contacts && !bare.air &&
                !bare.sceneCopy && !bare.hosted && !bare.history && !bare.noClusters,
            "An effect exists that nobody asked for");
    require(fx::plan(none, {.seeing = true}).sceneCopy, "A shader of the game has no picture behind its surface");
}

// Each ability decides over its own effects alone.
void abilities() {
    const auto q = full();
    const auto traced = fx::plan(q, {.traces = true});
    require(!traced.lightPoints && !traced.bounce && !traced.contacts && !traced.air && traced.sceneCopy, "A traced camera has effects of drawn light");

    auto pageless = q;
    pageless.shadowPages = 0;
    require(fx::plan(pageless, {}).lightPoints && !fx::plan(pageless, {.pointsAlone = false}).lightPoints && fx::plan(q, {.pointsAlone = false}).lightPoints,
            "Light points without shadow pages");

    const auto scene = fx::plan(q, {.clusters = "Scene::thin"});
    require(scene.noClusters == std::string_view("Scene::thin") && !scene.picks && scene.hiding && scene.farthest, "The reason of the scene is lost");
    const auto files = fx::plan(q, {.hiding = "No files"});
    require(files.noHiding == std::string_view("No files") && files.picks && !files.hiding && files.farthest, "The reason of the files is lost");
}

// Every limit at its edge, and one below it. The two reasons are the same words on every graphics API.
void limits() {
    struct Edge {
        std::uint64_t fx::Limits::*limit;
        std::uint64_t clusters, hiding; // The least that each can do with. 0: it does not matter.
    };
    const Edge edges[]{
        {&fx::Limits::buffers, 8, 4},
        {&fx::Limits::tables, 4, 0},
        {&fx::Limits::constants, sizeof(clusters::Constants), 0},
        {&fx::Limits::binding, 12ull * clusters::Room::LEAST, 0},
        {&fx::Limits::groups, 32768, hidden::COMMANDS},
        {&fx::Limits::invocations, 128, 0},
        {&fx::Limits::streams, 0, 4},
        {&fx::Limits::attributes, 0, 9},
    };
    const std::string_view words = "This device allows too few resources for a compute shader";
    for (const auto& [limit, geometry, objects] : edges)
        for (const auto most : {geometry, objects, std::uint64_t(0)})
            for (const std::uint64_t less : {0, 1}) {
                if (most < less)
                    continue;
                fx::Abilities can;
                can.limits.*limit = most - less;
                const auto p = fx::plan(full(), can);
                require(p.picks == (most - less >= geometry) && p.hiding == (most - less >= objects), "A limit is not where it should be");
                require((p.picks ? !p.noClusters : p.noClusters == words) && (p.hiding ? !p.noHiding : p.noHiding == words),
                        "A device that cannot has no reason, or one that can has");
            }
}

void views() {
    auto q = full();
    q.alternateRaster = RasterProfile{4, 256};
    const auto pair = fx::plan(q, {});
    require(pair.draws(1) && pair.draws(4) && !pair.draws(0), "The second raster profile is missing");
    q.alternateRaster = RasterProfile{1, 256};
    require(!fx::plan(q, {}).samples[1], "Two profiles with the same samples count twice");
    q.alternateRaster = RasterProfile{4, 256}, q.upscale = Upscale{};
    const auto scaled = fx::plan(q, {});
    require(!scaled.draws(4) && scaled.history, "An upscaler needs history, and one profile at a time");
    q.photometric = false;
    require(!fx::plan(q, {}).history, "A plain picture keeps no history for an upscaler");
}

// What each effect asks of the depth of a camera. An adapter makes its images and passes for all that are on.
void depths() {
    struct Reader {
        const char* name;
        void (*on)(Quality&, fx::Abilities&);
        bool before, first, after, resumes;
    };
    constexpr Reader readers[]{
        {"hidden objects", [](Quality& q, fx::Abilities&) { q.occlusionCulling = true; }, true, true, false, false},
        {"clusters", [](Quality& q, fx::Abilities&) { q.virtualGeometry = 256; }, false, true, false, false},
        {"contact shadows", [](Quality& q, fx::Abilities&) { q.contactShadows = true; }, true, true, false, false},
        {"light points", [](Quality& q, fx::Abilities&) { q.diffuseGrid = true; }, true, true, false, false},
        {"shadow rays", [](Quality& q, fx::Abilities& can) { q.rayShadows = can.rayShadows = true; }, true, true, false, false},
        {"ambient occlusion", [](Quality& q, fx::Abilities&) { q.ambientOcclusion = true; }, true, true, true, false}, // With points.
        {"smoke", [](Quality& q, fx::Abilities&) { q.volumes = 64; }, false, false, true, true},
        {"open sky", [](Quality& q, fx::Abilities&) { q.openSky = true; }, false, false, true, true},
        {"glass", [](Quality& q, fx::Abilities&) { q.lobes = true; }, false, false, false, true},
        {"a shader that looks behind", [](Quality&, fx::Abilities& can) { can.seeing = true; }, false, false, true, true},
        {"upscaling", [](Quality& q, fx::Abilities& can) { q.upscale = Upscale{}, can.upscales = true; }, false, false, true, false},
    };
    for (unsigned set = 0; set < 1u << std::size(readers); ++set) {
        Quality q;
        q.photometric = true, q.occlusionCulling = false, q.virtualGeometry = 0, q.tracing = Tracing::raster;
        fx::Abilities can;
        Reader sum{};
        for (unsigned i = 0; i < std::size(readers); ++i)
            if (const auto& one = readers[i]; set >> i & 1) {
                one.on(q, can);
                sum.before |= one.before, sum.first |= one.first, sum.after |= one.after, sum.resumes |= one.resumes;
                sum.name = one.name;
            }
        const auto p = fx::plan(q, can);
        if (p.depthBefore != sum.before || p.depthFirst != sum.first || p.depthAfter != sum.after || p.resumes != sum.resumes)
            throw std::runtime_error(std::string("The depth of a camera does not fit ") + (sum.name ? sum.name : "a pipeline without effects"));
    }
    Quality q;
    q.photometric = q.rayShadows = true, q.occlusionCulling = false, q.virtualGeometry = 0;
    require(!fx::plan(q, {}).depthFirst, "A card without rays draws the depth first for them");
}
} // namespace

int main() try {
    settings();
    abilities();
    limits();
    views();
    depths();
    std::cout << "Effects follow the settings, the scene, the files and the limits of a device\n";
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
