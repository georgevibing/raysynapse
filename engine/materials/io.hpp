#pragma once

#include "library.hpp"

namespace engine::materials {
// The sidecar is independent of the mesh pack. Keep scope IDs stable across scene reorderings.
struct Scope {
    std::string project, scene;
};
inline constexpr size_t MAX_BYTES = 1024 * 1024;

[[nodiscard]] Library parseLibrary(std::string_view text, const Scope& expected);
[[nodiscard]] std::string serializeLibrary(const Library& library, const Scope& scope);

// A snapshot records complete surfaces and the draw assignments introduced
// by Policy::instantiate. Provide one unique stable ID per draw in scene order.
// Restore once on the matching original pack, before any renderer or editor.
[[nodiscard]] std::string serializeSnapshot(const Policy& policy, const Scope& scope,
                                            std::span<const std::string> drawIds);
void restoreSnapshot(Policy& policy, std::string_view text, const Scope& scope,
                     std::span<const std::string> drawIds);
} // namespace engine::materials
