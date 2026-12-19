// SPDX-License-Identifier: MIT
#pragma once

#include "../render/scene.hpp"
#include "map-set.hpp"
#include <optional>
#include <string_view>

namespace engine::gpu::detail {

// Result of preparing a Texture for GPU upload. Holds either a borrowed pointer to
// the caller's Texture (zero copy for native formats) or an owned transcoded copy
// (when transcoding universal UASTC to the device's selected format).
struct ResolvedTexture {
    const render::Texture* borrowed = nullptr;
    std::optional<render::Texture> owned;
    bool transcoded = false;

    [[nodiscard]] const render::Texture& texture() const noexcept { return owned ? *owned : *borrowed; }
};

[[nodiscard]] bool hasBasisTranscoder() noexcept;

// Validate `source` against `support` and transcode universal UASTC textures to the
// device's selected target format. Throws std::invalid_argument naming both the format
// and `path` when the format is unknown, unsupported on this device, or requires
// ENGINE_BASIS_TRANSCODER.
[[nodiscard]] ResolvedTexture resolveTexture(const render::Texture& source, render::CompressionSupport support,
                                             std::string_view path);

// Returns the target GPU format and logical mip byte count for `source` under `support`
// without transcoding pixels. Validates format support identically to resolveTexture.
[[nodiscard]] std::pair<render::Format, std::uint64_t>
plannedTextureFormat(const render::Texture& source, render::CompressionSupport support, std::string_view path);

// Validate every image in `plan` under `support`, sum their resolved padded GPU byte
// sizes, and reject totals above MapSet::limit naming the map set and `path`.
[[nodiscard]] std::uint64_t measureResolvedMapSet(const MapSet& plan, render::CompressionSupport support,
                                                  std::string_view path);
} // namespace engine::gpu::detail
