// SPDX-License-Identifier: MIT
// Compare the retained shadow depth with a fresh draw of both casters.
#include "test-scene.hpp"
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace {
namespace render = raysynapse::render;
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;

struct Casters : render::ScenePolicy {
    bool enabled = true;
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        style.castsShadow = enabled && id != 0;
        style.moves = id == 1;
    }
};

// Only depth is reordered. Keep an authored-order control with the same
// blockers and alpha test, then compare the receivers on each backend.
void manyCasters(const gpu::Config& config, const fs::path& output, bool preserve) {
    auto scene = gpu::test::receiverAndBlocker();
    scene.preserveOpaqueOrder = preserve;
    scene.materials.push_back({.name = "cut", .base = {.3f, .8f, .2f, .2f}});
    scene.materials.back().cutoff = .5f;
    scene.materials.back().doubleSided = true;
    for (unsigned i = 0; i < 640; ++i) {
        glm::mat4 world(1);
        world[0][0] = world[1][1] = .025f;
        world[3] = {-.35f + .055f * (i % 32), -.8f + .08f * (i / 32), .35f, 1};
        scene.nodes.push_back({"tile", -1, world});
        scene.draws.push_back({i + 2, 1 + i % 2, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    }
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .shadowPages = 1,
                            .pageSize = 512,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .sunCache = false});
    pipeline.setShadowPages(render::shadows::Options::sun(1, 5));
    for (unsigned i = 0; i < 5; ++i)
        pipeline.draw(gpu::test::camera(config),
                      {.ambient = glm::vec3(.08f), .direction = {1, .21f + .01f * i, 1}},
                      {.extent = 3, .indirect = 0, .reflections = 0}, Casters{});
    if (pipeline.shadowStats().draws < 512)
        throw std::runtime_error("Large shadow page did not exercise the grouped path");
    pipeline.capture(output / (preserve ? "page-authored.png" : "page-grouped.png"));
}

void check(const gpu::Config& config, const fs::path& output, gpu::PageFilter filter) {
    auto scene = gpu::test::receiverAndBlocker();
    // Keep an independent, stationary shadow visible throughout the motion.
    scene.nodes.push_back({"fixed", -1, scene.nodes[1].local});
    scene.nodes[2].local[3] = {1.15f, -.45f, .65f, 1};
    scene.draws.push_back({2, 1, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .shadowPages = 1,
                            .pageSize = 512,
                            .movingShadows = true,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .pageFilter = filter,
                            .sunCache = false});
    std::printf("Fitted sun pages on %s\n", pipeline.adapter().c_str());
    auto options = render::shadows::Options::sun(1, 5);
    pipeline.setShadowPages(options);
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .25f, 1}};
    gpu::Effects effects{.extent = 3, .indirect = 0, .reflections = 0};
    Casters casters;
    auto view = gpu::test::camera(config);
    const auto draw = [&](const char* name) {
        scene.updateWorld();
        pipeline.draw(view, light, effects, casters);
        const auto stats = pipeline.shadowStats();
        std::printf("%s pages %u, hits %u, updates %u, kept %u, draws %u\n", name, stats.pages, stats.hits,
                    stats.updates, stats.kept, stats.draws);
        if (effects.shadows && (!stats.sunCascades || stats.sunTiles || stats.pages != 1 ||
                                stats.hits + stats.updates != 1 || stats.fallbacks))
            throw std::runtime_error(std::string("Expected one fitted sun page in ") + name);
        pipeline.capture(output / (std::string("page-") + name + ".png"));
        return stats;
    };
    if (filter == gpu::PageFilter::hard) {
        draw("hard");
        return;
    }
    effects.shadows = false;
    if (draw("off").updates)
        throw std::runtime_error("Disabled shadows redrew a page");
    effects.shadows = true;
    effects.rayShadows.enabled = true;
    try {
        pipeline.draw(view, light, effects, casters);
        throw std::runtime_error("Unreserved ray shadows accepted");
    } catch (const std::invalid_argument& error) {
        if (!std::string_view(error.what()).contains("Quality::rayShadows"))
            throw;
    }
    effects.rayShadows.enabled = false;
    if (draw("on").draws != 2 || !draw("cached").hits)
        throw std::runtime_error("Expected a complete first page and a cache hit");
    // A first change separates the layers. A second must restore the fixed
    // depth and draw just the mover over it.
    scene.nodes[1].local[3].x = -.1f;
    if (!draw("split").updates)
        throw std::runtime_error("First motion did not update a page");
    scene.nodes[1].local[3].x = -.8f;
    const auto moved = draw("moved");
    if (moved.kept != 1 || moved.draws != 1)
        throw std::runtime_error("Failed to reuse the fixed layer while the caster moved");
    // Nothing moves, so the page stays as it is. Then the caster leaves and makes the same step again.
    const auto still = draw("refresh-off");
    if (still.updates || still.draws || still.hits != 1)
        throw std::runtime_error("A page at rest was drawn again");
    scene.nodes[1].local[3].x = -.1f;
    scene.updateWorld();
    pipeline.draw(view, light, effects, casters);
    scene.nodes[1].local[3].x = -.8f;
    const auto repeated = draw("refresh-again");
    if (repeated.updates != 1 || repeated.kept != 1 || repeated.draws != 1)
        throw std::runtime_error("The second refresh did not match the first");
    std::printf("State shadow-refresh on page-moved, off page-refresh-off, again page-refresh-again: %u, %u, %u pages drawn\n",
                moved.updates, still.updates, repeated.updates);
    options.cache = false;
    pipeline.setShadowPages(options);
    if (draw("full").draws != 2)
        throw std::runtime_error("Full redraw skipped a caster");
    options.cache = true;
    pipeline.setShadowPages(options);
    scene.nodes[1].local[3].x = .4f;
    casters.enabled = false;
    const auto clear = draw("clear");
    if (!clear.updates || clear.draws)
        throw std::runtime_error("Expected an empty page clear");
    casters.enabled = true;
    draw("restored");
    const auto resize = [&](unsigned width, unsigned height) {
        pipeline.resize(width, height);
        view.width = width;
        view.height = height;
        view.camera.aspect = float(width) / float(height);
    };
    resize(307, 209);
    draw("resized");
    resize(config.width, config.height);
    draw("recovered");

    // Change only the page size. The window keeps sampling the already
    // rendered feed. Move the blocker so a silent redraw is also visible.
    const gpu::RenderTarget feed{144, 96};
    pipeline.setTargets({&feed, 1});
    auto monitor = view;
    monitor.width = feed.width;
    monitor.height = feed.height;
    monitor.camera.aspect = float(feed.width) / float(feed.height);
    gpu::Hud hud;
    hud.target(0, {8, 8, 144, 96});
    pipeline.setHud(hud);
    scene.nodes[1].local[3].x = -.8f;
    scene.updateWorld();
    pipeline.renderTo(0, monitor, light, effects, casters);
    scene.nodes[1].local[3].x = .4f;
    draw("feed");
    pipeline.selectRaster(pipeline.rasterProfile(), 1, 5, 256);
    if (!draw("feed-smaller").updates)
        throw std::runtime_error("Smaller pages did not update");
    pipeline.selectRaster(pipeline.rasterProfile(), 1, 5, 512);
    if (!draw("feed-restored").updates)
        throw std::runtime_error("Restored pages did not update");

    // Grow the scene's instance buffer while shadow pages are active so Pages::rebind
    // must update its instance descriptor before the next shadow pass draws.
    scene.nodes.push_back({"extra", -1, scene.nodes[2].local});
    scene.nodes.back().local[3] = {-.95f, -.45f, .65f, 1};
    scene.draws.push_back({3, 1, 0, 6, {-1, -1, 0}, {1, 1, 0}});
    scene.updateWorld();
    const auto grown = pipeline.edit({});
#ifdef RAYSYNAPSE_VULKAN
    if (!grown.grew)
        throw std::runtime_error("Appended caster did not grow instance storage");
#else
    (void)grown;
#endif
    pipeline.draw(view, light, effects, casters);
    const auto afterGrow = pipeline.shadowStats();
    if (!afterGrow.updates || afterGrow.draws < 3 || afterGrow.fallbacks)
        throw std::runtime_error("Shadow pages did not redraw with the grown instance buffer");
}

// Three fitted cascades, then the plain light map, which here covers another
// place, then the cascades again. Only they reach the blocker.
void cascades(const gpu::Config& config, const fs::path& output) {
    auto scene = gpu::test::receiverAndBlocker();
    gpu::Pipeline pipeline(scene, config,
                           {.shadowResolution = 128,
                            .photometric = true,
                            .shadowPages = 3,
                            .pageSize = 256,
                            .virtualGeometry = 0,
                            .occlusionCulling = false,
                            .sunCache = false});
    const gpu::Lighting light{.ambient = glm::vec3(.08f), .direction = {1, .25f, 1}};
    const gpu::Effects effects{.center = {20, 0, 0}, .extent = 1, .indirect = 0, .reflections = 0};
    const auto draw = [&](const char* step, unsigned count) {
        pipeline.setSunCascades(count, count ? 6.f : 0.f);
        pipeline.draw(gpu::test::camera(config), light, effects, Casters{});
        const auto stats = pipeline.shadowStats();
        if (stats.sunCascades != bool(count) || stats.pages != count || stats.hits + stats.updates != count || stats.fallbacks)
            throw std::runtime_error(std::string("Unexpected cascades in ") + step);
        pipeline.capture(output / (std::string("page-cascades-") + step + ".png"));
        std::printf("State cascades %s page-cascades-%s: %u cascades, %u updates, %u draws\n", step, step,
                    stats.pages, stats.updates, stats.draws);
    };
    draw("on", 3);
    draw("off", 0);
    draw("again", 3);
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    check(config, argv[2], gpu::PageFilter::soft);
    check(config, argv[2], gpu::PageFilter::hard);
    cascades(config, argv[2]);
    manyCasters(config, argv[2], false);
    manyCasters(config, argv[2], true);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Shadow page test failed. %s\n", error.what());
    return 1;
}
