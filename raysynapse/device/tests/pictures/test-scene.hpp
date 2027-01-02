// SPDX-License-Identifier: MIT
#pragma once
#include "../../pipeline.hpp"
#include <chrono>
#include <cmath>
#include <filesystem>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace raysynapse::gpu::test {
inline bool blendsAlike = false; // Vulkan as on a device without independentBlend. See tests/blending/vulkan.cpp.
inline Config captureConfig(int argc, char** argv) {
    const std::string_view option = argc == 4 ? argv[3] : "";
    const bool software = option == "--software", debug = option == "--debug"; // An error of the API stops it.
#ifdef RAYSYNAPSE_VULKAN
    blendsAlike = option == "--alike";
#endif
    if (argc != 3 && !software && !debug && !blendsAlike)
        throw std::invalid_argument(
            "Supply the staged shader directory, an output directory and optionally --software, --debug or, on Vulkan, --alike");
    std::filesystem::create_directories(argv[2]);
    return {.width = 384, .height = 256, .shaderDirectory = argv[1], .debug = debug, .softwareAdapter = software, .repeatable = true};
}

inline render::Scene receiverAndBlocker() {
    render::Scene scene;
    scene.vertices = {
        {{-1, -1, 0}, {0, 0, 1}, {0, 1}, {1, 0, 0, 1}, glm::vec4(1)},
        {{1, -1, 0}, {0, 0, 1}, {1, 1}, {1, 0, 0, 1}, glm::vec4(1)},
        {{1, 1, 0}, {0, 0, 1}, {1, 0}, {1, 0, 0, 1}, glm::vec4(1)},
        {{-1, 1, 0}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, glm::vec4(1)},
    };
    scene.indices = {0, 1, 2, 0, 2, 3};
    scene.materials = {
        {.name = "receiver", .base = {.6f, .6f, .6f, 1}},
        {.name = "blocker", .base = {.86f, .07f, .02f, 1}},
    };
    scene.nodes = {{"receiver"}, {"blocker"}};
    scene.draws = {{0, 0, 0, 6, {-1, -1, 0}, {1, 1, 0}}, {1, 1, 0, 6, {-1, -1, 0}, {1, 1, 0}}};
    scene.nodes[0].local[0][0] = 1.9f;
    scene.nodes[0].local[1][1] = 1.18f;
    // The slanted silhouette gives the 4x resolve a measurable coverage change.
    scene.nodes[1].local[0] = {.24f, .07f, 0, 0};
    scene.nodes[1].local[1] = {-.105f, .36f, 0, 0};
    scene.nodes[1].local[3] = {.4f, .1f, .65f, 1};
    scene.updateWorld();
    return scene;
}

// A rectangle at depth z whose place and size are pixels of camera(). A thin one names the axes that may be narrower than
// a pixel: one for its width, two for its height as well.
inline void rectangle(render::Scene& scene, glm::vec2 centre, glm::vec2 size, float z, unsigned axes) {
    const auto start = unsigned(scene.vertices.size());
    const float scale = (3 - z) / 256;
    for (const auto& side : {glm::vec2(-1, -1), glm::vec2(1, -1), glm::vec2(1, 1), glm::vec2(-1, 1)}) {
        const glm::vec3 p{(centre.x - 192 + side.x * .5f * size.x) * scale,
                          (128 - centre.y + side.y * .5f * size.y) * scale, z};
        scene.vertices.push_back({p, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, glm::vec4(1)});
        render::ThinFeature feature{};
        if (axes)
            feature.across = {side.x, 0, 0, size.x * scale};
        if (axes == 2)
            feature.secondary = {0, side.y, 0, size.y * scale};
        scene.thin.push_back(feature);
    }
    scene.indices.insert(scene.indices.end(), {start, start + 1, start + 2, start, start + 2, start + 3});
}

inline render::ViewInput camera(const Config& config) {
    return {
        .camera = {{0, 0, 3}, {0, 0, -1}, 2 * std::atan(.5f), 1.5f, .1f, 10},
        .width = config.width,
        .height = config.height,
    };
}

// The end of a wait for programs. A software adapter compiles them for longer, and so does a browser without a cache.
inline std::chrono::steady_clock::time_point preparationLimit([[maybe_unused]] const Config& config) {
#ifdef __EMSCRIPTEN__
    constexpr bool slow = true;
#else
    const bool slow = config.softwareAdapter;
#endif
    return std::chrono::steady_clock::now() + std::chrono::seconds(slow ? 45 : 5);
}

// Call between two frames whose readings the test needs. They reach a page only between two of its tasks, and a
// game there draws each frame in a task of its own.
inline void nextFrame() {
#ifdef __EMSCRIPTEN__
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
#endif
}

// Calls `draw` for the first frame of a volume. A browser says some time after it whether it has memory for the cells, and
// the volume takes its first step with that answer. The image for its heat haze has an answer of its own. So draw the frame
// again until nothing waits, or a picture depends on when that is.
template <class Draw>
void drawVolumes(const Pipeline& pipeline, Draw&& draw) {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(45);
    const auto waits = [&] {
        const auto state = pipeline.volumeState();
        return state.waiting || state.hazeWaiting;
    };
    for (draw(); waits(); draw()) {
        if (std::chrono::steady_clock::now() >= limit)
            throw std::runtime_error("Nobody said whether there is memory for the volumes");
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}
} // namespace raysynapse::gpu::test
