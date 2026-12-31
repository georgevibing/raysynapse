// SPDX-License-Identifier: MIT
#pragma once

#include "../graph/plan.hpp"

namespace engine::gpu::passes {

// What an effect takes from the rest of a frame, in the words of the graph: how its first step uses the resource and how
// its last one leaves it. An effect orders its own steps. A frame orders whole effects by these lists.
struct Outside {
    const char* name;
    graph::State first, last;
    bool written = false;
};
inline constexpr graph::State colour{graph::Stage::attachment, graph::Access::color, graph::Layout::color};
[[nodiscard]] constexpr graph::State sampled(graph::Stage stage) {
    return {stage, graph::Access::sample, graph::Layout::sampled};
}

} // namespace engine::gpu::passes
