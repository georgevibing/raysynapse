// SPDX-License-Identifier: MIT
#pragma once

#include <filesystem>

namespace raysynapse::gpu::vk {
class Context;
struct Image;

// Preserve TRANSFER_SRC_OPTIMAL, including with a swapchain. Capture RGBA8
// directly or convert scRGB to a paper-white PNG or raw linear RGB .pfm.
void capture(Context&, const Image& color, const std::filesystem::path& path, float paperWhite = 0);
} // namespace raysynapse::gpu::vk
