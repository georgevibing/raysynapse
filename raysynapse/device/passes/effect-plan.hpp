// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstdint>

// Which effects of effect-set.hpp a pipeline creates, and why a requested one is left out. A setting that directly names
// its effect, such as Quality::focusBlur, is not repeated here. The rules are in ../effect-plan.cpp, because a pass does
// not include the pipeline. A frame can still omit an effect, which the state of that effect then reports.
namespace raysynapse::gpu {
struct Quality;
namespace passes::effects {
// Device limits for programs. A backend sets those that its API has.
struct Limits {
    static constexpr std::uint64_t none = ~std::uint64_t(0);
    std::uint64_t buffers = none;     // Storage buffers per shader stage.
    std::uint64_t tables = none;      // Bind groups or descriptor sets bound at once.
    std::uint64_t constants = none;   // Bytes of one uniform buffer binding.
    std::uint64_t binding = none;     // Bytes of one storage buffer binding.
    std::uint64_t groups = none;      // Workgroups of one dispatch per dimension.
    std::uint64_t invocations = none; // Invocations of one workgroup.
    std::uint64_t streams = none;     // Vertex buffers of a draw.
    std::uint64_t attributes = none;  // Vertex attributes of a program.
};
// Capabilities of the device, properties of the scene and available files.
struct Abilities {
    Limits limits{};
    bool traces = false;      // The camera traces rays, and no view of the light is drawn.
    bool pointsAlone = true;  // The camera has programs that read light points without shadow pages.
    bool seeing = false;      // A host shader reads the image behind its surface.
    bool rayShadows = false;  // The device and the programs support Quality::rayShadows.
    bool upscales = false;    // An upscaler can use the image of this raster profile, including its depth.
    // What the scene, the settings or the files lack for them, or null. See detail::geometryObstacle and cullingObstacle.
    const char* clusters = nullptr;
    const char* hiding = nullptr;
};
struct Plan {
    const char* noClusters = nullptr; // Why Quality::virtualGeometry is inactive. Null if it is active or was not requested.
    const char* noHiding = nullptr;   // Why occlusion culling is inactive, or null.
    bool picks = false;       // Clusters are selected on the GPU.
    bool hiding = false;      // Occluded objects are skipped.
    bool farthest = false;    // The depth pyramid that both of them read.
    bool hosted = false;      // A camera resolve of the host, or a field that needs it.
    bool lightPoints = false; // Probes and occlusion are evaluated at a quarter of the pixels.
    bool bounce = false;      // Light between surfaces.
    bool contacts = false;    // Contact shadows.
    bool air = false;         // The air buffer with its header, also without fog.
    bool sceneCopy = false;   // The copy of the scene behind glass.
    bool history = false;     // A view keeps its temporal history, and so do poses and reflections.
    // Requirements for the camera depth. A backend creates its images and passes for them, independent of the effects.
    bool depthBefore = false; // An effect reads it before the surfaces draw.
    bool depthFirst = false;  // A depth prepass, for such an effect or for a second cluster round.
    bool depthAfter = false;  // An effect reads it after the surfaces are drawn.
    bool resumes = false;     // Blended surfaces can continue in another pass, as `split` in frame-steps.hpp requests.
    // Sample counts of the raster profiles that are available from the start. 0 if there is no second one.
    std::array<unsigned, 2> samples{};
    [[nodiscard]] bool draws(unsigned count) const { return count && (samples[0] == count || samples[1] == count); }
};
[[nodiscard]] Plan plan(const Quality& quality, const Abilities& abilities);
} // namespace passes::effects
} // namespace raysynapse::gpu
