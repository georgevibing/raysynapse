// SPDX-License-Identifier: MIT
#pragma once

#include "../pipeline-storage.hpp"

namespace raysynapse::gpu::d3d12::cache {

// Process totals since start. Every build with the cache enabled and a complete
// key adds one hit or one miss. All values stay zero while the cache is disabled.
struct Stats {
    std::uint64_t hits = 0;     // Created from a stored blob that the driver accepted.
    std::uint64_t misses = 0;   // Compiled normally, including after a rejected blob.
    std::uint64_t stores = 0;   // New entries written.
    std::uint64_t rejected = 0; // Corrupt files and blobs refused by the runtime or driver.
    std::uint64_t evicted = 0;  // Entries removed to respect the limits.
    std::uint64_t bypassed = 0; // Compiled normally because the state had no complete key.
    std::uint64_t failures = 0; // Setting, file or driver query errors. Rendering continues.
    bool operator==(const Stats&) const = default;
};
// Defined by RaySynapse::device on Windows. Safe from any thread.
[[nodiscard]] Stats stats() noexcept;

// Keep the original D3D12 names for hosts and tools.
using pipeline_storage::Digest;
using pipeline_storage::Hasher;
using pipeline_storage::digest;
using pipeline_storage::Limits;
using pipeline_storage::MAGIC;
using pipeline_storage::HEADER;
using pipeline_storage::fileName;
using pipeline_storage::encode;
using pipeline_storage::decode;
using pipeline_storage::Load;
using pipeline_storage::Loaded;
using pipeline_storage::load;
using pipeline_storage::discard;
using pipeline_storage::Trimmed;
using pipeline_storage::trim;
using pipeline_storage::Store;
using pipeline_storage::Stored;
using pipeline_storage::store;

namespace detail {
using pipeline_storage::detail::MAX_PAYLOAD;
using pipeline_storage::detail::ParsedHeader;
using pipeline_storage::detail::makeHeader;
using pipeline_storage::detail::parseHeader;
using pipeline_storage::detail::owned;
using pipeline_storage::detail::ENTRY_NAME;
using pipeline_storage::detail::TEMP_NAME;
} // namespace detail

} // namespace raysynapse::gpu::d3d12::cache
