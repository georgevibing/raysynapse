// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-programs.hpp"

// What a browser has of the programs in passes/scene-programs.hpp. It names nothing of the API, so a test lists the same ones.
namespace engine::webgpu {
inline constexpr gpu::passes::programs::Traits sceneTraits{.packs = true, .solidPages = true, .inside = true, .cutsOnce = true, .wholeAir = true, .thinScaled = true};
} // namespace engine::webgpu
