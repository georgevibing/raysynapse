// SPDX-License-Identifier: MIT
#pragma once

#include "types.hpp"
#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>

// What the steps that draw the scene say to an adapter: how a surface shall look, and where it draws.
namespace engine::gpu::rhi {

// What a step wants of a surface. Each look has programs of its own, for every shader and for one-sided and two-sided
// surfaces. A quality setting can leave a look out, and a host shader does not have to support all of them. What a
// single frame decides, such as light at the light points, an upscaler or parts that nothing uses, is not a look: an
// adapter picks among its versions of the same one.
enum class Look : std::uint8_t {
    // Depth alone.
    depth,        // Of surfaces that cover all of their triangles.
    cutDepth,     // Through the alpha test.
    // The light of the camera, in the colour and the motion.
    whole,        // With a depth of its own, and through the alpha test where a material has one.
    behind,       // For a depth that is there already. Writes none.
    cutSamples,   // Quality::sampleCutouts: `whole`, and each sample tests the alpha.
    joint,        // Quality::jointFiltering: `whole`, with the material and its light filtered together.
    skin,         // Quality::scatterBlur: the light that scatters goes into images of its own.
    thin,         // Scene::thin: the strips that cover a part of a pixel.
    // The surface alone, for a trace that starts there. It ends before the light.
    record,       // With a depth of its own.
    recordBehind, // For a depth that is there already.
    // Over the picture, without depth.
    blended,      // The motion of what is behind stays, except beside `coverage`.
    emitter,      // The history of what is behind goes too.
    coverage,     // Quality::separateCoverage: the other half of the samples of `blended`.
    // Quality::layerInspection: how often a pixel is covered.
    layers,
    cutLayers,    // The same for `cutSamples`.
    // Seen from a light or from above.
    sun,          // The reflective shadow map.
    page,         // A shadow page, or the map of what keeps rain away. Through the alpha test.
    solidPage,    // The same for surfaces that cover all of their triangles.
    marks         // Quality::outlineSamples: the number of an outline beside the depth.
};
inline constexpr std::array<std::string_view, 19> looks{
    "depth", "cutDepth", "whole", "behind", "cutSamples", "joint", "skin", "thin", "record", "recordBehind",
    "blended", "emitter", "coverage", "layers", "cutLayers", "sun", "page", "solidPage", "marks"};
static_assert(looks.size() == std::size_t(Look::marks) + 1 && looks[std::size_t(Look::record)] == "record" && looks.back() == "marks");
[[nodiscard]] constexpr std::string_view name(Look look) { return looks[std::size_t(look)]; }

// Where a step draws: the images, and the constants and tables of the view that belong to them. An adapter knows them by
// this name alone.
enum class Place : std::uint8_t {
    camera,     // The colour, the motion and the depth of the view.
    depth,      // That depth alone.
    capture,    // The images of the camera, for the surfaces that a trace starts from.
    mirror,     // The mirrored view.
    masks,      // The camera, and what an upscaler has to know about the surfaces in front.
    skin,       // The camera, and the images of the light that scatters.
    foreground, // Colour, motion and depth in the size of the display.
    sun,        // The reflective shadow map.
    layer       // One layer of the shadow pages.
};
inline constexpr std::array<std::string_view, 9> placeNames{"camera", "depth", "capture", "mirror", "masks", "skin", "foreground", "sun", "layer"};
static_assert(placeNames.size() == std::size_t(Place::layer) + 1 && placeNames[std::size_t(Place::masks)] == "masks" && placeNames.back() == "layer");
[[nodiscard]] constexpr std::string_view name(Place place) { return placeNames[std::size_t(place)]; }
// For the switch of an adapter over the places. What falls through would draw into the images of the camera.
[[noreturn]] inline void unanswered(Place place) {
    throw std::logic_error("This graphics API has no images for the place \"" + std::string(name(place)) + "\"");
}

// What becomes of the content of an image around a pass.
struct Keep {
    bool before = false; // The pass goes on with what is there. Otherwise it clears the image.
    bool after = true;   // A later step reads what the pass leaves. Otherwise nobody does, and an adapter can drop it.
};
// How a pass at a place starts and ends.
struct Opening {
    const char* label;   // A literal, for the times of the passes and the report on a lost device.
    Place place;
    Extent size{};       // What the draws cover, from the upper left corner. Zero is all of the place.
    unsigned layer = 0;  // Of the shadow pages.
    unsigned change = 0; // Of the layers that this frame draws. Its constants stand there.
    Keep colour{}, depth{};
};
// Whether a pass goes on with the place that is open.
[[nodiscard]] constexpr bool goesOn(const Opening& open, const Opening& next) {
    return next.place == open.place && next.layer == open.layer && next.size == open.size && next.colour.before && next.depth.before;
}

} // namespace engine::gpu::rhi
