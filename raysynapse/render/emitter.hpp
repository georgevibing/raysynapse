#pragma once

#include "renderer.hpp"
#include <algorithm>
#include <cmath>

namespace raysynapse::render {
// Integral of a radius-one tent over an interval, in pixels. The two axes
// multiply. The sum over all pixel centres equals the side length, even when
// the entire source falls between the raster samples. See emitterWeight in Slang.
[[nodiscard]] inline float emitterCoverage(float distancePx, float widthPx) noexcept {
    if (!(widthPx > 0) || !std::isfinite(widthPx) || !std::isfinite(distancePx))
        return 0;
    const auto integral = [](float t) {
        const float q = std::clamp(t, -1.f, 1.f);
        return .5f + q * (1.f - .5f * std::abs(q));
    };
    return std::max(0.f, integral(distancePx + .5f * widthPx) - integral(distancePx - .5f * widthPx));
}

// Configure last on a fresh DrawStyle per camera. Use a solid single-sided sphere with a
// uniform emissive material. The ordinary mesh supplies depth and the near view.
// Use with the photometric raster Pipeline only. Radius is in world units.
// The compact footprint approximates the disc by a square of equal on-axis
// projected area. No point sprite size floor or gain multiplier.
inline bool filterEmissiveSphere(DrawStyle& style, const FrameView& view, glm::vec3 center,
                                 float radius) noexcept {
    if (!(radius > 0 && std::isfinite(radius) && style.visible && style.base.a > 0 &&
          view.screen.x > 0 && view.screen.y > 0) ||
        !glm::any(glm::greaterThan(style.emissive, glm::vec3(0))))
        return false;
    const auto& m = view.viewProjection;
    const auto q = m * glm::vec4(center, 1);
    if (!(q.w > 0 && q.z >= 0 && q.z <= q.w))
        return false;
    const glm::vec2 ndc = glm::vec2(q) / q.w;
    const auto pixel = (ndc * glm::vec2(.5f, -.5f) + .5f) * glm::vec2(view.screen);
    // The projected Y scale is the length of the second row, with the
    // temporal offset removed. Works for a rotated or orthographic camera.
    const auto row = glm::vec3(m[0][1], m[1][1], m[2][1]) +
                     2.f * view.jitter.y * glm::vec3(m[0][3], m[1][3], m[2][3]);
    const float r = (.5f * view.screen.y * glm::length(row)) * (radius / q.w);
    if (!(r >= 1e-6f && r <= 1.5f && pixel.x >= -3 && pixel.x <= view.screen.x + 3 &&
          pixel.y >= -3 && pixel.y <= view.screen.y + 3))
        return false;
    const float padding = radius * (3.f / r + 1.f);
    if (!std::isfinite(padding))
        return false;
    // Transparent fragments have no motion history. Place their integrated
    // energy on the final pixel grid instead of following the sampling jitter.
    const auto stable = pixel - glm::vec2(view.jitter) * glm::vec2(view.screen);
    style.detail = glm::vec4(stable, r * 1.77245385f, 2.f);
    style.blend = true;
    style.castsShadow = false;
    style.indirect = false;
    style.padding = std::max(style.padding, padding);
    return true;
}
} // namespace raysynapse::render
