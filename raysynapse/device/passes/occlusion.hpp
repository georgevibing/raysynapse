// SPDX-License-Identifier: MIT
#pragma once

#include "../light-points.hpp"
#include "../rhi/types.hpp"
#include "lighting.hpp"

namespace raysynapse::gpu::passes::occlusion {

// The ambient occlusion that the camera of a view reads: horizon samples at light points in the light buffer, or a field
// with one value per pixel, which keeps a history for the next frame.
enum class Source : std::uint8_t { none, points, field };
struct Choice {
    Source source = Source::none;
    bool rays = false;  // The field filters rays that start at light points.
    bool early = false; // Such a field can run before the camera pass when it has no history. Not for a mirrored view.
    // The view reads its light points directly once accepted, and releases its field with the history.
    [[nodiscard]] bool retires() const { return source == Source::points; }
};
[[nodiscard]] inline Choice choose(const lighting::Points& points, const AmbientOcclusion& settings,
                                   bool available, bool mirrored) {
    if (!available || !settings.enabled)
        return {};
    if (lighting::draws(points).horizon)
        return {.source = Source::points};
    return {.source = Source::field, .rays = points.traced, .early = points.traced && !mirrored};
}

// Parameters of a view in this frame.
struct Seen {
    rhi::Extent size;
    detail::OcclusionCamera camera;
    bool cut = false, reset = false, accumulate = false;
};

struct Layout {
    rhi::Extent view{};
    std::uint64_t scratch = 0, field = 0, points = 0;

    Layout() = default;
    Layout(unsigned width, unsigned height, bool atPoints) : view{width, height} {
        // Shader indices are words. Even the final header and point layer must fit.
        const auto pixels = std::uint64_t(width) * height;
        if (!width || !height || width > 8 * 65535 || height > 8 * 65535 ||
            pixels > UINT32_MAX - detail::occlusionHeader)
            throw std::invalid_argument("Invalid occlusion field size");
        field = (pixels + detail::occlusionHeader) * 4;
        scratch = detail::occlusionRaw(width, height, atPoints) * 4;
        if (atPoints) {
            const auto blocks = detail::pointLayout(width, height);
            points = std::uint64_t(blocks.across) * blocks.down * detail::pointLayers * detail::pointWords * 4;
        }
    }
};

// A cut can use this frame's full prepass. Ordinary draws read the last
// accepted camera. Recording a rejected frame only touches the inactive side.
struct Work {
    Layout size{};
    AmbientOcclusion settings{};
    detail::OcclusionStep step{};

    Work() = default;
    Work(Layout layout, const detail::OcclusionTrack& track, const AmbientOcclusion& effect, bool cut,
         bool reset, const detail::OcclusionCamera& camera, bool accumulate, bool earlyPoints)
        : size(layout), settings(effect),
          step(detail::occlusionStep(track, effect, size.view.width, size.view.height, cut, reset, camera,
                                     accumulate, earlyPoints && size.points)) {
        if (!size.field || !size.scratch)
            throw std::invalid_argument("Invalid occlusion field size");
        if (size.points && !traced())
            throw std::invalid_argument("Only traced occlusion filters light points");
    }

    [[nodiscard]] bool traced() const { return settings.quality == OcclusionQuality::traced; }
    [[nodiscard]] glm::vec4 constant() const {
        return detail::occlusionConstant(step, settings, size.view.width, size.view.height);
    }

    template<class Frame>
    detail::OcclusionFrame lens(const Frame& frame, bool reverse, bool lampMoved,
                                std::uint64_t firstByte, std::uint64_t lightBytes) const {
        if (!step.run)
            throw std::logic_error("Unexpected occlusion recording");
        auto result = detail::occlusionFrame(frame.vp, glm::vec3(frame.eyeTime), {frame.jitter.z, frame.jitter.w},
                                              size.view.width, size.view.height, settings, step.history,
                                              step.history, unsigned(frame.temporal.y), reverse);
        if (traced()) {
            // The camera and the ray pass share the probe table and its word offsets.
            result.control.y = lampMoved ? 5.f : 15.f;
            result.control.z = float(step.frame);
            result.depth.w = -frame.bounce.w;
            if (!(result.depth.w >= 0 && double(result.depth.w) < double(lightBytes / 4)))
                throw std::invalid_argument("Occlusion probe table outside light buffer");
            if (size.points) {
                if (!firstByte || firstByte % 4 || !rhi::ByteRange{firstByte, size.points}.fits(lightBytes) ||
                    (firstByte + size.points) / 4 > UINT32_MAX || double(float(firstByte / 4)) != double(firstByte / 4))
                    throw std::invalid_argument("Occlusion points outside light buffer");
                result.eye.w = float(firstByte / 4);
            }
        }
        return result;
    }

    // Only the tiled smoother gathers both layers in a single group. The
    // portable shader reads each layer separately. Both finish at pixel rate.
    // The first step reads nothing that another step wrote.
    template<class Program, class Dispatch>
    void record(const Program& horizon, const Program& rays, const Program& filter,
                const Program& pointRays, const Program& smooth, const Program& pointFilter,
                bool tiled, Dispatch dispatch) {
        if (!step.run || recorded)
            throw std::logic_error("Unexpected occlusion recording");
        const auto [width, height] = size.view;
        const glm::uvec3 pixels{(width + 7) / 8, (height + 7) / 8, 1};
        if (size.points) {
            const auto blocks = detail::pointLayout(width, height);
            glm::uvec3 groups{(blocks.across + 7) / 8, (blocks.down + 7) / 8, detail::pointLayers};
            dispatch(pointRays, groups, true);
            if (tiled)
                groups.z = 1;
            dispatch(smooth, groups, false);
        } else {
            dispatch(traced() ? rays : horizon, pixels, true);
        }
        dispatch(size.points ? pointFilter : filter, pixels, false);
        recorded = true;
    }

    void submitted(detail::OcclusionTrack& track) noexcept {
        if (!step.run)
            track.valid = false;
        else if (recorded) {
            detail::occlusionRecorded(track, settings, size.view.width, size.view.height, step);
            recorded = false;
        }
    }

  private:
    bool recorded = false;
};

} // namespace raysynapse::gpu::passes::occlusion
