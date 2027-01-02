#pragma once
// Diagnostic layers of the image. Select one with Finish::layer.
#include <optional>
#include <span>
#include <string_view>

namespace raysynapse::gpu {
// Diagnostic output that a camera shows instead of the finished image. Animation and simulation
// continue. pictureLayers() has the display names. See docs/picture-layers.md.
enum class PictureLayer {
    finished = 0,       // The finished image.
    brightness = 1,     // Light after exposure, in false colours.
    motion = 2,         // Screen motion of each pixel since the last frame.
    depth = 3,          // Distance from the camera.
    history = 4,        // Weight of earlier frames in each pixel.
    headroom = 5,       // Light above display white.
    normals = 6,        // World-space surface normals, including normal maps.
    textureDetail = 7,  // Mip level of the texture that is read.
    overdraw = 8,       // Number of surfaces drawn over each pixel. Requires Quality::layerInspection.
    baseColor = 9,      // Base colour without light.
    roughness = 10,     // Black is smooth and white is rough.
    metalness = 11,     // White is metal.
    occlusion = 12,     // Ambient occlusion of the material.
    emission = 13,      // Emitted light.
    triangles = 14,     // Each triangle coloured by its normal.
    facing = 15,        // Front faces blue, back faces red.
    objects = 16,       // Every instance in a distinct colour.
    textureSpace = 17,  // Texture coordinates as a checkerboard, eight squares per repeat.
    sunMaps = 18,       // Shadow map of the sun that is sampled. Grey samples none.
    clusters = 19,      // Every cluster of virtual geometry in a distinct colour. Grey for triangles.
    light = 32,         // Light alone, on matte grey surfaces.
    faults = 33,        // NaN, infinite or negative light, in magenta.
};
struct PictureLayerName {
    PictureLayer layer;
    const char* name;  // Stable identifier, the same as in the enum: "baseColor".
    const char* shows; // One-line description for display.
};
// All layers in the order for cycling through them. The finished image is first.
[[nodiscard]] std::span<const PictureLayerName> pictureLayers() noexcept;
[[nodiscard]] const char* pictureLayerName(PictureLayer layer) noexcept;
[[nodiscard]] std::optional<PictureLayer> pictureLayerNamed(std::string_view name) noexcept;
} // namespace raysynapse::gpu
