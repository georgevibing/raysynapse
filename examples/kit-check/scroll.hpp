// SPDX-License-Identifier: MIT
#pragma once
// Compare cached sun tiles with a fresh draw of all the mapped tiles in kit-check --scroll.
// Keep the same receiver coverage on both sides. Test the original cascade fallback too,
// across motion, cuts, FOV/zoom, slight sun movement, object appear/disappear/move-stop, thin fence,
// cutout leaves, streaming clusters (in-view and off-camera), resize, page-size change, cluster detail
// change, max pool, fog with a mover, saved static depth (movingShadows), and a 90-degree corner on a
// 128^2 map. On Windows a separate setup check verifies missing page-ps.dxil throws cleanly.
#include "baked.hpp"

#include <raysynapse/assets/pages.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/sun-tiles.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/stage/stage.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#ifndef __EMSCRIPTEN__
#include <process.h>
#endif

namespace scrollcheck {
using namespace raysynapse;
using bakedcheck::width, bakedcheck::height;

struct Check {
    enum class Kind {
        slowPan,
        quickTurn,
        upDown,
        cut,
        fovChange,
        zoom,
        sunMove,
        appear,
        disappear,
        moveInside,
        moveEdge,
        thinFence,
        cutoutLeaves,
        streamMove,
        streamOffcam,
        resize,
        pageSize,
        clusterDetail,
        clusterOff,
        maxPool,
        fogMover,
        movingShadows,
        corner90Min,
    };
    struct StateSnap {
        bool captured = false, sunTiles = false;
        float sunBlend = 0;
        std::uint64_t used = 0;
        unsigned waiting = 0, failed = 0, draws = 0, clusters = 0, triangles = 0;
        float coarser = 1.f, coarserShadows = 1.f;
        bool full = false;
        uint32_t shadowUpdates = 0, shadowHits = 0, requested = 0, fallbacks = 0, kept = 0;
    };
    struct Shot {
        std::string name;
        Kind kind;
        bool whole = false; // False: run sequence with scrolling; true: redraw same frame whole.
        int frames = 10;    // Target frameIndex to reach for this checkpoint.
        bool mid = false;   // True: keep scenario alive for a subsequent checkpoint.
        bool usesClusters = false;
        bool expectsUpdate = true;
        bool timedOut = false;
        StateSnap state{};
    };
    struct MissingShaderResult {
        bool ran = false;
        bool passed = false;
        bool threw = false;
        bool recovered = false;
        std::string diagnostic;
    };

    std::vector<Shot> shots;
    std::filesystem::path shaders, models, pages;
    bool debug = false;
    std::string canvas;
    materials::Environment light =
        materials::bakeEnvironment(64, 32, std::vector<glm::vec3>(64 * 32, {.42f, .48f, .58f}), 32, 64);
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::unique_ptr<stage::Stage> place;
    stage::Model pillarModel{}, boxModel{}, ringModel{}, crownModel{};
    stage::Object extraObj{}, movingObj{}, vanishObj{};
    unsigned movingDrawId = UINT32_MAX;
    bool hasExtra = false, hasVanish = false, movingActive = false;
    int frameIndex = 0;
    int streamSettled = 0;
    std::uint64_t lastStreamUsed = 0;
    bool scenarioReady = false;
    unsigned holds = 0;
    bool clusterDisabled = false;
    float clusterDetailVal = 1.f;
    unsigned currentW = width, currentH = height;
    MissingShaderResult missingShader{};

    struct ScrollPolicy : stage::Policy {
        float detailErr = 1.f;
        bool disableClusters = false;
        bool clearLevels = false;
        unsigned moveId = UINT32_MAX;
        bool moveFlag = false;
        ScrollPolicy(const stage::Policy& base, float err, bool off, bool noLevels, unsigned mid, bool moving)
            : Policy(base), detailErr(err), disableClusters(off), clearLevels(noLevels), moveId(mid), moveFlag(moving) {}
        void configure(unsigned id, const render::Material& material, render::DrawStyle& style) const {
            Policy::configure(id, material, style);
            if (id == moveId && moveFlag)
                style.moves = true;
            if (style.clusters != render::clusters::NONE) {
                if (clearLevels)
                    style.levels = {};
                style.levelError = detailErr;
                style.clusterError = detailErr;
                if (disableClusters)
                    style.clusters = render::clusters::NONE;
            }
        }
    };

    static glm::mat4 at(glm::vec3 p, glm::vec3 s = {1, 1, 1}) {
        return glm::scale(glm::translate(glm::mat4(1), p), s);
    }

    stage::Model solid(render::Geometry geometry, render::Material material) {
        render::MeshBuilder b;
        (void)b.mesh(b.geometry(std::move(geometry)), b.material(std::move(material)), glm::mat4(1));
        return place->load(b.finish(), "solid");
    }

    stage::Model loadPack(const char* name, bool stream = false) {
        std::ifstream file(models / (std::string(name) + (stream ? "-s.pack" : ".pack")), std::ios::binary);
        const std::vector<char> bytes(std::istreambuf_iterator<char>(file), {});
        std::shared_ptr<render::clusters::Source> source;
        if (stream)
            source = assets::openPages(pages / (std::string(name) + ".pages"));
        return place->load(std::as_bytes(std::span(bytes)), name, std::move(source));
    }

    Check(std::filesystem::path shaderDir, std::filesystem::path modelDir, std::filesystem::path pageDir,
          bool validation, std::string target = "#view")
        : shaders(std::move(shaderDir)), models(std::move(modelDir)), pages(std::move(pageDir)),
          debug(validation), canvas(std::move(target)) {
        const auto addPair = [&](const char* name, Kind kind, int frames, bool mid = false,
                                 bool usesClusters = false, bool expectsUpdate = true) {
            shots.push_back({std::string(name) + "-scroll", kind, false, frames, mid, usesClusters, expectsUpdate});
            shots.push_back({std::string(name) + "-whole", kind, true, frames, mid, usesClusters, expectsUpdate});
        };
        // Core motion & projection scenarios (with both transition and settled checkpoints).
        addPair("slow-pan", Kind::slowPan, 14);
        addPair("quick-turn", Kind::quickTurn, 10);
        addPair("up-down", Kind::upDown, 12);
        addPair("cut-step", Kind::cut, 7, true);
        addPair("cut-settled", Kind::cut, 11, false);
        addPair("fov-wide", Kind::fovChange, 6, true);
        addPair("fov-narrow", Kind::fovChange, 11, false);
        addPair("zoom-in", Kind::zoom, 11, true);
        addPair("zoom-out", Kind::zoom, 23, false);
        addPair("sun-tilt", Kind::sunMove, 7, true);
        addPair("sun-drift", Kind::sunMove, 11, false);
        addPair("appear-step", Kind::appear, 7, true);
        addPair("appear-settled", Kind::appear, 11, false);
        addPair("disappear-step", Kind::disappear, 7, true);
        addPair("disappear-settled", Kind::disappear, 11, false);
        addPair("move-inside-active", Kind::moveInside, 5, true);
        addPair("move-inside-stop", Kind::moveInside, 12, false);
        addPair("move-edge-active", Kind::moveEdge, 5, true);
        addPair("move-edge-stop", Kind::moveEdge, 12, false);
        addPair("thin-fence", Kind::thinFence, 12, false, true);
        addPair("cutout-leaves", Kind::cutoutLeaves, 12, false, true);
        addPair("stream-move", Kind::streamMove, 26, false, true);
        addPair("stream-offcam", Kind::streamOffcam, 10, false, true, false);
        addPair("resize-small", Kind::resize, 8, true);
        addPair("resize-back", Kind::resize, 13, false);
        addPair("page-size-256", Kind::pageSize, 8, true);
        addPair("page-size-512", Kind::pageSize, 13, false);
        addPair("cluster-detail", Kind::clusterDetail, 10, false, true);
        addPair("cluster-off", Kind::clusterOff, 10, false, false);
        addPair("max-pool", Kind::maxPool, 6);
        // Fog with mover, saved still depth (movingShadows), 90-deg corner on 128^2.
        addPair("fog-mover-step", Kind::fogMover, 5, true);
        addPair("fog-mover-end", Kind::fogMover, 9, false);
        addPair("moving-shadows-in", Kind::movingShadows, 6, true, true);
        addPair("moving-shadows-out", Kind::movingShadows, 10, true, true);
        addPair("moving-shadows-reenter", Kind::movingShadows, 15, false, true);
        addPair("corner-90-min", Kind::corner90Min, 5);
    }

    ~Check() { render::shadows::detail::ScrollAccess::forceFullRedrawForTest() = false; }

    void setup(Kind kind) {
        pipeline = nullptr;
        place = std::make_unique<stage::Stage>();
        extraObj = movingObj = vanishObj = {};
        movingDrawId = UINT32_MAX;
        hasExtra = hasVanish = movingActive = false;
        frameIndex = 0;
        streamSettled = 0;
        lastStreamUsed = 0;
        clusterDisabled = false;
        clusterDetailVal = 1.f;
        currentW = width;
        currentH = height;

        const auto paint = [](const char* name, glm::vec3 c) {
            render::Material m;
            m.name = name;
            m.base = glm::vec4(c, 1);
            m.roughness = .8f;
            return m;
        };

        const auto ground = solid(render::box(120, .2f, 120), paint("Ground", {.55f, .54f, .50f}));
        pillarModel = solid(render::box(.8f, 3.2f, .8f), paint("Pillar", {.55f, .32f, .24f}));
        boxModel = solid(render::box(1.4f, 1.4f, 1.4f), paint("Crate", {.32f, .46f, .58f}));

        if (kind == Kind::fogMover) {
            // Volumetric fog with +Y sun, elevated blocker inside fine XY, marked mover in coarse only.
            const auto blocker = solid(render::box(3.0f, .15f, 3.0f), paint("FogBlocker", {.45f, .32f, .24f}));
            (void)place->spawn(blocker, at({0.f, .2f, -7.2f}));
            const auto before = unsigned(place->scene().draws.size());
            movingObj = place->spawn(boxModel, at({8.5f, 0.f, -10.0f}));
            movingDrawId = before;
            movingActive = true;
        } else if (kind == Kind::corner90Min) {
            // 90-degree camera, 128^2 single cascade, visible top-right corner receiver + sunward blocker.
            const auto panel = solid(render::box(2.6f, 2.6f, .2f), paint("CornerRecv", {.62f, .60f, .56f}));
            const auto block = solid(render::box(1.2f, 1.2f, .3f), paint("CornerBlock", {.45f, .25f, .20f}));
            (void)place->spawn(ground, at({0, -1.f, -5}));
            (void)place->spawn(panel, at({9.8f, 8.8f, -9.85f}));
            (void)place->spawn(block, at({9.8f - .707f, 8.8f + .707f, -9.85f}));
            (void)place->spawn(panel, at({15.8f, 8.8f, -9.85f}));
            (void)place->spawn(block, at({15.8f - .707f, 8.8f + .707f, -9.85f}));
        } else if (kind == Kind::streamOffcam) {
            // The only clustered objects are static streamed casters behind the camera.
            (void)place->spawn(ground, at({0, -.1f, -10}));
            ringModel = loadPack("ring", true);
            crownModel = loadPack("crown", true);
            place->materials(ringModel)[0].base = {.55f, .32f, .22f, 1};
            place->materials(crownModel)[0].base = {.18f, .40f, .12f, 1};
            place->materials(crownModel)[0].doubleSided = true;
            // Strictly behind camera eye (z > 2.5) along sun direction so they cast large shadows onto visible ground.
            (void)place->spawn(ringModel, at({2.2f, 4.8f, 3.4f}, {1.6f, 1.6f, 1.6f}));
            (void)place->spawn(crownModel, at({3.2f, 5.2f, 4.0f}, {1.8f, 1.8f, 1.8f}));
        } else {
            (void)place->spawn(ground, at({0, -.1f, -20}));
            for (int row = 0; row < 5; ++row)
                for (int col = -3; col <= 3; ++col)
                    (void)place->spawn((row + col) & 1 ? pillarModel : boxModel,
                                       at({3.2f * float(col) + .5f * float(row % 2), (row + col) & 1 ? 1.6f : .7f,
                                           -4.5f - 5.f * float(row)}));
        }

        if (kind == Kind::disappear) {
            vanishObj = place->spawn(pillarModel, at({-.8f, 1.6f, -6.5f}));
            hasVanish = true;
        }
        if (kind == Kind::moveInside) {
            const auto before = unsigned(place->scene().draws.size());
            movingObj = place->spawn(boxModel, at({-2.0f, .7f, -6.0f}));
            movingDrawId = before;
            movingActive = true;
        }
        if (kind == Kind::moveEdge) {
            const auto before = unsigned(place->scene().draws.size());
            movingObj = place->spawn(boxModel, at({-1.5f, .7f, -10.0f}));
            movingDrawId = before;
            movingActive = true;
        }
        if (kind == Kind::movingShadows) {
            // Saved static depth + clustered ring + actor that enters, exits, and re-enters cascade 0.
            ringModel = loadPack("ring", false);
            place->materials(ringModel)[0].base = {.52f, .30f, .20f, 1};
            (void)place->spawn(ringModel, at({1.4f, .9f, -4.5f}, {.9f, .9f, .9f}));
            const auto before = unsigned(place->scene().draws.size());
            movingObj = place->spawn(boxModel, at({18.0f, .7f, -5.0f})); // Starts outside cascade 0.
            movingDrawId = before;
            movingActive = true;
        }
        if (kind == Kind::upDown) {
            const auto shelf = solid(render::box(8.f, .2f, 8.f), paint("Shelf", {.50f, .50f, .48f}));
            (void)place->spawn(shelf, at({0.f, -2.5f, -9.f}));
            (void)place->spawn(pillarModel, at({0.f, -1.2f, -9.f}));
        }
        if (kind == Kind::thinFence) {
            const auto slat = solid(render::box(.035f, 2.4f, .035f), paint("Fence", {.28f, .24f, .22f}));
            for (int k = -12; k <= 12; ++k)
                (void)place->spawn(slat, at({.35f * float(k), 1.2f, -5.5f}));
            const auto rail = solid(render::box(9.f, .04f, .04f), paint("Rail", {.28f, .24f, .22f}));
            (void)place->spawn(rail, at({0.f, .8f, -5.5f}));
            (void)place->spawn(rail, at({0.f, 1.8f, -5.5f}));
            ringModel = loadPack("ring", false);
            place->materials(ringModel)[0].base = {.55f, .35f, .22f, 1};
            (void)place->spawn(ringModel, at({1.4f, .8f, -4.2f}, {.7f, .7f, .7f}));
        }
        if (kind == Kind::cutoutLeaves) {
            auto holes = paint("CutoutPanel", {.22f, .48f, .18f});
            holes.shader = 0;
            holes.cutoff = .5f;
            holes.doubleSided = true;
            const auto leafPanel = solid(render::box(2.2f, 2.2f, .05f), holes);
            for (int k = -2; k <= 2; ++k)
                (void)place->spawn(leafPanel, at({2.1f * float(k), 1.4f, -6.0f}));
            crownModel = loadPack("crown", false);
            auto& mat = place->materials(crownModel)[0];
            mat.base = {.18f, .42f, .12f, .5f};
            mat.cutoff = .25f;
            mat.doubleSided = true;
            for (int k = -1; k <= 1; ++k)
                (void)place->spawn(crownModel, at({2.4f * float(k), .3f, -4.5f}, {.9f, .9f, .9f}));
        }
        if (kind == Kind::streamMove) {
            ringModel = loadPack("ring", true);
            crownModel = loadPack("crown", true);
            place->materials(ringModel)[0].base = {.55f, .32f, .22f, 1};
            place->materials(crownModel)[0].base = {.18f, .40f, .12f, 1};
            place->materials(crownModel)[0].doubleSided = true;
            for (int k = -2; k <= 2; ++k) {
                (void)place->spawn(ringModel, at({2.2f * float(k), .7f, -5.2f}, {.8f, .8f, .8f}));
                (void)place->spawn(crownModel, at({2.2f * float(k) + .8f, .2f, -8.5f}, {.9f, .9f, .9f}));
            }
        }
        if (kind == Kind::clusterDetail || kind == Kind::clusterOff) {
            ringModel = loadPack("ring", false);
            place->materials(ringModel)[0].base = {.52f, .30f, .20f, 1};
            for (int k = -1; k <= 1; ++k)
                (void)place->spawn(ringModel, at({2.6f * float(k), 1.4f, -5.2f}, {2.2f, 2.2f, 2.2f}));
            clusterDetailVal = 64.f;
        }

        gpu::Quality q{};
        q.photometric = true;
        q.environment = &light;
        q.shadowResolution = 128;
        if (kind == Kind::maxPool) {
            q.shadowPages = 256;
            q.sunCascades = 2;
            q.pageSize = 128;
            q.sunDistance = 30.f;
        } else if (kind == Kind::corner90Min) {
            q.sunCascades = 1;
            q.pageSize = 128;
            q.sunDistance = 30.f;
        } else if (kind == Kind::fogMover) {
            q.sunCascades = 2;
            q.pageSize = 512;
            q.sunDistance = 12.f;
            q.fogTile = 16;
        } else {
            q.sunCascades = 3;
            q.pageSize = 512;
            q.sunDistance = 40.f;
        }
        // Exercise high-density caching alongside the smaller cascade reservations.
        q.shadowPages = q.pageSize == 512 ? 192 : render::shadows::capacity(q.pageSize);
        if (kind == Kind::movingShadows)
            q.movingShadows = true;
        if (kind == Kind::cutoutLeaves)
            q.shaders = {"cut"};
        if (kind == Kind::thinFence || kind == Kind::cutoutLeaves || kind == Kind::streamMove ||
            kind == Kind::streamOffcam || kind == Kind::clusterDetail || kind == Kind::clusterOff ||
            kind == Kind::movingShadows)
            q.virtualGeometry = (kind == Kind::streamMove || kind == Kind::streamOffcam) ? 64u : 256u;

        gpu::Config cfg{};
        cfg.width = width;
        cfg.height = height;
        cfg.shaderDirectory = shaders;
        cfg.canvas = canvas.c_str();
        cfg.debug = debug;
        cfg.repeatable = true;
        pipeline = std::make_unique<gpu::Pipeline>(place->scene(), cfg, q);
        // Exercise reuse after warm-up as well as the cold paths. Allow browser
        // callbacks between holds, as we do for the recorded frames.
        holds = (kind == Kind::slowPan || kind == Kind::cut || kind == Kind::moveInside ||
                 kind == Kind::cutoutLeaves || kind == Kind::movingShadows) ? 76 : 0;
        scenarioReady = true;
    }

    StateSnap captureState() const {
        StateSnap s{};
        s.captured = true;
        const auto vg = pipeline->virtualGeometry();
        s.used = vg.used;
        s.waiting = vg.waiting;
        s.failed = vg.failed;
        s.draws = vg.draws;
        s.clusters = vg.clusters;
        s.triangles = vg.triangles;
        s.coarser = vg.coarser;
        s.coarserShadows = vg.coarserShadows;
        s.full = vg.full;
        const auto ss = pipeline->shadowStats();
        s.sunTiles = ss.sunTiles;
        s.sunBlend = ss.sunBlend;
        s.shadowUpdates = ss.updates;
        s.shadowHits = ss.hits;
        s.requested = ss.requests;
        s.fallbacks = ss.fallbacks;
        s.kept = ss.kept;
        return s;
    }

    void renderFrame(Kind kind, int i, bool wholeRedraw, bool stepScene) {
        gpu::Lighting l;
        l.direction = glm::normalize(glm::vec3(.48f, .64f, .34f));
        l.radiance = {3.6f, 3.3f, 2.9f};
        l.ambient = glm::vec3(0);
        l.clear = {.42f, .48f, .58f, 1};

        gpu::Effects e;
        e.extent = 40.f;
        e.indirect = e.bounceRadius = e.reflections = 0.f;
        e.samples = 1;

        glm::vec3 eye{-1.8f + .16f * float(i), 2.4f, 3.2f - .08f * float(i)};
        glm::vec3 lookDir = glm::normalize(glm::vec3(0.f, -.22f, -1.f));
        float fov = glm::radians(46.f);
        float nearClip = .1f, farClip = 150.f;
        bool cutFlag = (i == 0);

        switch (kind) {
        case Kind::slowPan:
            eye = {-2.2f + .11f * float(i), 2.4f, 3.5f - .06f * float(i)};
            break;
        case Kind::quickTurn: {
            const float yaw = i < 4 ? 0.f : .55f * float(i - 3);
            eye = {-1.2f + .08f * float(i), 2.5f, 3.0f};
            lookDir = glm::normalize(glm::vec3(std::sin(yaw) * .65f, -.22f, -std::cos(yaw)));
            break;
        }
        case Kind::upDown: {
            const float y = i < 6 ? 2.6f - .38f * float(i) : .32f + .60f * float(i - 6);
            eye = {-1.0f + .09f * float(i), y, 3.2f};
            lookDir = glm::normalize(glm::vec3(0.f, -.28f, -1.f));
            break;
        }
        case Kind::cut:
            if (i >= 6) {
                eye = {8.5f + .12f * float(i - 6), 3.1f, -6.0f - .08f * float(i - 6)};
                cutFlag = (i == 6);
            }
            break;
        case Kind::fovChange:
            if (i >= 5 && i < 9)
                fov = glm::radians(68.f);
            else if (i >= 9)
                fov = glm::radians(34.f);
            break;
        case Kind::zoom:
            fov = glm::radians(i < 12 ? 48.f - 1.0f * float(i) : 36.f + .9f * float(i - 12));
            eye = {-1.6f + .08f * float(i), 2.4f, 3.2f - .05f * float(i)};
            break;
        case Kind::sunMove:
            if (i == 6)
                l.direction = glm::normalize(l.direction + glm::vec3(9.e-7f, 0.f, 0.f)); // Finding #12 tiny tilt.
            else if (i >= 7)
                l.direction = glm::normalize(l.direction + glm::vec3(.025f * float(i - 6), 0.f, -.01f * float(i - 6)));
            break;
        case Kind::appear:
            if (i == 6 && stepScene && !hasExtra) {
                extraObj = place->spawn(pillarModel, at({.4f, 1.6f, -6.2f}));
                hasExtra = true;
            }
            break;
        case Kind::disappear:
            if (i == 6 && stepScene && hasVanish) {
                (void)place->remove(vanishObj);
                hasVanish = false;
            }
            break;
        case Kind::moveInside:
            if (stepScene) {
                if (i <= 5) {
                    (void)place->move(movingObj, at({-2.0f + .65f * float(i), .7f, -6.0f}));
                    movingActive = true;
                } else if (i == 6) {
                    movingActive = false;
                }
            }
            break;
        case Kind::moveEdge:
            if (stepScene) {
                if (i <= 5) {
                    (void)place->move(movingObj, at({-1.5f + .5f * float(i), .7f, -10.0f - .4f * float(i)}));
                    movingActive = true;
                } else if (i == 6) {
                    movingActive = false;
                }
            }
            break;
        case Kind::thinFence:
            eye = {-1.8f + .14f * float(i), 2.1f, 2.5f - .05f * float(i)};
            break;
        case Kind::cutoutLeaves:
            eye = {-1.5f + .13f * float(i), 2.2f, 2.8f - .05f * float(i)};
            break;
        case Kind::streamMove:
            eye = {-2.2f + .11f * float(i), 2.3f, 2.8f - .04f * float(i)};
            break;
        case Kind::streamOffcam:
            // Stationary camera with only off-camera streamed shadow casters; sun behind camera projects shadow ahead.
            l.direction = glm::normalize(glm::vec3(.45f, .70f, .55f));
            eye = {0.f, 2.0f, 2.0f};
            lookDir = glm::normalize(glm::vec3(0.f, -.25f, -1.f));
            break;
        case Kind::resize:
            if (stepScene) {
                if (i == 5 && (currentW != 640 || currentH != 360)) {
                    currentW = 640;
                    currentH = 360;
                    pipeline->resize(currentW, currentH);
                } else if (i == 9 && (currentW != width || currentH != height)) {
                    currentW = width;
                    currentH = height;
                    pipeline->resize(currentW, currentH);
                }
            }
            break;
        case Kind::pageSize:
            if (stepScene) {
                if (i == 5)
                    pipeline->selectRaster(pipeline->rasterProfile(), 3, 40.f, 256);
                else if (i == 9)
                    pipeline->selectRaster(pipeline->rasterProfile(), 3, 40.f, 512);
            }
            break;
        case Kind::clusterDetail:
            if (i >= 9)
                clusterDetailVal = .1f;
            eye = {-1.2f + .04f * float(i), 2.2f, 2.6f};
            break;
        case Kind::clusterOff:
            if (i >= 9)
                clusterDisabled = true;
            eye = {-1.2f + .04f * float(i), 2.2f, 2.6f};
            break;
        case Kind::maxPool:
            eye = {-1.0f + .12f * float(i), 2.4f, 3.0f};
            break;
        case Kind::fogMover:
            // Volumetric fog, +Y sun, camera steps down and sideways while mover moves in coarse cascade.
            l.direction = {0.f, 1.f, 0.f};
            e.fog.extinction = .06f;
            fov = glm::radians(90.f);
            nearClip = 1.f;
            farClip = 12.f;
            if (i < 4)
                eye = {0.f, 0.f, 0.f};
            else
                eye = {.04f * float(i - 3), -3.2f, 0.f};
            lookDir = {0.f, 0.f, -1.f};
            if (stepScene)
                (void)place->move(movingObj, at({8.5f + .2f * float(i), 0.f, -10.0f}));
            break;
        case Kind::movingShadows:
            // Saved static depth with actor entering (3..5), exiting (6..9), re-entering (10..12), exiting (13..14).
            eye = {-1.2f + .06f * float(i), 2.3f, 2.8f};
            if (stepScene) {
                float xPos = 18.0f;
                if (i >= 3 && i <= 5)
                    xPos = -.6f + .4f * float(i - 3);
                else if (i >= 10 && i <= 12)
                    xPos = -.4f + .3f * float(i - 10);
                (void)place->move(movingObj, at({xPos, .7f, -4.5f}));
            }
            break;
        case Kind::corner90Min:
            // Zoom from 94 deg to 90 deg at 128^2 single cascade with visible corner receivers.
            l.direction = glm::normalize(glm::vec3(-1.f, 1.f, 0.f));
            eye = {.08f, .08f, 0.f};
            lookDir = {0.f, 0.f, -1.f};
            fov = glm::radians(i < 3 ? 94.f : 90.f);
            nearClip = 1.f;
            farClip = 10.f;
            break;
        }

        if (stepScene) {
            place->update(1.f / 60.f);
            (void)place->sync(*pipeline);
        }

        render::ViewInput view{};
        view.camera = {eye, lookDir, fov, float(currentW) / float(currentH), nearClip, farClip};
        view.width = currentW;
        view.height = currentH;
        view.time = .5f + float(i) / 60.f;
        view.sampling = render::Sampling::single;
        view.jitter = false;
        view.cut = cutFlag;

        render::shadows::detail::ScrollAccess::forceFullRedrawForTest() = wholeRedraw;
        try {
            const bool custom = kind == Kind::clusterDetail || kind == Kind::clusterOff ||
                                kind == Kind::moveInside || kind == Kind::moveEdge ||
                                kind == Kind::fogMover || kind == Kind::movingShadows;
            if (custom) {
                const bool clearLevels = (kind == Kind::clusterDetail || kind == Kind::clusterOff);
                const ScrollPolicy policy(place->policy(), clusterDetailVal, clusterDisabled, clearLevels,
                                          movingDrawId, movingActive);
                pipeline->draw(view, l, e, policy);
            } else {
                pipeline->draw(view, l, e, place->policy());
            }
        } catch (...) {
            render::shadows::detail::ScrollAccess::forceFullRedrawForTest() = false;
            throw;
        }
        render::shadows::detail::ScrollAccess::forceFullRedrawForTest() = false;
    }

    // Returns true while more frames remain in this shot (so WebGPU yields for async page fetches).
    bool draw(std::size_t index) {
        auto& shot = shots.at(index);
        const bool streaming = (shot.kind == Kind::streamMove || shot.kind == Kind::streamOffcam);
        if (!scenarioReady)
            setup(shot.kind);
        if (holds) {
            renderFrame(shot.kind, 0, false, true);
            --holds;
            if (pipeline->shadowStats().sunBlend == 1.f)
                holds = 0;
            return true;
        }
        if (shot.whole) {
            if (streaming) {
                renderFrame(shot.kind, shot.frames - 1, true, false);
                shot.state = captureState();
                scenarioReady = false;
                return false;
            }
            const bool last = (frameIndex + 1 >= shot.frames);
            renderFrame(shot.kind, frameIndex, last, true);
            ++frameIndex;
            if (!last)
                return true;
            shot.state = captureState();
            scenarioReady = false;
            return false;
        }
        // Keep the entire move, then hold its endpoint while asynchronous pages arrive.
        renderFrame(shot.kind, streaming ? (std::min)(frameIndex, shot.frames - 1) : frameIndex, false, true);
        ++frameIndex;
        if (streaming) {
            const auto st = pipeline->virtualGeometry();
            const bool stable = (st.waiting == 0 && st.failed == 0 && st.used > 0 && st.used == lastStreamUsed);
            streamSettled = stable ? streamSettled + 1 : 0;
            lastStreamUsed = st.used;
            constexpr int MAX_STREAM_FRAMES = 120;
            const bool ready = frameIndex >= shot.frames && streamSettled >= 12 && pipeline->shadowStats().sunBlend == 1.f;
            if (!ready && frameIndex < MAX_STREAM_FRAMES)
                return true;
            shot.timedOut = !ready;
            shot.state = captureState();
            return false;
        }
        if (frameIndex < shot.frames)
            return true;
        shot.state = captureState();
        scenarioReady = false;
        return false;
    }

    // Separate Windows negative test: atomically creates a unique scratch shader
    // folder without page-ps.dxil, requires Pipeline construction to throw naming that file,
    // then constructs and renders with the intact directory and removes only the owned scratch folder.
    void runMissingShaderCheck() {
#ifndef __EMSCRIPTEN__
        missingShader.ran = true;
        pipeline = nullptr;
        std::filesystem::path ownedDir;
        const auto baseTmp = shaders.parent_path();
        const auto pid = unsigned(_getpid());
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned attempt = 0; attempt < 64; ++attempt) {
            const auto candidate = baseTmp / ("rs-kit-scroll-" + std::to_string(pid) + "-" +
                                              std::to_string(tick) + "-" + std::to_string(attempt));
            std::error_code ec;
            if (std::filesystem::create_directory(candidate, ec) && !ec) {
                ownedDir = candidate;
                break;
            }
        }
        if (ownedDir.empty()) {
            missingShader.diagnostic = "Failed to atomically create unique temporary shader directory";
            return;
        }
        struct Cleanup {
            std::filesystem::path dir;
            std::vector<std::filesystem::path> files;
            ~Cleanup() {
                std::error_code ec;
                for (const auto& file : files)
                    std::filesystem::remove(file, ec);
                std::filesystem::remove(dir, ec);
            }
        } cleanup{ownedDir, {}};

        for (const auto& entry : std::filesystem::directory_iterator(shaders)) {
            if (!entry.is_regular_file())
                continue;
            if (entry.path().filename() == "page-ps.dxil")
                continue;
            auto file = ownedDir / entry.path().filename();
            if (std::filesystem::copy_file(entry.path(), file))
                cleanup.files.push_back(file);
        }

        place = std::make_unique<stage::Stage>();
        render::Material m;
        m.name = "Ground";
        m.base = {.5f, .5f, .5f, 1};
        (void)place->spawn(solid(render::box(20, .2f, 20), m), at({0, -.1f, -5}));

        gpu::Quality q{};
        q.photometric = true;
        q.environment = &light;
        q.shadowResolution = 128;
        q.sunCascades = 3;
        q.pageSize = 512;
        q.sunDistance = 40.f;
        q.shadowPages = 192;

        gpu::Config badCfg{};
        badCfg.width = width;
        badCfg.height = height;
        badCfg.shaderDirectory = ownedDir;
        badCfg.canvas = canvas.c_str();
        badCfg.debug = debug;
        badCfg.repeatable = true;
        try {
            auto badPipe = std::make_unique<gpu::Pipeline>(place->scene(), badCfg, q);
            missingShader.threw = false;
            missingShader.passed = false;
            missingShader.diagnostic = "Pipeline constructed without page-ps.dxil";
        } catch (const std::exception& e) {
            missingShader.threw = true;
            missingShader.diagnostic = e.what();
            missingShader.passed = missingShader.diagnostic.find("page-ps") != std::string::npos;
        }

        // Verify recovery with intact shader directory.
        gpu::Config okCfg = badCfg;
        okCfg.shaderDirectory = shaders;
        pipeline = std::make_unique<gpu::Pipeline>(place->scene(), okCfg, q);
        gpu::Lighting l;
        l.direction = glm::normalize(glm::vec3(.48f, .64f, .34f));
        l.radiance = {3.6f, 3.3f, 2.9f};
        l.clear = {.42f, .48f, .58f, 1};
        gpu::Effects e;
        e.extent = 40.f;
        e.indirect = e.bounceRadius = e.reflections = 0.f;
        render::ViewInput view{};
        view.camera = {{0, 2, 3}, glm::normalize(glm::vec3(0, -.2f, -1)), glm::radians(46.f),
                       float(width) / float(height), .1f, 100.f};
        view.width = width;
        view.height = height;
        view.sampling = render::Sampling::single;
        view.jitter = false;
        view.cut = true;
        pipeline->draw(view, l, e, place->policy());
        missingShader.recovered = true;
#endif
    }

    static std::string escapeJson(const std::string& in) {
        std::string out;
        out.reserve(in.size() + 8);
        for (char c : in) {
            if (c == '\\')
                out += "\\\\";
            else if (c == '"')
                out += "\\\"";
            else if (c == '\n')
                out += "\\n";
            else if (c == '\r')
                out += "\\r";
            else
                out += c;
        }
        return out;
    }

    static std::string snapJson(const StateSnap& s) {
        std::ostringstream os;
        os << "{\"captured\":" << (s.captured ? "true" : "false")
           << ",\"used\":" << s.used
           << ",\"waiting\":" << s.waiting
           << ",\"failed\":" << s.failed
           << ",\"draws\":" << s.draws
           << ",\"clusters\":" << s.clusters
           << ",\"triangles\":" << s.triangles
           << ",\"coarser\":" << s.coarser
           << ",\"coarserShadows\":" << s.coarserShadows
           << ",\"full\":" << (s.full ? "true" : "false")
           << ",\"sunBlend\":" << s.sunBlend
           << ",\"sunTiles\":" << (s.sunTiles ? "true" : "false")
           << ",\"shadowUpdates\":" << s.shadowUpdates
           << ",\"requested\":" << s.requested << ",\"fallbacks\":" << s.fallbacks
           << ",\"kept\":" << s.kept << ",\"shadowHits\":" << s.shadowHits << "}";
        return os.str();
    }

    std::string describe() const {
        std::string json = "{\"shots\":[";
        for (std::size_t i = 0; i < shots.size(); ++i)
            json += (i ? "," : "") + std::string("\"") + shots[i].name + "\"";
        json += "],\"pairs\":[";
        for (std::size_t i = 0; i + 1 < shots.size(); i += 2) {
            const auto& sc = shots[i];
            const auto& wh = shots[i + 1];
            const auto label = sc.name.substr(0, sc.name.size() - 7);
            json += (i ? "," : "") + std::string("{\"name\":\"") + label + "\",\"scroll\":\"" + sc.name +
                    "\",\"whole\":\"" + wh.name + "\",\"usesClusters\":" + (sc.usesClusters ? "true" : "false") +
                    ",\"expectsUpdate\":" + (sc.expectsUpdate ? "true" : "false") +
                    ",\"timedOut\":" + (sc.timedOut ? "true" : "false") +
                    ",\"scrollState\":" + snapJson(sc.state) +
                    ",\"wholeState\":" + snapJson(wh.state) + "}";
        }
        json += "]";
        if (missingShader.ran) {
            json += ",\"missingShader\":{\"passed\":" + std::string(missingShader.passed ? "true" : "false") +
                    ",\"threw\":" + (missingShader.threw ? "true" : "false") +
                    ",\"recovered\":" + (missingShader.recovered ? "true" : "false") +
                    ",\"diagnostic\":\"" + escapeJson(missingShader.diagnostic) + "\"}";
        }
        json += "}\n";
        return json;
    }
};
} // namespace scrollcheck
