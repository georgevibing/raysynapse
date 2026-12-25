#pragma once
// Debug shapes in gpu::Pipeline: what a view needs of a render::DebugDraw. Header-only and GPU-free, so the
// portable tests check the numbers that both devices upload. See docs/debug-draw.md.
#include "../render/debug-draw.hpp"
#include <cstdint>
#include <glm/glm.hpp>
#include <vector>

namespace engine::gpu::detail {
// The constants of shaders/debug-draw.slang.
struct DebugFrame {
    glm::vec4 eye{0}, right{0}, up{0}, forward{0}, size{0};
};
static_assert(sizeof(DebugFrame) == 80);

[[nodiscard]] inline DebugFrame debugFrame(const render::Perspective& lens, glm::uvec2 size, float hdrWhite) {
    const auto pose = lens.view();
    const auto extent = lens.halfExtent();
    return {.eye = {glm::vec3(lens.eye), lens.orthographic() ? 1.f : 0.f},
            .right = {pose[0][0], pose[1][0], pose[2][0], extent.x},
            .up = {pose[0][1], pose[1][1], pose[2][1], extent.y},
            .forward = {-pose[0][2], -pose[1][2], -pose[2][2], float(lens.nearClip)},
            .size = {float(size.x), float(size.y), hdrWhite, float(lens.farClip)}};
}

// The shapes of one view, ready for a device.
struct DebugWork {
    DebugFrame frame{}; // size.z is left to the device.
    std::vector<render::DebugRecord> records;
    render::DebugDrawStats stats{};
    [[nodiscard]] bool active() const noexcept { return !records.empty(); }
    void clear() {
        records.clear();
        stats = {};
    }
    void prepare(const render::DebugDraw& shapes, const render::Perspective& lens, glm::uvec2 size) {
        stats = shapes.build(lens, float(size.y), records);
        frame = debugFrame(lens, size, 0);
    }
};
} // namespace engine::gpu::detail
