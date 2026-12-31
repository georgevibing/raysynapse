// SPDX-License-Identifier: MIT
#pragma once

#include "../../render/scene.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

// The rows of light baked at the vertices, as native vertex buffers hold them. A large scene in which every lamp is open keeps
// the bounce and the sky alone and one open lamp value for all vertices. That saves a third of the memory.
namespace engine::gpu::passes::baked {

struct BounceSky {
    std::uint32_t bounce;
    float sky;
};
using Lamps = decltype(render::BakedLight::lamps);
static_assert(sizeof(BounceSky) == 8 && sizeof(Lamps) == 4 && sizeof(render::BakedLight) == 12);
inline constexpr Lamps open = render::BakedLight{}.lamps;

// Rows between one check for an early end and the next, and the room on the stack for packed ones.
inline constexpr std::size_t block = 1024;

// Whether no lamp is covered at these vertices. Rows after the last one of the scene are neutral, so they count as open.
[[nodiscard]] inline bool allOpen(const render::Scene& scene, std::size_t first, std::size_t count) {
    for (const auto end = first + count; first < end; first += block) {
        bool clear = true;
        render::detail::writeBaked(scene, first, std::min(block, end - first), [&](std::size_t, std::span<const render::BakedLight> rows) {
            clear = clear && std::ranges::all_of(rows, [](const auto& row) { return row.lamps == open; });
        });
        if (!clear)
            return false;
    }
    return true;
}

// The one more buffer costs at least a page of 64 KiB. From this many vertices on it buys back four of them or more.
[[nodiscard]] inline bool splits(const render::Scene& scene) {
    return scene.vertices.size() >= 65536 && allOpen(scene, 0, scene.vertices.size());
}
[[nodiscard]] constexpr std::size_t stride(bool split) { return split ? sizeof(BounceSky) : sizeof(render::BakedLight); }

// Sends rows of one kind: BakedLight, BounceSky or Lamps. `to(data, bytes, offset)` copies before it returns, the offset counts
// from the first row. No memory is allocated, also when one range covers the whole scene.
template<class Row, class To>
void write(const render::Scene& scene, std::size_t first, std::size_t count, To&& to) {
    render::detail::writeBaked(scene, first, count, [&](std::size_t at, std::span<const render::BakedLight> rows) {
        auto offset = (at - first) * sizeof(Row);
        if constexpr (std::is_same_v<Row, render::BakedLight>) {
            to(rows.data(), rows.size_bytes(), offset);
        } else {
            std::array<Row, block> packed;
            while (!rows.empty()) {
                const auto n = std::min(rows.size(), packed.size());
                for (std::size_t i = 0; i < n; ++i)
                    if constexpr (std::is_same_v<Row, Lamps>)
                        packed[i] = rows[i].lamps;
                    else
                        packed[i] = {rows[i].bounce, rows[i].sky};
                to(packed.data(), n * sizeof(Row), offset);
                offset += n * sizeof(Row);
                rows = rows.subspan(n);
            }
        }
    });
}

// The buffer with the bounce, which also holds the lamps unless they have one of their own.
template<class To>
void write(const render::Scene& scene, std::size_t first, std::size_t count, bool split, To&& to) {
    split ? write<BounceSky>(scene, first, count, to) : write<render::BakedLight>(scene, first, count, to);
}

} // namespace engine::gpu::passes::baked
