// SPDX-License-Identifier: MIT
#pragma once

#include "types.hpp"
#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>

// Tells a backend how a scene pass shades its surfaces and which images it draws into.
namespace raysynapse::gpu::rhi {

// Shading variant of a scene pass. Each has its own programs, per shader and for one-sided and two-sided surfaces. A
// quality setting can leave a variant out, and a host shader need not support all of them. Choices of a single frame, such
// as light from light points, an upscaler or unused features, are not variants: the backend selects a permutation for them.
enum class Look : std::uint8_t {
    // Depth only.
    depth,        // Without an alpha test.
    cutDepth,     // With an alpha test.
    // Camera shading: colour and motion vectors.
    whole,        // Writes depth. Tests alpha where a material needs it.
    behind,       // After a depth prepass. Writes no depth.
    cutSamples,   // Quality::sampleCutouts: `whole`, with an alpha test per sample.
    joint,        // Quality::jointFiltering: `whole`, with the material and its light filtered together.
    skin,         // Quality::scatterBlur: writes scattered light to separate images.
    thin,         // Scene::thin: strips with partial pixel coverage.
    // Surface attributes without lighting, as the start of a trace.
    record,       // Writes depth.
    recordBehind, // After a depth prepass. Writes no depth.
    // Blended over the picture. No depth writes.
    blended,      // Keeps the motion of what is behind, except with `coverage`.
    emitter,      // Also resets the temporal history of what is behind.
    coverage,     // Quality::separateCoverage: the other half of the samples of `blended`.
    // Quality::layerInspection: number of layers per pixel.
    layers,
    cutLayers,    // The same for `cutSamples`.
    // Seen from a light or from above.
    sun,          // The reflective shadow map.
    page,         // A shadow page or the rain occlusion map. With an alpha test.
    solidPage,    // The same without an alpha test.
    marks         // Quality::outlineSamples: writes the outline number beside the depth.
};
inline constexpr std::array<std::string_view, 19> looks{
    "depth", "cutDepth", "whole", "behind", "cutSamples", "joint", "skin", "thin", "record", "recordBehind",
    "blended", "emitter", "coverage", "layers", "cutLayers", "sun", "page", "solidPage", "marks"};
static_assert(looks.size() == std::size_t(Look::marks) + 1 && looks[std::size_t(Look::record)] == "record" && looks.back() == "marks");
[[nodiscard]] constexpr std::string_view name(Look look) { return looks[std::size_t(look)]; }

// Render targets of a scene pass, with the constants and tables of the view that belong to them. A backend maps each value
// to its own resources.
enum class Place : std::uint8_t {
    camera,     // Colour, motion and depth of the view.
    depth,      // Depth of the view only.
    capture,    // Surface attributes of the camera view, for tracing.
    mirror,     // The mirrored view.
    masks,      // The camera targets, and the upscaler masks of the surfaces in front.
    skin,       // The camera targets, and the images of scattered light.
    foreground, // Colour, motion and depth at display resolution.
    sun,        // The reflective shadow map.
    layer       // One layer of the shadow pages.
};
inline constexpr std::array<std::string_view, 9> placeNames{"camera", "depth", "capture", "mirror", "masks", "skin", "foreground", "sun", "layer"};
static_assert(placeNames.size() == std::size_t(Place::layer) + 1 && placeNames[std::size_t(Place::masks)] == "masks" && placeNames.back() == "layer");
[[nodiscard]] constexpr std::string_view name(Place place) { return placeNames[std::size_t(place)]; }
// For a Place that a backend does not handle. Falling through would draw into the camera targets.
[[noreturn]] inline void unanswered(Place place) {
    throw std::logic_error("This graphics API has no images for the place \"" + std::string(name(place)) + "\"");
}

// Load and store behaviour of an image in a pass.
struct Keep {
    bool before = false; // Loads the existing content. Otherwise the pass clears the image.
    bool after = true;   // Stores the result for a later pass. Otherwise a backend may discard it.
};
// How a pass at a place begins and ends.
struct Opening {
    const char* label;   // A string literal, for pass timings and the device-lost report.
    Place place;
    Extent size{};       // Extent of the draws from the upper left corner. Zero for the whole place.
    unsigned layer = 0;  // Layer of the shadow pages.
    unsigned change = 0; // Index among the layers that this frame draws. Selects their constants.
    Keep colour{}, depth{};
};
// Whether `next` continues the pass that is open.
[[nodiscard]] constexpr bool goesOn(const Opening& open, const Opening& next) {
    return next.place == open.place && next.layer == open.layer && next.size == open.size && next.colour.before && next.depth.before;
}

} // namespace raysynapse::gpu::rhi
