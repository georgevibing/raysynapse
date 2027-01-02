// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>

namespace raysynapse::gpu::detail {
// Final image of a window or a view, read back by the backend one row at a time.
struct PictureRows {
    std::uint32_t width = 0, height = 0;
    bool linear = false;  // Each pixel is four half floats of scRGB, from an HDR surface. Otherwise display-ready RGBA8.
    float paperWhite = 0; // Nits, for a PNG of a linear image: maps to display white, and brighter light clips.
    std::function<void(std::uint32_t y, std::span<std::byte> row)> read;
};
// Writes a PNG, or the unmodified linear values to a .pfm path. Creates the directory.
void savePicture(const std::filesystem::path& path, const PictureRows& picture);
} // namespace raysynapse::gpu::detail
