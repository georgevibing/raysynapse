// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-programs.hpp"

// What Direct3D 12 has of the programs in passes/scene-programs.hpp. It names nothing of the API, so a test lists the same ones.
namespace engine::gpu::d3d12 {
inline constexpr passes::programs::Traits sceneTraits{.shorter = true, .litVertices = true, .layerVertices = true, .matches = true,
                                                      .points = passes::programs::Points::file, .solidPages = true, .positions = true,
                                                      .thinScaled = true};
} // namespace engine::gpu::d3d12
