// SPDX-License-Identifier: MIT
#pragma once
#include "../passes/depth-pyramid.hpp"
#include "../passes/hidden-objects.hpp"
#include "effects.hpp"

namespace engine::gpu::vk {
// One for each view, which clusters and hidden objects share.
struct DepthPyramid : passes::visibility::DepthPyramid<EffectContext> {};
struct HiddenObjects : passes::visibility::HiddenObjects<EffectContext> {
    passes::visibility::MemoryWait wait;
};
} // namespace engine::gpu::vk
