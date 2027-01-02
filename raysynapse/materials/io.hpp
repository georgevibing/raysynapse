#pragma once

#include "../assets/tool-revision.hpp"
#include "library.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace raysynapse::materials {
inline constexpr std::string_view kMaterialToolRevision = assets::kToolRevision;
inline constexpr uint32_t kMinMaterialDocVersion = 1;
inline constexpr uint32_t kMaxMaterialDocVersion = 2;

struct MaterialDocInfo {
    std::string format;
    uint32_t version = 0;
    std::vector<std::string> requiredFeatures;
    std::string toolRevision;
};

// The sidecar is independent of the mesh pack. Keep scope IDs stable across scene reorderings.
struct Scope {
    std::string project, scene;
};
inline constexpr size_t MAX_BYTES = 1024 * 1024;

[[nodiscard]] Library parseLibrary(std::string_view text, const Scope& expected,
                                   std::string_view sourceName = {}, MaterialDocInfo* info = nullptr);
[[nodiscard]] std::string serializeLibrary(const Library& library, const Scope& scope,
                                           std::string_view toolRevision = kMaterialToolRevision);

// A snapshot records complete surfaces and the draw assignments introduced
// by Policy::instantiate. Provide one unique stable ID per draw in scene order.
// Restore once on the matching original pack, before any renderer or editor.
[[nodiscard]] std::string serializeSnapshot(const Policy& policy, const Scope& scope,
                                            std::span<const std::string> drawIds,
                                            std::string_view toolRevision = kMaterialToolRevision);
void restoreSnapshot(Policy& policy, std::string_view text, const Scope& scope,
                     std::span<const std::string> drawIds, std::string_view sourceName = {},
                     MaterialDocInfo* info = nullptr);
} // namespace raysynapse::materials
