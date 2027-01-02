// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-programs.hpp"

// Program traits of D3D12 for passes/scene-programs.hpp. Independent of the API, so that tests can list the same
// programs.
namespace raysynapse::gpu::d3d12 {
inline constexpr passes::programs::Traits sceneTraits{.shorter = true, .litVertices = true, .layerVertices = true, .matches = true,
                                                      .points = passes::programs::Points::file, .solidPages = true, .positions = true,
                                                      .thinScaled = true};
} // namespace raysynapse::gpu::d3d12
