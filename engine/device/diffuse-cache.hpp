// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace engine::gpu::detail {
// Relocate one complete, internally built mesh from the previous packing.
// The nine words before the root hold eight absolute sample addresses
// (zero means absent) and a float area. Every node has an absolute end
// address and a leaf count. Triangles themselves contain only floats.
inline unsigned copyDiffuseTree(std::span<const std::uint32_t> old, unsigned root, unsigned base,
                                std::vector<std::uint32_t>& next) {
    const unsigned start = root - base - 9;
    const unsigned end = old[root - base + 3] - base;
    const auto at = unsigned(next.size());
    next.insert(next.end(), old.begin() + start, old.begin() + end);
    if (at == start)
        return root;
    const auto move = [start, at](unsigned address) { return address - start + at; };
    for (unsigned i = at; i < at + 8; ++i)
        if (next[i])
            next[i] = move(next[i]);
    for (auto node = at + 9; node < next.size(); node += 8 + next[node + 7] * 9)
        next[node + 3] = move(next[node + 3]);
    return move(root);
}
} // namespace engine::gpu::detail
