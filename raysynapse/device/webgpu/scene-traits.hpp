// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-programs.hpp"

// Capabilities of the WebGPU backend for the programs in passes/scene-programs.hpp. Independent of
// the API headers, so that tests can list the same programs.
namespace raysynapse::webgpu {
inline constexpr gpu::passes::programs::Traits sceneTraits{.packs = true, .solidPages = true, .inside = true, .cutsOnce = true, .wholeAir = true, .thinScaled = true};
} // namespace raysynapse::webgpu
