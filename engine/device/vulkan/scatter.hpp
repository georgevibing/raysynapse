// SPDX-License-Identifier: MIT
#pragma once

#include "graphics.hpp"

namespace engine::gpu::vk {
// The pass that draws opaque scattering surfaces into the picture, its motion and its depth, and keeps their diffuse
// light and colour apart for passes/scatter.hpp. The two images come before the depth.
Pass scatterPass(VkDevice, VkFormat depth, VkSampleCountFlagBits);
} // namespace engine::gpu::vk
