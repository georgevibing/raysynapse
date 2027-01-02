// SPDX-License-Identifier: MIT
// Same light, camera and motion on both native backends. See tests/vulkan-images.mjs.
#include "test-scene.hpp"
#include "../../capture-tool.hpp"
#include "../../../render/profile.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace render = raysynapse::render;
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;

using gpu::test::camera;
using gpu::test::receiverAndBlocker;

void check(const gpu::Config& config, const fs::path& output, const std::string& profile,
           gpu::Quality quality) {
    auto scene = receiverAndBlocker();
    gpu::Pipeline pipeline(scene, config, quality);
    if (pipeline.tracing() || pipeline.rasterProfile().sceneSamples != quality.sceneSamples)
        throw std::runtime_error("Unexpected tracing or scene sample count in " + profile);
    std::printf("%s on %s, %u sample(s)\n", profile.c_str(), pipeline.adapter().c_str(),
                quality.sceneSamples);
    // The light casts the blocker's centre onto (-.25, -.0625, 0), clear of the blocker.
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .25f, 1}};
    gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0, .shadows = false};
    auto view = camera(config);
    const auto draw = [&](unsigned tick, const char* name) {
        scene.nodes[1].local[3].x = .4f + .065f * float(tick);
        scene.updateWorld();
        view.camera.eye.x = .0125f * float(tick);
        view.time = float(tick) / 60;
        pipeline.draw(view, light, effects);
        const auto state = pipeline.temporalState();
        const bool temporal = view.sampling == render::Sampling::temporal;
        if (state.width != view.width || state.height != view.height || state.historyFrames != tick ||
            state.technique != (temporal ? gpu::TemporalTechnique::stock : gpu::TemporalTechnique::single))
            throw std::runtime_error("Unexpected temporal state in " + profile + " at tick " +
                                     std::to_string(tick));
        if (name)
            pipeline.capture(output / ("pipeline-" + profile + "-" + name + ".png"));
    };
    draw(0, "off");
    effects.shadows = true;
    draw(0, "on");
    effects.shadows = false;
    draw(0, "dark");
    effects.shadows = true;
    draw(0, "again");
    std::printf("State direct-light on pipeline-%s-on, off pipeline-%s-dark, again pipeline-%s-again\n",
                profile.c_str(), profile.c_str(), profile.c_str());
    view.sampling = render::Sampling::temporal;
    draw(0, "start");
    draw(1, nullptr);
    draw(2, "move");
    pipeline.reset();
    draw(0, "reset");
    view.sampling = render::Sampling::single;
    const auto resize = [&](unsigned width, unsigned height) {
        pipeline.resize(width, height);
        view.width = width;
        view.height = height;
        view.camera.aspect = float(width) / float(height);
    };
    resize(307, 209);
    draw(0, "resized");
    resize(config.width, config.height);
    draw(0, "restored");
}

void coverage(const gpu::Config& config, const fs::path& output) {
    auto scene = receiverAndBlocker();
    // Narrow white stripes. The holes contain magenta to reveal any colour bleed.
    scene.textures = {{"mask", 2, 1, 1, render::Format::srgb8, {255, 255, 255, 255, 255, 0, 255, 0}}};
    for (auto& vertex : scene.vertices)
        vertex.uv.x *= 5;
    scene.materials = {
        {.name = "stripes", .cutoff = .5f, .albedo = 0, .unlit = true},
        {.name = "far", .base = {0, 1, 0, .5f}, .blend = true, .unlit = true},
        {.name = "near", .base = {1, 0, 0, .7f}, .blend = true, .unlit = true},
    };
    scene.nodes[1].local = glm::mat4(1);
    scene.nodes[1].local[1][1] = .25f;
    scene.nodes[1].local[3].z = .2f;
    scene.nodes.push_back({"near", -1, scene.nodes[1].local});
    scene.nodes[2].local[3].z = .45f;
    scene.draws.push_back({2, 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto sample = [&](const char* name, bool perSample, bool separate) {
        gpu::Pipeline pipeline(scene, config,
                               {.shadowResolution = 128,
                                .sceneSamples = 4,
                                .photometric = true,
                                .sampleCutouts = perSample,
                                .separateCoverage = separate});
        gpu::FrameStats::Totals stats;
        pipeline.draw(camera(config), light, effects, render::ScenePolicy{}, nullptr, &stats);
        // The motion behind them goes with the second half of the samples, or in draws of its own.
        const auto calls = !separate ? 2u : gpu::test::blendsAlike ? 6u : 4u;
        if (stats.views != 1 || stats.opaque.calls != 1 || stats.transparent.calls != calls)
            throw std::runtime_error(std::string("Incorrect transparent replay count in ") + name);
        std::printf("%s on %s, %llu ordered transparent draws\n", name, pipeline.adapter().c_str(),
                    static_cast<unsigned long long>(stats.transparent.calls));
        pipeline.capture(output / (std::string("pipeline-") + name + ".png"));
    };
    sample("cutout-off", false, false);
    sample("cutout-on", true, false);
    sample("separate", true, true);
}

void joint(const gpu::Config& config, const fs::path& output) {
    auto scene = receiverAndBlocker();
    // The light-facing slope is pale and the other is dark. Both passes
    // filter normals. Only the joint path samples albedo at the same taps.
    scene.textures = {
        {"slopes", 2, 1, 1, render::Format::rgba8, {240, 128, 188, 255, 15, 128, 188, 255}},
        {"pigment", 2, 1, 1, render::Format::srgb8, {255, 255, 255, 255, 64, 64, 64, 255}},
    };
    scene.materials[0].normal = 0;
    scene.materials[0].albedo = 1;
    for (auto& vertex : scene.vertices)
        vertex.uv.x *= 190;
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128, .photometric = true, .jointFiltering = true});
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .25f, 1}};
    gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false, .filterNormals = true};
    const auto draw = [&](bool enabled, const char* name) {
        effects.jointFiltering = enabled;
        pipeline.draw(camera(config), light, effects);
        pipeline.capture(output / (std::string("pipeline-joint-") + name + ".png"));
    };
    draw(false, "off");
    draw(true, "on");
    draw(false, "reset");
}

// Each family of draws alone, on, off and on again on one pipeline. The cards
// are unlit, so every pixel has a value that follows from the blend order.
void families(const gpu::Config& config, const fs::path& output) {
    auto scene = receiverAndBlocker();
    scene.textures = {{"half", 2, 1, 1, render::Format::srgb8, {255, 255, 255, 255, 255, 255, 255, 0}}};
    scene.materials = {
        {.name = "wall", .base = {.5f, .5f, .5f, 1}, .unlit = true},
        {.name = "cut", .base = {.1f, .1f, 1, 1}, .cutoff = .5f, .albedo = 0, .unlit = true},
        {.name = "far", .base = {0, 1, 0, .5f}, .blend = true, .unlit = true},
        {.name = "near", .base = {1, 0, 0, .5f}, .blend = true, .unlit = true},
    };
    const auto card = [](glm::vec3 centre, glm::vec2 half) {
        glm::mat4 world(1);
        world[0][0] = half.x;
        world[1][1] = half.y;
        world[3] = {centre, 1};
        return world;
    };
    scene.nodes = {{"wall", -1, card({0, 0, 0}, {1.9f, 1.18f})},
                   {"cut", -1, card({-.8f, 0, .1f}, {.5f, .6f})},
                   {"near", -1, card({.9f, -.1f, .3f}, {.4f, .4f})},
                   {"far", -1, card({.7f, .1f, .2f}, {.4f, .4f})}};
    scene.draws.clear();
    for (const auto& [node, material] : {std::pair{0u, 0u}, {1u, 1u}, {2u, 3u}, {3u, 2u}})
        scene.draws.push_back({node, material, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config, {.photometric = true});
    const gpu::Lighting light{.clear = {0, 0, 0, 1}};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const auto draw = [&](const char* family, const char* step, unsigned solid, unsigned blended) {
        scene.updateWorld();
        gpu::FrameStats::Totals stats;
        pipeline.draw(camera(config), light, effects, render::ScenePolicy{}, nullptr, &stats);
        if (stats.opaque.instances != solid || stats.transparent.instances != blended)
            throw std::runtime_error(std::string("Unexpected draws in ") + family + " " + step);
        pipeline.capture(output / (std::string("pipeline-") + family + "-" + step + ".png"));
        std::printf("State %s %s pipeline-%s-%s: %llu solid, %llu blended draws\n", family, step, family, step,
                    static_cast<unsigned long long>(stats.opaque.calls),
                    static_cast<unsigned long long>(stats.transparent.calls));
    };
    auto& nodes = scene.nodes;
    nodes[1].visible = nodes[2].visible = nodes[3].visible = false;
    draw("opaque", "on", 1, 0);
    nodes[0].visible = false;
    draw("opaque", "off", 0, 0);
    nodes[0].visible = true;
    draw("opaque", "again", 1, 0);
    // The mask is a value of the material. Zero keeps its whole card.
    nodes[1].visible = true;
    const auto mask = [&](float cutoff, const char* step) {
        scene.materials[1].cutoff = cutoff;
        pipeline.edit({});
        draw("masked", step, 2, 0);
    };
    mask(.5f, "on");
    mask(0, "off");
    mask(.5f, "again");
    nodes[1].visible = false;
    nodes[2].visible = nodes[3].visible = true;
    draw("blend", "on", 1, 2);
    nodes[2].visible = nodes[3].visible = false;
    draw("blend", "off", 1, 0);
    nodes[2].visible = nodes[3].visible = true;
    draw("blend", "again", 1, 2);
}

// The simplest version of a disc whose error stays below a limit in pixels.
struct Detail : render::ScenePolicy {
    std::array<render::MeshLevel, 2> levels{};
    float pixels = 0, limit = 0; // Of one metre at the disc, and of the error it may show.
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        for (const auto& level : levels)
            if (id == 1 && level.error * pixels <= limit)
                style.firstIndex = level.firstIndex, style.indexCount = level.indexCount;
    }
};

void detail(const gpu::Config& config, const fs::path& output) {
    constexpr unsigned sides = 64;
    auto scene = receiverAndBlocker();
    scene.materials = {{.name = "wall", .base = {.05f, .05f, .05f, 1}, .unlit = true},
                       {.name = "disc", .base = {1, .8f, .1f, 1}, .unlit = true}};
    const auto start = unsigned(scene.vertices.size());
    for (unsigned i = 0; i < sides; ++i) {
        const float turn = glm::two_pi<float>() * float(i) / sides;
        const glm::vec2 at{std::cos(turn), std::sin(turn)};
        scene.vertices.push_back({{at, 0}, {0, 0, 1}, at * .5f + .5f, {1, 0, 0, 1}, glm::vec4(1)});
    }
    // Fans over every vertex, every eighth and every sixteenth of the rim.
    std::array<render::MeshLevel, 3> fans{};
    for (unsigned n = 0; auto& fan : fans) {
        const unsigned step = std::array{1u, 8u, 16u}[n++];
        fan.firstIndex = unsigned(scene.indices.size());
        fan.error = 1 - std::cos(glm::pi<float>() * float(step) / sides);
        for (unsigned i = step; i + step < sides; i += step)
            scene.indices.insert(scene.indices.end(), {start, start + i, start + i + step});
        fan.indexCount = unsigned(scene.indices.size()) - fan.firstIndex;
    }
    scene.nodes[1].local = glm::mat4(1);
    scene.nodes[1].local[3].z = .2f;
    scene.draws[1] = {1, 1, fans[0].firstIndex, fans[0].indexCount, {-1, -1, 0}, {1, 1, 0}};
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .photometric = true, .virtualGeometry = 0});
    const auto view = camera(config);
    Detail policy{.levels = {fans[1], fans[2]}};
    policy.pixels = float(config.height) / (2 * 2.8f * std::tan(view.camera.fovY / 2));
    const auto draw = [&](const char* step, float limit, unsigned triangles) {
        policy.limit = limit;
        gpu::FrameStats::Totals stats;
        pipeline.draw(view, {.clear = {0, 0, 0, 1}}, {.indirect = 0, .reflections = 0, .shadows = false}, policy,
                      nullptr, &stats);
        if (stats.opaque.triangles != triangles + 2)
            throw std::runtime_error(std::string("Unexpected triangles in detail level ") + step);
        pipeline.capture(output / (std::string("pipeline-lod-") + step + ".png"));
        std::printf("State lod %s pipeline-lod-%s: %u of %u triangles, error below %.0f pixels\n", step, step, triangles,
                    fans[0].indexCount / 3, limit);
    };
    draw("on", 32, 2);
    draw("middle", 10, 6);
    draw("off", 0, 62);
    draw("again", 32, 2);
}

// The profiler and a request for the picture leave the picture as it is, so only what they return differs.
void instruments(const gpu::Config& config, const fs::path& output) {
    auto scene = receiverAndBlocker();
    gpu::Pipeline pipeline(scene, config, {.photometric = true});
    auto view = camera(config);
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .25f, 1}};
    const gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0};
    const auto picture = [&](const std::string& name) { pipeline.capture(output / ("pipeline-" + name + ".png")); };
    render::Profiler profiler;
    const auto timed = [&](const char* step, bool enabled) {
        if (enabled)
            profiler.start();
        std::vector<render::ProfileRow> rows;
        // Times come back some frames later.
        for (unsigned i = 0; i < 8 || (enabled && rows.empty() && i < 64); ++i) {
            if (enabled)
                profiler.frame();
            gpu::test::nextFrame();
            pipeline.draw(view, light, effects);
            if (enabled)
                rows = profiler.rows(render::ProfileTrack::graphics);
        }
        const bool opaque = std::ranges::any_of(rows, [](const auto& row) {
            return std::string_view(row.name).starts_with("Opaque"); // "Opaque and transparent" where one pass draws both
        });
        if (enabled ? opaque == rows.empty() || bool(profiler.summary().gpu) == rows.empty()
                    : render::Profiler::active() != nullptr)
            throw std::runtime_error("The profiler lost the passes of a frame");
        profiler.stop();
        picture(std::string("timing-") + step);
        std::string names;
        for (const auto& row : rows)
            names.append(names.empty() ? " " : ", ").append(row.name);
        std::printf("State timing %s pipeline-timing-%s: %zu timed passes%s%s\n", step, step, rows.size(), names.c_str(),
                    enabled && rows.empty() ? ", this device has no timestamps" : "");
        return names;
    };
    for (unsigned i = 0; i < 4; ++i) // The first frames also draw the shadow map, which then stays.
        pipeline.draw(view, light, effects);
    const auto first = timed("on", true);
    timed("off", false);
    if (timed("again", true) != first)
        throw std::runtime_error("The profiler did not find the same passes again");

    // Odd rows of pixels, so that a wrong row length or a flipped picture shows.
    view.width = 301;
    view.height = 173;
    view.camera.aspect = 301.f / 173;
    pipeline.resize(view.width, view.height);
    try {
        picture("capture-stale");
        throw std::runtime_error("A resized window gave the picture of the old size");
    } catch (const std::logic_error&) {
    }
    const auto recording = gpu::beginCapture(output / "tool");
    if (recording)
        gpu::endCapture();
    std::printf("Recording by a tool: %s. %s\n", gpu::captureToolName(recording.tool), recording.text.c_str());
    const auto read = [&](const char* step, unsigned frames, bool request) {
        for (unsigned i = 0; i < frames; ++i)
            pipeline.draw(view, light, effects);
        // Without a request nothing is read. The next request then finds the last frame.
        picture(std::string("capture-") + step);
        std::printf("State capture %s pipeline-capture-%s: %u frames, %u of them read\n", step, step, frames,
                    request ? 1u : 0u);
    };
    read("on", 1, true);
    read("off", 4, false);
    read("again", 1, true);
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    check(config, argv[2], "stock", {});
    check(config, argv[2], "photo", {.photometric = true});
    check(config, argv[2], "photo4", {.sceneSamples = 4, .photometric = true});
    check(config, argv[2], "motion", {.photometric = true, .differentialMotion = true});
    coverage(config, argv[2]);
    joint(config, argv[2]);
    families(config, argv[2]);
    detail(config, argv[2]);
    instruments(config, argv[2]);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Pipeline capture failed. %s\n", error.what());
    return 1;
}
