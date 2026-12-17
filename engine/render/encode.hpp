#pragma once

#include "scene.hpp"
#include <limits>
#include <span>
#include <stdexcept>

namespace engine::render {
// Encode one ordered pass. A material's pipeline and resource bindings must
// be stable within the pass. The original draw ID also indexes instance data.
template <class Bind, class Emit>
inline void encodeIndexed(std::span<const Draw> draws, std::span<const unsigned> ids, Bind&& bind,
                          Emit&& emit) {
    auto previous = std::numeric_limits<std::uint32_t>::max();
    for (const auto id : ids) {
        if (id >= draws.size())
            throw std::out_of_range("Invalid draw ID");
        const auto& draw = draws[id];
        if (previous != draw.material) {
            bind(id, draw.material);
            previous = draw.material;
        }
        emit(id, draw.firstIndex, draw.indexCount);
    }
}
} // namespace engine::render
