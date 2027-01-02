#pragma once
#include "vendor.hpp"

namespace raysynapse::gpu::d3d12::upscale::vendor {
struct RuntimeRead {
    Runtime runtime;
    Reason reason = Reason::none;
    std::string detail;
    explicit operator bool() const { return reason == Reason::none; }
};

// Read the finished game's packaged provider lock, upscale-runtime.json.
// expectedProvider is exactly "nvidia" or "amd". Reads at most 64 KiB of JSON
// and 32 directory entries; no DLL is loaded, hashed or executed here. The
// native RuntimeLease subsequently verifies each DLL's signature/version/hash
// with held read handles. Missing/malformed files return a named refusal.
// Call only for a requested, compiled provider; disabled startup does no I/O.
[[nodiscard]] RuntimeRead readRuntime(const std::filesystem::path& directory,
                                      std::string_view expectedProvider);
} // namespace raysynapse::gpu::d3d12::upscale::vendor
