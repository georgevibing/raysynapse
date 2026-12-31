// SPDX-License-Identifier: MIT
#pragma once

#include "graphics.hpp"

namespace engine::gpu::vk {
// Shared by depth-pyramid culling, contact shadows and early lighting passes.
Pass depthOnlyPass(VkDevice device, VkFormat depth, VkSampleCountFlagBits samples, bool load = false);
void restoreDepth(VkCommandBuffer, const Image& depth);
} // namespace engine::gpu::vk
