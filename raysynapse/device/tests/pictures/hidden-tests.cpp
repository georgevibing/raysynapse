// SPDX-License-Identifier: MIT
// A two-triangle wall covers one of two banks of squares. Both banks
// share one 512-triangle mesh. Alternating copies span three mask words.
#include "cluster-panel.hpp"
#include <array>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {
namespace render = raysynapse::render;
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;
constexpr unsigned side = 16, triangles = 2 * side * side;
constexpr float unit = 3.f / 128, nearUnit = 2.4f / 128, wallUnit = 2.75f / 128, panelUnit = 3.2f / 128;

struct Colours : render::ScenePolicy {
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        if (id)
            style.base = id % 2 ? glm::vec4(0, 1, 0, 1) : glm::vec4(0, 0, 1, 1);
    }
};

struct LitColours : render::ScenePolicy {
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        if (id >= 1 && id <= 64)
            style.base = id % 2 ? glm::vec4(.25f, .85f, .25f, 1) : glm::vec4(.25f, .4f, .85f, 1);
    }
};

render::Scene banks() {
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials = {{.name = "wall", .base = {1, 0, 0, 1}, .unlit = true},
                       {.name = "tile", .unlit = true}};
    scene.nodes.resize(1);
    scene.draws.resize(1);
    auto& wall = scene.nodes.front().local;
    wall[0][0] = 28 * nearUnit;
    wall[1][1] = 47 * nearUnit;
    wall[3] = {-42 * nearUnit, 0, .6f, 1};
    const unsigned start = unsigned(scene.vertices.size()), first = unsigned(scene.indices.size());
    for (unsigned y = 0; y <= side; ++y) {
        for (unsigned x = 0; x <= side; ++x) {
            const glm::vec2 uv{float(x) / side, float(y) / side};
            scene.vertices.push_back(
                {{2 * uv.x - 1, 2 * uv.y - 1, 0}, {0, 0, 1}, uv, {1, 0, 0, 1}, glm::vec4(1)});
            if (x != side && y != side) {
                const auto a = start + y * (side + 1) + x, b = a + side + 1;
                scene.indices.insert(scene.indices.end(), {a, a + 1, b + 1, a, b + 1, b});
            }
        }
    }
    for (unsigned i = 0; i < 64; ++i) {
        const auto tile = i / 2;
        const float x = float((i % 2 ? 126 : 42) + (tile % 4) * 8);
        const float y = float(29 + (tile / 4) * 10);
        glm::mat4 transform(1);
        transform[0][0] = transform[1][1] = 3 * unit;
        transform[3] = {(x - 96) * unit, (64 - y) * unit, 0, 1};
        scene.nodes.push_back({"tile", -1, transform});
        scene.draws.push_back({i + 1, 1, first, 3 * triangles, {-1, -1, 0}, {1, 1, 0}});
    }
    scene.updateWorld();
    return scene;
}

void check(const gpu::Config& config, const fs::path& output, unsigned samples, bool enabled) {
    auto scene = banks();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .reversedDepth = samples == 4,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 0,
                            .occlusionCulling = enabled,
                            .sunCache = false});
    pipeline.setSunCascades(1, 5);
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const std::string profile = "hidden-" + std::to_string(samples) + (enabled ? "-on-" : "-off-");
    const auto draw = [&](const char* name) {
        gpu::test::nextFrame();
        pipeline.draw(view, light, effects, Colours{});
        if (name)
            pipeline.capture(output / (profile + name + ".png"));
    };
    draw("cold");
    // Let each backend collect an earlier submission before reading counts.
    for (unsigned i = 0; i < 4; ++i)
        draw(nullptr);
    draw("warm");
    const auto state = pipeline.occlusionCulling();
    std::printf("%s on %s: %u tested, %u hidden, %u triangles, %llu bytes, %s\n", profile.c_str(),
                pipeline.adapter().c_str(), state.tested, state.hidden, state.triangles,
                static_cast<unsigned long long>(state.bytes), state.reason.c_str());
    if (enabled) {
        if (state.technique != gpu::CullingTechnique::occlusion || !state.reason.empty() || !state.bytes ||
            state.tested != 64 || state.hidden != 32 || state.triangles != 32 * triangles)
            throw std::runtime_error("Expected 32 of 64 tiles hidden by the left wall");
    } else if (state.technique != gpu::CullingTechnique::view || state.reason.empty() || state.tested ||
               state.hidden || state.triangles)
        throw std::runtime_error("Expected view-only visibility with culling disabled");
    // The second round must draw the previously hidden tiles immediately.
    auto& wall = scene.nodes[0];
    wall.local[3].x = 42 * nearUnit;
    scene.updateWorld();
    draw("move");
    draw("hold");
    wall.visible = false;
    scene.updateWorld();
    draw("clear");
    wall.visible = true;
    wall.local[3].x = -42 * nearUnit;
    scene.updateWorld();
    draw("restored");
}

// One pipeline with the test, without it and with it again. Counting the surfaces
// of each pixel turns the test off, so the tiles behind the wall show in the count.
void checkSwitch(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = banks();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .reversedDepth = samples == 4,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 0,
                            .occlusionCulling = true,
                            .layerInspection = true,
                            .sunCache = false});
    pipeline.setSunCascades(1, 5);
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto prefix = "hidden-" + std::to_string(samples) + "-switch-";
    const auto draw = [&](const char* step, bool enabled) {
        effects.finish.debug = enabled ? 0 : gpu::Finish::layers;
        // The counts of a frame come back with a later one.
        for (unsigned i = 0; i < 6; ++i) {
            gpu::test::nextFrame();
            pipeline.draw(view, light, effects, Colours{});
        }
        const auto state = pipeline.occlusionCulling();
        if (enabled ? state.technique != gpu::CullingTechnique::occlusion || !state.reason.empty() ||
                          state.tested != 64 || state.hidden != 32 || state.triangles != 32 * triangles
                    : state.technique != gpu::CullingTechnique::view || state.reason.empty())
            throw std::runtime_error("Unexpected culling state in " + prefix + step + " " + state.reason);
        pipeline.capture(output / (prefix + step + ".png"));
        std::printf("State visibility %s %s%s: %u tested, %u hidden, %u triangles, %s\n", step, prefix.c_str(), step,
                    enabled ? state.tested : 0, enabled ? state.hidden : 0, enabled ? state.triangles : 0,
                    enabled ? "occlusion" : state.reason.c_str());
    };
    draw("on", true);
    draw("off", false);
    draw("again", true);
}

// A clustered panel stands behind each bank. The test of the tiles and the one of the clusters read the same depth
// pyramid, so the wall hides a bank and its panel together, and both come back in the frame in which it leaves them.
struct Beside : Colours {
    bool clustered = true;
    void configure(unsigned id, const render::Material& material, render::DrawStyle& style) const {
        Colours::configure(id, material, style);
        if (id <= 64)
            return;
        style.base = glm::vec4(.5f, .5f, .5f, 1);
        style.clusters = clustered ? 0u : render::clusters::NONE;
        style.clusterError = .1f;
    }
};

void checkBeside(const gpu::Config& config, const fs::path& output, unsigned samples) {
    auto scene = banks();
    // So many triangles that a browser tests them in every frame. See hidden::COST.
    constexpr unsigned copies = 4;
    const std::vector grid(scene.indices.begin() + scene.draws[1].firstIndex, scene.indices.end());
    for (unsigned i = 1; i < copies; ++i)
        scene.indices.insert(scene.indices.end(), grid.begin(), grid.end());
    for (auto& draw : std::span(scene.draws).subspan(1))
        draw.indexCount *= copies;
    scene.materials.push_back({.name = "panel", .unlit = true});
    scene.clusters.draws.assign(scene.draws.size(), render::clusters::NONE);
    scene.clusters.meshes = {gpu::test::clusterPanel()};
    for (const float x : {54.f, 138.f}) {
        glm::mat4 transform(1);
        transform[0][0] = transform[1][1] = transform[2][2] = 8 * panelUnit; // The largest scale sizes its sphere.
        transform[3] = {(x - 96) * panelUnit, 0, -.2f, 1};
        scene.draws.push_back({unsigned(scene.nodes.size()), 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
        scene.nodes.push_back({"panel", -1, transform});
        scene.clusters.draws.push_back(0);
    }
    scene.updateWorld();
    // A view with so few hidden clusters looks for them in some frames only. Here every frame does.
    gpu::clusters::Second::rest = 1;
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .sceneSamples = samples,
                            .photometric = true,
                            .reversedDepth = samples == 4,
                            .shadowPages = 1,
                            .pageSize = 256,
                            .virtualGeometry = 8,
                            .occlusionCulling = true,
                            .layerInspection = true,
                            .sunCache = false});
    pipeline.setSunCascades(1, 5);
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    Beside policy;
    const auto prefix = "hidden-" + std::to_string(samples) + "-beside-";
    const auto frame = [&] {
        gpu::test::nextFrame();
        pipeline.draw(view, light, effects, policy);
    };
    const auto show = [&](const char* name) { pipeline.capture(output / (prefix + name + ".png")); };
    // What the wall hides, once the counts of these frames are back.
    const auto settle = [&](const char* name) {
        // A browser answers later whether there is memory for either, and a busy graphics card counts later.
        const auto coming = [&] {
            const auto state = pipeline.occlusionCulling();
            const bool waits = !effects.finish.debug && (state.technique != gpu::CullingTechnique::occlusion || !state.tested);
            return waits || gpu::test::clustersComing(pipeline);
        };
        frame();
        for (unsigned i = 0; i < 600 && coming(); ++i)
            frame();
        for (unsigned i = 0; i < 8; ++i)
            frame();
        const auto state = pipeline.occlusionCulling();
        const auto g = pipeline.virtualGeometry();
        std::printf("%s%s: %u tested, %u hidden, %u triangles, %s. %u cluster draws, %u clusters, %s\n", prefix.c_str(), name,
                    state.tested, state.hidden, state.triangles, state.reason.c_str(), g.draws, g.clusters, g.reason.c_str());
        const bool tests = !effects.finish.debug, clustered = tests && policy.clustered;
        if (tests ? state.technique != gpu::CullingTechnique::occlusion || !state.reason.empty() || state.tested != 64 ||
                        state.hidden != 32 || state.triangles != 32 * copies * triangles
                  : state.technique != gpu::CullingTechnique::view)
            throw std::runtime_error("Unexpected test of the tiles in " + prefix + name + " " + state.reason);
        if (clustered && (g.technique != gpu::GeometryTechnique::clusters || g.draws != 2 || g.clusters != 1))
            throw std::runtime_error("Expected one of two clustered panels behind the wall in " + prefix + name + " " + g.reason);
        show(name);
    };
    settle("on");
    policy.clustered = false;
    settle("plain");
    policy.clustered = true;
    effects.finish.debug = gpu::Finish::layers;
    settle("layers");
    effects.finish.debug = 0;
    settle("again");
    auto& wall = scene.nodes[0];
    wall.local[3].x = 42 * nearUnit;
    scene.updateWorld();
    frame();
    show("move");
    wall.visible = false;
    scene.updateWorld();
    frame();
    show("clear");
}

render::Scene litBanks() {
    auto scene = banks();
    scene.materials[0] = {.name = "wall", .base = {.85f, .25f, .25f, 1}};
    scene.materials[1] = {.name = "tile", .base = {.8f, .8f, .8f, 1}};
    scene.materials.push_back({.name = "backdrop", .base = {.75f, .75f, .75f, 1}});
    auto& wall = scene.nodes.front().local;
    wall[0][0] = 28 * wallUnit;
    wall[1][1] = 47 * wallUnit;
    wall[3] = {-42 * wallUnit, 0, .25f, 1};
    glm::mat4 back(1);
    back[0][0] = 2.6f;
    back[1][1] = 1.8f;
    back[3] = {0, 0, -.18f, 1};
    const unsigned backdrop = unsigned(scene.nodes.size());
    scene.nodes.push_back({"backdrop", -1, back});
    scene.draws.push_back({backdrop, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    return scene;
}

bool hasAmbientOcclusionShaders(const fs::path& dir, unsigned samples) {
    const std::string ext = fs::exists(dir / "scene-vs.spv")    ? ".spv"
                            : fs::exists(dir / "scene-vs.dxil") ? ".dxil"
                            : fs::exists(dir / "scene-vs.wgsl") ? ".wgsl"
                                                                : "";
    if (ext.empty())
        return false;
    const std::string four = samples == 4 ? "4" : "";
    const std::array<std::string, 6> needed{
        "physical-occlusion-center-pages-ps" + ext, "ambient-occlusion-horizon" + four + ext,
        "ambient-occlusion-filter" + four + ext,    "point-place" + four + ext,
        "point-shade" + four + ext,                 "point-smooth" + ext,
    };
    for (const auto& name : needed)
        if (!fs::exists(dir / name))
            return false;
    return true;
}

struct TempFile {
    fs::path path;
    ~TempFile() {
        std::error_code ec;
        fs::remove(path, ec);
    }
};

std::vector<char> captureBytes(const gpu::Pipeline& pipeline, const fs::path& scratch) {
    pipeline.capture(scratch);
    std::ifstream in(scratch, std::ios::binary);
    if (!in)
        throw std::runtime_error("Cannot read temporary capture " + scratch.string());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// Supplemental in-process A/B check: occlusion culling (FIRST+SECOND depth reuse)
// combined with non-partial-depth tile point-light ambient occlusion.
void checkDepthPoints(const gpu::Config& config, const fs::path& output, unsigned samples) {
    if (!hasAmbientOcclusionShaders(config.shaderDirectory, samples))
        throw std::runtime_error("Missing ambient occlusion shaders for hidden depth and points. Rebuild raysynapse-vulkan-hidden.");
    const TempFile scratch{output / (".hidden-depth-points-" + std::to_string(samples) + ".png")};
    struct Shots {
        std::vector<char> warm, move, hold, clear, restored, unshaded;
    };
    const auto run = [&](bool enabled) -> Shots {
        auto scene = litBanks();
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = 128,
                                .sceneSamples = samples,
                                .photometric = true,
                                .reversedDepth = samples == 4,
                                .shadowPages = 1,
                                .pageSize = 256,
                                .virtualGeometry = 0,
                                .occlusionCulling = enabled,
                                .ambientOcclusion = true,
                                .sunCache = false});
        pipeline.setSunCascades(1, 5);
        const auto view = gpu::test::camera(config);
        const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(1), .radiance = glm::vec3(0)};
        gpu::Effects effects{.indirect = 0, .feedback = 0, .reflections = 0, .shadows = false};
        effects.ambientOcclusion = {.enabled = true, .radius = .6f, .quality = gpu::OcclusionQuality::high};
        const auto expectedPoints = gpu::LightPointState{.probes = false, .occlusion = true};
        const auto expectedBytes = gpu::detail::pointLayout(config.width, config.height).bytes();
        const auto step = [&](bool capture, bool aoOn = true) -> std::vector<char> {
            gpu::test::nextFrame();
            pipeline.draw(view, light, effects, LitColours{});
            const auto wantPoints = aoOn ? expectedPoints : gpu::LightPointState{};
            const auto wantBytes = aoOn ? expectedBytes : 0;
            if (pipeline.lightPoints() != wantPoints || pipeline.occlusionTraced() ||
                pipeline.diffuseBytes() != wantBytes)
                throw std::runtime_error("Expected non-partial-depth tile light-point ambient occlusion");
            return capture ? captureBytes(pipeline, scratch.path) : std::vector<char>{};
        };
        const auto verifyCulling = [&](const char* phase) {
            const auto state = pipeline.occlusionCulling();
            if (enabled) {
                if (state.technique != gpu::CullingTechnique::occlusion || !state.reason.empty() ||
                    !state.bytes || state.tested != 64 || state.hidden != 32 ||
                    state.triangles != 32 * triangles)
                    throw std::runtime_error(
                        std::string("Expected 32 of 64 tiles hidden in depth+points ") + phase +
                        " (got tested=" + std::to_string(state.tested) +
                        ", hidden=" + std::to_string(state.hidden) +
                        ", triangles=" + std::to_string(state.triangles) +
                        ", bytes=" + std::to_string(state.bytes) + ", reason=" + state.reason + ")");
            } else if (state.technique != gpu::CullingTechnique::view || state.reason.empty() ||
                       state.tested || state.hidden || state.triangles)
                throw std::runtime_error(
                    std::string("Expected view-only visibility in depth+points ") + phase +
                    " (got tested=" + std::to_string(state.tested) +
                    ", hidden=" + std::to_string(state.hidden) +
                    ", triangles=" + std::to_string(state.triangles) + ", reason=" + state.reason + ")");
        };
        // A browser reads the counts when it has time, on a busy computer many frames later. The other APIs get none more. The
        // first counts have to be right at once. After the move the counts of that frame, with none hidden, come before the last.
        const auto awaitCounts = [&](unsigned hidden) {
#ifdef __EMSCRIPTEN__
            for (unsigned i = 0; enabled && i < 600; ++i) {
                const auto state = pipeline.occlusionCulling();
                if (state.tested && state.hidden >= hidden)
                    return;
                step(false);
            }
#else
            (void)hidden;
#endif
        };
        Shots shots;
        step(false);
        for (unsigned i = 0; i < 4; ++i)
            step(false);
        awaitCounts(0);
        shots.warm = step(true);
        verifyCulling("warm");
        auto& wall = scene.nodes[0];
        wall.local[3].x = 42 * wallUnit;
        scene.updateWorld();
        shots.move = step(true);
        // On move, the newly covered right bank was still in DRAWN, so hidden counts drop
        // to 0 and Pace rests for hidden::REST frames before retesting. Step past two rest
        // cycles plus flight retirement so hold and clear both run awake with 32 hidden.
        for (unsigned i = 0; i < 2 * gpu::hidden::REST + 4; ++i)
            step(false);
        awaitCounts(32);
        shots.hold = step(true);
        verifyCulling("hold");
        wall.visible = false;
        scene.updateWorld();
        shots.clear = step(true);
        wall.visible = true;
        wall.local[3].x = -42 * wallUnit;
        scene.updateWorld();
        shots.restored = step(true);
        if (!enabled) {
            wall.local[3].x = 42 * wallUnit;
            scene.updateWorld();
            effects.ambientOcclusion.enabled = false;
            shots.unshaded = step(true, false);
        }
        return shots;
    };
    Shots off, on;
    try {
        off = run(false);
        on = run(true);
    } catch (const std::invalid_argument& e) {
        const std::string msg = e.what();
        if (msg.find("five fragment storage buffers") != std::string::npos ||
            msg.find("fragment descriptor limits") != std::string::npos) {
            std::printf("hidden-depth-points-%ux: skipped (%s)\n", samples, e.what());
            return;
        }
        throw;
    }
    const auto match = [&](const char* phase, const std::vector<char>& a, const std::vector<char>& b) {
        if (a.empty() || a != b)
            throw std::runtime_error(std::string("Occlusion culling on vs off diverged with depth+points on ") +
                                     phase);
    };
    match("warm", off.warm, on.warm);
    match("move", off.move, on.move);
    match("hold", off.hold, on.hold);
    match("clear", off.clear, on.clear);
    match("restored", off.restored, on.restored);
    if (off.move == off.warm || off.clear == off.hold)
        throw std::runtime_error("Expected visible disocclusion in hidden+depth+points check");
    if (off.move == off.unshaded)
        throw std::runtime_error("Expected tile point-light ambient occlusion to shade the disoccluded scene");
    std::printf("hidden-depth-points-%ux: on==off matched across warm, move, hold, clear, restored\n", samples);
}

render::Scene growingTiles(unsigned total) {
    auto scene = banks();
    const auto first = scene.draws[1].firstIndex;
    scene.nodes.resize(1);
    scene.draws.resize(1);
    for (unsigned i = 0; i < total; ++i) {
        const auto tile = (i / 2) % 32;
        const float x = float((i % 2 ? 126 : 42) + (tile % 4) * 8);
        const float y = float(29 + (tile / 4) * 10);
        glm::mat4 transform(1);
        transform[0][0] = transform[1][1] = 3 * unit;
        transform[3] = {(x - 96) * unit, (64 - y) * unit, -0.001f * float(i), 1};
        scene.nodes.push_back({"tile", -1, transform});
        scene.draws.push_back({i + 1, 1, first, 3 * triangles, {-1, -1, 0}, {1, 1, 0}});
    }
    scene.updateWorld();
    return scene;
}

void checkGrowth(const gpu::Config& config, const fs::path& output) {
    constexpr unsigned total = 320;
    const std::array<unsigned, 5> stages{64, 80, 160, 200, total};
#ifdef __EMSCRIPTEN__
    constexpr unsigned frames = 30; // A browser first confirms the larger memory, some frames after it was asked for.
#else
    constexpr unsigned frames = 5;
#endif
    const TempFile scratch{output / ".hidden-growth.png"};
    const auto run = [&](bool enabled) {
        auto scene = growingTiles(total);
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = 128,
                                .sceneSamples = 1,
                                .photometric = true,
                                .shadowPages = 1,
                                .pageSize = 256,
                                .virtualGeometry = 0,
                                .occlusionCulling = enabled,
                                .sunCache = false});
        pipeline.setSunCascades(1, 5);
        const auto view = gpu::test::camera(config);
        const gpu::Lighting light{.clear = {0, 0, 0, 1}};
        const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
        std::vector<std::vector<char>> shots;
        uint64_t lastBytes = 0;
        for (const unsigned count : stages) {
            for (unsigned i = 0; i < total; ++i)
                scene.nodes[i + 1].visible = i < count;
            scene.updateWorld();
            for (unsigned step = 0; step < frames; ++step) {
                gpu::test::nextFrame();
                pipeline.draw(view, light, effects, Colours{});
            }
            if (enabled) {
                const auto state = pipeline.occlusionCulling();
                if (state.technique != gpu::CullingTechnique::occlusion || !state.reason.empty() ||
                    !state.bytes || state.bytes < lastBytes || state.tested != count ||
                    state.hidden < count / 2)
                    throw std::runtime_error("Unexpected occlusion state during visibility growth to " +
                                             std::to_string(count) + ". " + std::to_string(state.tested) +
                                             " tested, " + std::to_string(state.hidden) + " hidden. " + state.reason);
                lastBytes = state.bytes;
            }
            shots.push_back(captureBytes(pipeline, scratch.path));
        }
        return shots;
    };
    const auto off = run(false);
    const auto on = run(true);
    for (size_t i = 0; i < stages.size(); ++i) {
        if (on[i].empty() || on[i] != off[i])
            throw std::runtime_error("Occlusion culling on vs off diverged during growth stage " +
                                     std::to_string(stages[i]));
    }
    std::puts("hidden-growth: on==off matched across 64, 80, 160, 200 and 320 visible tiles");
}
} // namespace

int main(int argc, char** argv) try {
    auto config = raysynapse::gpu::test::captureConfig(argc, argv);
    config.width = 192;
    config.height = 128;
    for (const auto samples : {1u, 4u}) {
        for (const auto enabled : {false, true})
            check(config, argv[2], samples, enabled);
        checkSwitch(config, argv[2], samples);
        checkBeside(config, argv[2], samples);
        checkDepthPoints(config, argv[2], samples);
    }
    checkGrowth(config, argv[2]);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Occlusion culling: %s\n", e.what());
    return 1;
}
