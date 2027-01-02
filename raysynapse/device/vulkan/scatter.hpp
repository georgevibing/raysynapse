// SPDX-License-Identifier: MIT
#pragma once

#include "graphics.hpp"

namespace raysynapse::gpu::vk {
// Render pass for opaque scattering surfaces. Writes colour, motion and depth, and stores diffuse light and albedo
// separately for passes/scatter.hpp. Those two attachments precede the depth.
Pass scatterPass(VkDevice, VkFormat depth, VkSampleCountFlagBits);
} // namespace raysynapse::gpu::vk
