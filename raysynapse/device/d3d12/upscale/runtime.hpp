#pragma once
#include "vendor.hpp"
#include <memory>
#include <span>

namespace raysynapse::gpu::d3d12::upscale::vendor::detail {
// This validates the game-owned lock syntax only. Native trust is checked by
// RuntimeLease; a successful syntax check is never permission to load a file.
[[nodiscard]] Reason validateRuntimeManifest(const Runtime& runtime,
    std::span<const std::string_view> required, std::string& diagnostic);

// Pure decision shared by native observations and portable refusal tests.
[[nodiscard]] Reason verifyFileIdentity(const RuntimeFile& expected, bool embedded,
    bool chainTrusted, std::string_view actualSigner, std::string_view actualVersion,
    std::string_view actualHash, std::string& diagnostic);

// Owns read handles which deny replacement until every dependent module unloads.
// Verify once, before loading anything. Does not change DLL search paths or load
// a module. The exact set is checked before any file can execute.
class RuntimeLease final {
  public:
    RuntimeLease();
    ~RuntimeLease();
    RuntimeLease(const RuntimeLease&) = delete;
    RuntimeLease& operator=(const RuntimeLease&) = delete;
    [[nodiscard]] Reason verify(const Runtime& runtime,
        std::span<const std::string_view> required, std::string& diagnostic);
  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace raysynapse::gpu::d3d12::upscale::vendor::detail
