// SPDX-License-Identifier: MIT
#pragma once
#include "temporal.hpp"
#include "../device.hpp"

namespace raysynapse::gpu {
struct Effects;

namespace passes::view {
// What the last frame of a camera left for this one. Each effect queries the part that it reads, so that a new image
// history does not reset fog and occlusion.
struct History {
    bool drawn = true;   // The images of the camera hold a frame, and the caller keeps that view as the previous one.
    bool picture = true; // The previous resolved image has the format that this frame reads.

    [[nodiscard]] constexpr bool color() const { return drawn && picture; }
    // Occlusion reprojects its last field with the motion since the view that the caller kept.
    [[nodiscard]] constexpr bool cutsOcclusion(bool effectCut) const { return effectCut || !drawn; }
    // Fog keeps the camera of its last update and compares it itself. See detail::fogCut.
    [[nodiscard]] static constexpr bool cutsFog(bool effectCut) { return effectCut; }
};
} // namespace passes::view

namespace detail {
struct Constants;
// transport.hpp holds this function and those that complete its result. A pass does not include the pipeline.
Constants constants(const render::FramePacket<1>& packet, const Lighting& lighting, const Effects& effects,
                    unsigned resolution, unsigned firstDraw);

// What only a backend knows about the view that it records. viewConstants applies the rules.
struct ViewState {
    unsigned shadowResolution = 0, firstDraw = 0; // See constants.
    unsigned samples = 1;                         // Of the scene pass.
    glm::uvec2 output{0};                         // The output image in pixels.
    bool fsr = false;                             // FSR produces the output of this camera.
    bool defocused = false;                       // Depth of field is drawn in separate layers.
    bool supersampled = false, history = true;    // `supersampled`: the history has a finer part. `history`: it contains an image.
    bool photometric = false;                     // The view has a light buffer.
    bool environment = false;                     // An environment map or the open sky lights surfaces.
    bool strands = false;                         // A material that draws has hair lobes.
    bool alternate = false, thin = false;         // `alternate`: separate coverage for blended draws. `thin`: thin draws with a width.
    bool atmosphere = false, pages = false, reversed = false;
};

// The constants of one camera, complete except for the display gain and the atlas of the open sky. Later steps depend on
// values written by earlier ones. The reversed depth is applied last, so `vp` afterwards matches the depth that is drawn.
template<class Packet>
[[nodiscard]] auto viewConstants(const Packet& packet, const Lighting& light, const Effects& effects, const ViewState& view) {
    auto frame = constants(packet, light, effects, view.shadowResolution, view.firstDraw);
    if (view.fsr) {
        frame.spare[0].x = packet.upscaleDetailBias;
        frame.spare[0].y = 1;
    }
    if (view.defocused)
        frame.optics.y = 0; // The resolve then draws motion streaks only.
    frame.temporal.x = std::min(frame.temporal.x, packet.memory);
    const bool resolves = packet.temporal.scale != decltype(packet.temporal.scale)::off;
    if (resolves)
        passes::temporal::Feedback{view.supersampled, packet.temporal.splitCoverage, packet.unchangedSurfaces,
                                   packet.accumulate, packet.recoverEdges, packet.resetDetail}
            .configure(frame.finishBloom.w, frame.temporal.x, frame.reserved[2], view.output.x, view.output.y);
    if (!view.history)
        frame.temporal.x = 0; // Ignores the history state of the caller.
    frame.direction.w = float(packet.shadeOffset);
    frame.scene.x = float(view.samples);
    // A negative value is the offset of bounce light after the local lights. The grid has priority over supplied
    // rectangles.
    if (packet.diffuseOffset)
        frame.bounce.w = -float(packet.diffuseBegin() / 4);
    else if (packet.patchOffset)
        frame.bounce.w = -float(packet.patchOffset);
    if (view.photometric) {
        configurePhotometry(frame, effects, view.environment, packet.hasLocalLights(), packet.reconstructSpots, view.strands);
        if (packet.plainSpots)
            frame.reserved[0].x = 2;
        frame.radiance.w = layerWord(light, packet.layeredLamps);
    }
    if (view.alternate)
        frame.reserved[3].w = 1;
    else if (view.thin && view.samples == 1 && resolves)
        frame.reserved[3].w = packet.temporal.splitCoverage ? -1.f : -2.f;
    if (view.atmosphere)
        configureAtmosphere(frame, effects); // After Feedback, which uses reserved[2].zw for the output size.
    if (view.pages)
        frame.reserved[2].x = 1; // Enables the page table in shadow-pages.slang.
    if (view.reversed)
        reverseDepth(frame, packet.clipPlanes);
    return frame;
}
} // namespace detail
} // namespace raysynapse::gpu
