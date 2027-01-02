#pragma once

#include "../open-sky-high.hpp"
#include <array>
#include <cstddef>
#include <cstring>

namespace raysynapse::gpu::upscaling {

// Borrowed after the open sky has encoded this view, until its next plan.
// Every image already belongs to that sky; none is a temporal SR allocation.
template <class Texture, class Constants>
struct CloudInputs {
    enum Image : unsigned { picture, air, fibres, cells, wide, optics, count };
    std::array<Texture, count> images{};
    Constants sky{};
    const detail::HighFrame* high = nullptr;
    glm::vec2 used{0}; // High-picture texels used by this view.
    bool active = false;
};

// Previous high-cloud shape and drift paired with the current view's lighting
// and exposure, so pure camera turns and lighting changes never mark clear sky.
struct CloudConstants {
    detail::HighFrame previous{};
    glm::vec4 used{0};
    glm::uvec4 mode{0}; // x: compare previous high-cloud drift against current.
};
static_assert(sizeof(CloudConstants) == 352);
static_assert(offsetof(detail::HighFrame, body) == 9 * sizeof(glm::vec4));

inline CloudConstants cloudConstants(const detail::HighFrame& now, const detail::HighFrame& before,
                                     glm::vec2 used, bool valid) {
    const bool changed = std::memcmp(&now, &before, offsetof(detail::HighFrame, body)) != 0 ||
        std::memcmp(&now.lines, &before.lines, sizeof(now.lines)) != 0;
    CloudConstants out{before, {used.x, used.y, 0, 0}, {unsigned(valid && changed && used.x > 0 && used.y > 0), 0, 0, 0}};
    out.previous.body = now.body;
    out.previous.power = now.power;
    out.previous.bake = now.bake;
    return out;
}

} // namespace raysynapse::gpu::upscaling
