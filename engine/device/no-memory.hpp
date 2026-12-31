// SPDX-License-Identifier: MIT
#pragma once

#include <stdexcept>

namespace engine::gpu {
// Direct3D 12 and Vulkan throw it when a call finds no memory for what it makes, such as a table. The device goes on. What a
// picture can do without is asked for with rhi::Fit instead.
class NoMemory : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};
} // namespace engine::gpu
