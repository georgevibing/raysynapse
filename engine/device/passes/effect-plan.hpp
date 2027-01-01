// SPDX-License-Identifier: MIT
#pragma once
#include <array>
#include <cstdint>

// Which effects of effect-set.hpp a pipeline is made with, and why one that a game asked for is left out. A setting that
// names its effect decides it alone, such as Quality::focusBlur, so it is not repeated here. The rules are in
// ../effect-plan.cpp, because a pass does not include the pipeline. A frame can still do without an effect. The state of
// that effect says so.
namespace engine::gpu {
struct Quality;
namespace passes::effects {
// The largest numbers that a program may use. An adapter names those that its API limits.
struct Limits {
    static constexpr std::uint64_t none = ~std::uint64_t(0);
    std::uint64_t buffers = none;     // Storage buffers of one stage.
    std::uint64_t tables = none;      // Groups of resources that are bound at once.
    std::uint64_t constants = none;   // Bytes of one block of constants.
    std::uint64_t binding = none;     // Bytes of one storage buffer.
    std::uint64_t groups = none;      // Groups that one dispatch starts along an axis.
    std::uint64_t invocations = none; // Of one group.
    std::uint64_t streams = none;     // Vertex buffers of a draw.
    std::uint64_t attributes = none;  // What a vertex program reads from them.
};
// Facts about a graphics card, the scene and the files beside a game.
struct Abilities {
    Limits limits{};
    bool traces = false;      // The camera follows rays, and nothing is drawn from the light.
    bool pointsAlone = true;  // The camera has programs that read the light points without shadow pages.
    bool seeing = false;      // A shader of the game reads the picture behind its surface.
    bool rayShadows = false;  // The card and the programs that Quality::rayShadows needs are there.
    bool upscales = false;    // An upscaler can take the picture of this raster profile, with its depth.
    // What the scene, the settings or the files lack for them, or null: detail::geometryObstacle and cullingObstacle.
    const char* clusters = nullptr;
    const char* hiding = nullptr;
};
struct Plan {
    const char* noClusters = nullptr; // Why Quality::virtualGeometry draws nothing. Null if it does, or nobody asked.
    const char* noHiding = nullptr;   // Why hidden objects are drawn, or null.
    bool picks = false;       // Clusters are chosen on the graphics card.
    bool hiding = false;      // Objects that others cover are left out.
    bool farthest = false;    // The depth pyramid that both of them read.
    bool hosted = false;      // A camera resolve of the game, or a field that needs it.
    bool lightPoints = false; // Probes and occlusion are looked up at a quarter of the pixels.
    bool bounce = false;      // Light between surfaces.
    bool contacts = false;    // Short shadows at the contact.
    bool air = false;         // The header that says how thick the air is, also without fog.
    bool sceneCopy = false;   // The picture behind glass.
    bool history = false;     // A view goes on from its earlier pictures, so poses and reflections keep theirs.
    // What the depth of a camera has to allow. An adapter makes its images and passes for that and asks no effect.
    bool depthBefore = false; // An effect reads it before the surfaces draw.
    bool depthFirst = false;  // It draws before them, for such an effect or to choose clusters again.
    bool depthAfter = false;  // An effect reads it once they have drawn.
    bool resumes = false;     // Blended surfaces can go on in another pass, as `split` in frame-steps.hpp asks.
    // Samples of a pixel in the raster profiles that can draw from the start. 0 where there is no second one.
    std::array<unsigned, 2> samples{};
    [[nodiscard]] bool draws(unsigned count) const { return count && (samples[0] == count || samples[1] == count); }
};
[[nodiscard]] Plan plan(const Quality& quality, const Abilities& abilities);
} // namespace passes::effects
} // namespace engine::gpu
