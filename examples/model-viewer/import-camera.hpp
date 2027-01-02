#pragma once

#include "scene_view.hpp"
#include <cmath>
#include <numbers>
#include <optional>

namespace model_viewer {

// glTF carries a centred perspective lens. Zero denotes an omitted aspect or
// far plane at the JS boundary. Neither sentinel reaches the renderer.
struct ImportCamera {
    glm::vec3 eye, forward, up;
    float yfov, aspect, znear, zfar;

    // Include the bounding sphere when glTF omits the far plane, even as the
    // observer moves. Never expand an explicitly authored clip interval.
    [[nodiscard]] float farClip(const ModelBounds& bounds, glm::vec3 from) const noexcept {
        return zfar == 0 ? std::max(2 * znear, glm::distance(from, bounds.center) + 2 * bounds.radius) : zfar;
    }

    [[nodiscard]] std::optional<raysynapse::render::Perspective> view(const ModelBounds& bounds,
                                                                  float viewportAspect) const noexcept {
        constexpr float pi = std::numbers::pi_v<float>;
        if (!(yfov > 0 && yfov < pi && std::isfinite(aspect) && aspect >= 0 &&
              viewportAspect > 0 && std::isfinite(viewportAspect) &&
              std::abs(glm::dot(up, up) - 1.f) <= .001f && std::abs(glm::dot(up, forward)) <= .001f))
            return {};

        // Fit the whole authored frame without stretching it. Widen horizontally
        // on wider screens and preserve horizontal coverage on narrower ones.
        float vertical = yfov;
        if (aspect > viewportAspect) {
            const double halfHeight = std::tan(.5 * yfov) * aspect / viewportAspect;
            vertical = static_cast<float>(2 * std::atan(halfHeight));
        }
        raysynapse::render::Perspective result{eye, forward, vertical, viewportAspect, znear, farClip(bounds, eye), up};
        if (!result.valid())
            return {};
        return result;
    }

    // Drive the existing yaw/pitch controller in the authored camera's local
    // space. Its neutral pose works for any roll, even a straight-down lens.
    static void startFlight(CameraController& controller) noexcept {
        controller.startFlightAt(glm::vec3(0), {0, 0, -1});
    }

    [[nodiscard]] std::optional<raysynapse::render::Perspective> resolve(CameraController& controller,
            const ModelBounds& bounds, float viewportAspect, float yaw, float pitch) const noexcept {
        auto lens = view(bounds, viewportAspect);
        if (!lens || !controller.isFlying())
            return lens;
        const auto local = controller.resolveWebPerspective(bounds, viewportAspect, yaw, pitch, 1, lens->fovY);
        const auto world = glm::transpose(glm::mat3(lens->view()));
        lens->eye += world * local.eye;
        lens->farClip = farClip(bounds, lens->eye);
        if (yaw != 0 || pitch != 0) {
            lens->forward = world * local.forward;
            lens->up = world * local.up;
        }
        return lens;
    }
};

} // namespace model_viewer
