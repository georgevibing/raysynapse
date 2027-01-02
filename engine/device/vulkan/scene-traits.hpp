// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-programs.hpp"

// Program traits of Vulkan for passes/scene-programs.hpp. Independent of the API, so that tests can list the same
// programs.
namespace engine::gpu::vk {
// `independentBlend`: the device supports a separate blend state per target.
[[nodiscard]] constexpr passes::programs::Traits sceneTraits(bool independentBlend) {
    return {.packs = true, .points = passes::programs::Points::parts, .setsDepth = true, .holes = true, .lobedEmitters = true, .splitBlend = !independentBlend};
}
} // namespace engine::gpu::vk
