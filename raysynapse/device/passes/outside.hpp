// SPDX-License-Identifier: MIT
#pragma once

#include "../graph/plan.hpp"

namespace raysynapse::gpu::passes {

// What an effect uses from the rest of a frame, as graph states: the use by its first step, and the state in which its last
// step leaves it. Effects synchronize their own steps, and a frame synchronizes whole effects with these lists.
struct Outside {
    const char* name;
    graph::State first, last;
    bool written = false;
};
inline constexpr graph::State colour{graph::Stage::attachment, graph::Access::color, graph::Layout::color};
[[nodiscard]] constexpr graph::State sampled(graph::Stage stage) {
    return {stage, graph::Access::sample, graph::Layout::sampled};
}

} // namespace raysynapse::gpu::passes
