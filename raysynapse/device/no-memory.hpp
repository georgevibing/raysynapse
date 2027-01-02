// SPDX-License-Identifier: MIT
#pragma once

#include <stdexcept>

namespace raysynapse::gpu {
// Thrown by the Direct3D 12 and Vulkan backends when a required allocation fails, such as a table. The device stays
// usable. Optional resources are requested with rhi::Fit instead.
class NoMemory : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};
} // namespace raysynapse::gpu
