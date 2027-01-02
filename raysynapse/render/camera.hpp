#pragma once

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/glm.hpp>
#include <cmath>
#include <numbers>
#include <optional>

namespace raysynapse::render {
struct Ray {
    glm::vec3 origin, direction;
    float distance;
};

// A right-handed view with a [0,1] depth range. The host chooses the pose,
// vertical field of view (radians), width/height ratio and clipping depths.
// A positive orthoHeight selects a parallel projection whose full vertical
// extent is orthoHeight world units. fovY is then ignored but must be finite.
// Zero keeps the perspective lens. Clip depths always measure along forward.
struct Perspective {
    glm::vec3 eye;       // Camera world position in metres.
    glm::vec3 forward;   // Unit look direction.
    float fovY;          // Vertical field of view in radians (ignored when orthographic).
    float aspect;        // Viewport width / height ratio.
    float nearClip;      // Near clip plane distance along forward in metres (> 0).
    float farClip;       // Far clip plane distance along forward in metres (> nearClip).
    glm::vec3 up{0, 1, 0};
    float orthoHeight = 0; // Positive selects orthographic projection with this vertical height in metres.

    // Unjittered placement of a world point. uv has a top-left origin and is
    // not clamped. depth is the distance along forward from the eye plane.
    // inside is true within the image and between the clip planes inclusive.
    struct Projection {
        glm::vec2 uv;
        float depth;
        bool inside;
    };

    [[nodiscard]] bool orthographic() const { return orthoHeight > 0; }

    // Image half extents at unit forward depth (perspective) or in world units
    // (parallel). Shared by the matrices and the pick rays.
    [[nodiscard]] glm::vec2 halfExtent() const {
        const auto h = orthographic() ? orthoHeight * .5f : std::tan(fovY * .5f);
        return {h * aspect, h};
    }

    // The single acceptance rule for picking, projection and rendering. Also
    // rejects extents or matrices that overflow or collapse, including an eye
    // so far out that eye + forward rounds back to eye. The image, project and
    // ray then share one usable view. Results that overflow return no value.
    [[nodiscard]] bool valid() const {
        const auto finite = [](glm::vec3 v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        };
        if (!finite(eye) || !finite(forward) || !finite(up) ||
            !(std::abs(glm::dot(forward, forward) - 1.f) <= .001f))
            return false;
        const auto side = glm::cross(forward, up);
        if (!finite(side) || !(glm::dot(side, side) > 0))
            return false;
        if (!(aspect > 0 && std::isfinite(aspect) && nearClip > 0 && farClip > nearClip &&
              std::isfinite(farClip) && orthoHeight >= 0 && std::isfinite(orthoHeight)))
            return false;
        if (orthographic() ? !std::isfinite(fovY) : !(fovY > 0 && fovY < std::numbers::pi_v<float>))
            return false;
        const auto extent = halfExtent();
        if (!(extent.x > 0 && extent.y > 0 && std::isfinite(extent.x) && std::isfinite(extent.y) &&
              std::isfinite(1 / extent.x) && std::isfinite(1 / extent.y)))
            return false;
        const auto m = projection(), pose = view();
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                if (!std::isfinite(m[i][j]) || !std::isfinite(pose[i][j]))
                    return false;
        for (int j = 0; j < 3; ++j) {
            const glm::vec3 axis(pose[0][j], pose[1][j], pose[2][j]);
            if (!(std::abs(glm::dot(axis, axis) - 1.f) <= .001f))
                return false;
        }
        return true;
    }

    [[nodiscard]] glm::mat4 view() const { return glm::lookAtRH(eye, eye + forward, up); }
    [[nodiscard]] glm::mat4 projection() const {
        if (orthographic()) {
            const auto extent = halfExtent();
            return glm::orthoRH_ZO(-extent.x, extent.x, -extent.y, extent.y, nearClip, farClip);
        }
        return glm::perspectiveRH_ZO(fovY, aspect, nearClip, farClip);
    }

    // Top-left normalized coordinates. Use the unjittered lens so a stationary
    // cursor keeps the same ray as temporal samples move across a pixel. The
    // basis comes from view(), whose direction rounds far from the origin, so
    // picking follows the drawn image even there.
    [[nodiscard]] std::optional<Ray> ray(float u, float v) const {
        if (!(u >= 0 && u <= 1 && v >= 0 && v <= 1) || !valid())
            return std::nullopt;
        const auto pose = view();
        const glm::vec3 right(pose[0][0], pose[1][0], pose[2][0]);
        const glm::vec3 vertical(pose[0][1], pose[1][1], pose[2][1]);
        const glm::vec3 f(-pose[0][2], -pose[1][2], -pose[2][2]);
        const auto extent = halfExtent();
        const auto across = right * ((2 * u - 1) * extent.x) + vertical * ((1 - 2 * v) * extent.y);
        const auto finite = [](glm::vec3 p) {
            return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
        };
        if (orthographic()) {
            // Parallel rays along forward, from the near plane to the far plane.
            const auto origin = eye + across + f * nearClip;
            const auto distance = farClip - nearClip;
            if (!finite(origin) || !std::isfinite(distance) || !(distance > 0))
                return std::nullopt;
            return Ray{origin, f, distance};
        }
        // Clip planes measure forward depth. Off-axis rays travel farther.
        const auto delta = f + across;
        const auto length = glm::length(delta);
        const auto distance = (farClip - nearClip) * length;
        const auto origin = eye + delta * nearClip;
        if (!finite(origin) || !std::isfinite(length) || !std::isfinite(distance) || !(distance > 0))
            return std::nullopt;
        return Ray{origin, delta / length, distance};
    }

    // Uses the same unjittered matrices as the rasterized image. Returns no
    // value for an invalid lens, a nonfinite point, a perspective point on or
    // behind the eye plane or a result that overflows. A parallel lens places
    // every finite point and reports clipped depths through inside.
    [[nodiscard]] std::optional<Projection> project(glm::vec3 point) const {
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z) || !valid())
            return std::nullopt;
        const auto local = view() * glm::vec4(point, 1);
        const auto depth = -local.z;
        if (!std::isfinite(depth) || (!orthographic() && !(depth > 0)))
            return std::nullopt;
        const auto clip = projection() * local;
        const auto ndc = glm::vec2(clip) / clip.w;
        const glm::vec2 uv{.5f * ndc.x + .5f, .5f - .5f * ndc.y};
        if (!std::isfinite(uv.x) || !std::isfinite(uv.y))
            return std::nullopt;
        const bool inside =
            uv.x >= 0 && uv.x <= 1 && uv.y >= 0 && uv.y <= 1 && depth >= nearClip && depth <= farClip;
        return Projection{uv, depth, inside};
    }
};

// One-based Halton sample in pixel units, centred on the pixel.
[[nodiscard]] inline glm::vec2 haltonJitter(unsigned sample) {
    auto radical = [sample](unsigned base) {
        float a = 0, power = 1;
        for (unsigned n = sample; n > 0; n /= base) {
            power /= static_cast<float>(base);
            a += power * static_cast<float>(n % base);
        }
        return a - .5f;
    };
    return {radical(2), radical(3)};
}

// Zero-based, digitally shifted two-dimensional Sobol sequence. Each
// dyadic prefix fills its strata exactly once. Stay off sample boundaries.
[[nodiscard]] inline glm::vec2 sobolJitter(unsigned phase) {
    phase &= 255u;
    unsigned x = 128, y = 128, u = 128, v = 128;
    for (unsigned g = phase ^ (phase >> 1); g; g >>= 1) {
        if (g & 1u) {
            x ^= u;
            y ^= v;
        }
        u >>= 1;
        v ^= v >> 1;
    }
    return (glm::vec2(float(x), float(y)) + .5f) / 256.f - .5f;
}
// Focus and motion blur in the units of the renderer, for gpu::Finish::blur.
struct LensBlur {
    static constexpr float widest = 128; // Limit of gpu::Finish::maxBlurPixels. The layered blur has up to five rings of samples.
    float focusDistance = 1; // Depth in metres that stays sharp.
    float defocus = 0;       // Blur radius in pixels at infinite distance.
    float shutter = 0;       // Streak length in frames of motion.
    float maxBlurPixels = 12;
    bool limited = false; // The radius at infinite distance exceeds maxBlurPixels.
};
} // namespace raysynapse::render
