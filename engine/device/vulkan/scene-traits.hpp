// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-programs.hpp"

// What Vulkan has of the programs in passes/scene-programs.hpp. It names nothing of the API, so a test lists the same ones.
namespace engine::gpu::vk {
// `independentBlend`: the device blends each target in its own way.
[[nodiscard]] constexpr passes::programs::Traits sceneTraits(bool independentBlend) {
    return {.packs = true, .points = passes::programs::Points::parts, .setsDepth = true, .holes = true, .lobedEmitters = true, .splitBlend = !independentBlend};
}
} // namespace engine::gpu::vk
