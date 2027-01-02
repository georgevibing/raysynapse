// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>

namespace raysynapse::gpu::vk::cache {

// Process totals. A driver may silently ignore a valid initial cache.
// No counter asserts that a shader was re-used or a compilation was skipped.
struct Stats {
    std::uint64_t created = 0;   // Logical devices with a cache.
    std::uint64_t loaded = 0;    // Caches created with validated initial data.
    std::uint64_t pipelines = 0; // Compute and graphics requests sent to a cache.
    std::uint64_t stores = 0;    // New or changed entries written.
    std::uint64_t rejected = 0;  // Bad files or initial data refused by the driver.
    std::uint64_t skipped = 0;   // No usable data or beyond the size limit.
    std::uint64_t evicted = 0;   // Entries removed to respect the limits.
    std::uint64_t failures = 0;  // Setting, file or driver errors.
    bool operator==(const Stats&) const = default;
};
// Safe from any thread. Zero while RAYSYNAPSE_PSO_CACHE has never been set.
[[nodiscard]] Stats stats() noexcept;

} // namespace raysynapse::gpu::vk::cache
