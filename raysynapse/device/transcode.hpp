// SPDX-License-Identifier: MIT
#pragma once

#include "../render/scene.hpp"
#include "map-set.hpp"
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

namespace raysynapse::gpu::detail {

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
// RAYSYNAPSE_BASIS_TRANSCODER.
[[nodiscard]] ResolvedTexture resolveTexture(const render::Texture& source, render::CompressionSupport support,
                                             std::string_view path);

// Returns the target GPU format and logical mip byte count for `source` under `support`
// without transcoding pixels. Validates format support identically to resolveTexture.
[[nodiscard]] std::pair<render::Format, std::uint64_t>
plannedTextureFormat(const render::Texture& source, render::CompressionSupport support, std::string_view path);

// Validates every image in `plan` under `support` and returns the sum of their padded GPU sizes in bytes. Errors name
// `path`.
[[nodiscard]] std::uint64_t measureResolvedMapSet(const MapSet& plan, render::CompressionSupport support,
                                                  std::string_view path);

// Transcodes the textures of a scene for a caller that uploads them in sequence. Worker threads process the
// universal ones a few ahead of it, which reduces its waiting time. Without threads, or with nothing to
// transcode, take() does the work itself. `textures` and `path` must outlive this.
class TexturesAhead {
  public:
    // Transcoded textures not yet taken use at most `waiting` bytes, or are a single larger texture.
    TexturesAhead(std::span<const render::Texture> textures, render::CompressionSupport support, std::string_view path,
                  std::size_t waiting = std::size_t(256) << 20);
    ~TexturesAhead();
    TexturesAhead(const TexturesAhead&) = delete;
    TexturesAhead& operator=(const TexturesAhead&) = delete;
    // Same result and errors as resolveTexture() for this texture. Any order is valid, ascending is
    // fastest.
    [[nodiscard]] ResolvedTexture take(std::size_t index);

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace raysynapse::gpu::detail
