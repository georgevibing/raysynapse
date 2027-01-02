#pragma once

#include "scene.hpp"
#include <limits>
#include <span>
#include <stdexcept>

namespace raysynapse::render {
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
// Merge only consecutive surviving draw IDs, with identical geometry and
// bindings. Never span a culling hole, reorder a pass or rewrite instance data.
template <class Bind, class Emit>
inline void encodeInstances(std::span<const Draw> draws, std::span<const unsigned> ids, bool enabled,
                            Bind&& bind, Emit&& emit) {
    if (!enabled)
        return encodeIndexed(draws, ids, bind, [&](unsigned id, unsigned first, unsigned count) {
            emit(id, first, count, 1u);
        });
    auto previous = std::numeric_limits<std::uint32_t>::max();
    while (!ids.empty()) {
        const auto id = ids.front();
        if (id >= draws.size())
            throw std::out_of_range("Invalid draw ID");
        const auto& d = draws[id];
        if (d.material != previous) {
            bind(id, d.material);
            previous = d.material;
        }
        unsigned length = 1;
        while (length != UINT32_MAX && length < ids.size() && length < draws.size() - id &&
               length <= UINT32_MAX - id && ids[length] == id + length) {
            const auto& next = draws[id + length];
            if (next.firstIndex != d.firstIndex || next.indexCount != d.indexCount ||
                next.material != d.material)
                break;
            ++length;
        }
        emit(id, d.firstIndex, d.indexCount, length);
        ids = ids.subspan(length);
    }
}
} // namespace raysynapse::render
