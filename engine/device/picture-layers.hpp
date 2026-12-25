#pragma once
// The layers of a picture that a camera can show alone. Choose one with Finish::layer.
#include <optional>
#include <span>
#include <string_view>

namespace engine::gpu {
// What a camera shows instead of the finished picture, to find out why it looks as it does. Everything
// still moves. Names for people and tools are in pictureLayers(). See docs/picture-layers.md.
enum class PictureLayer {
    finished = 0,       // The picture itself.
    brightness = 1,     // Light after exposure, in false colours.
    motion = 2,         // How far each pixel moved since the last frame.
    depth = 3,          // Distance from the camera.
    history = 4,        // How much of a pixel comes from earlier frames.
    headroom = 5,       // Light that is brighter than the screen's white.
    normals = 6,        // Which way surfaces face, with their normal maps.
    textureDetail = 7,  // The size of the texture level that is read.
    overdraw = 8,       // Surfaces drawn over each other. Requires Quality::layerInspection.
    baseColor = 9,      // Colour without light.
    roughness = 10,     // Black is smooth and white is rough.
    metalness = 11,     // White is metal.
    occlusion = 12,     // The occlusion that a material brings.
    emission = 13,      // Light that surfaces send out.
    triangles = 14,     // Each triangle in the colour of the way it faces.
    facing = 15,        // Front sides blue, back sides red.
    objects = 16,       // Every instance in a colour of its own.
    textureSpace = 17,  // Texture coordinates as a checkerboard, eight fields for one repeat.
    sunMaps = 18,       // Which shadow map of the sun a place reads. Grey reads none.
    light = 32,         // The light alone, on matte grey surfaces.
    faults = 33,        // Light that is no number, endless or below zero, in magenta.
};
struct PictureLayerName {
    PictureLayer layer;
    const char* name;  // Stable, and the same as in the enum: "baseColor".
    const char* shows; // One line for a person.
};
// All layers in the order in which a key should go through them. The finished picture is first.
[[nodiscard]] std::span<const PictureLayerName> pictureLayers() noexcept;
[[nodiscard]] const char* pictureLayerName(PictureLayer layer) noexcept;
[[nodiscard]] std::optional<PictureLayer> pictureLayerNamed(std::string_view name) noexcept;
} // namespace engine::gpu
