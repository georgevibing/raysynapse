// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>

namespace engine::gpu::detail {
// A finished picture of a window or a view, read back by the adapter one row at a time.
struct PictureRows {
    std::uint32_t width = 0, height = 0;
    bool linear = false;  // Four half floats of scRGB in a pixel, from an HDR surface. Otherwise RGBA8 that is ready to show.
    float paperWhite = 0; // In nits, for a PNG of a linear picture: this becomes display white and brighter light clips.
    std::function<void(std::uint32_t y, std::span<std::byte> row)> read;
};
// Writes a PNG, or the linear values as they are to a .pfm path. Makes the folder.
void savePicture(const std::filesystem::path& path, const PictureRows& picture);
} // namespace engine::gpu::detail
