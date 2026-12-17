#include <engine/render/renderer.hpp>

namespace render = engine::render;

// Feed the matrix and vec4 prefix of the stock frame packet directly to WebGPU.
static_assert(offsetof(render::FrameView, inverseVP) == 64);
static_assert(offsetof(render::FrameView, screen) == 192);
static_assert(offsetof(render::FrameView, eyeTime) == 208);

extern "C" const render::FrameView* prepare(float x, float y, float z, float tx, float ty, float tz,
                                             float fov, unsigned w, unsigned h, float seconds) {
    // All geometry is implicit in this host's pass. There are no mesh draws.
    static const render::Scene scene;
    static render::Renderer<> renderer(scene);
    const glm::vec3 eye{x, y, z};
    const auto direction = glm::normalize(glm::vec3{tx, ty, tz} - eye);
    const render::ViewInput view{
        .camera = {eye, direction, glm::radians(fov), float(w) / float(h), 1.f, 100000.f},
        .width = w,
        .height = h,
        .time = seconds,
        .jitter = false,
    };
    return &renderer.prepare(view).view;
}
