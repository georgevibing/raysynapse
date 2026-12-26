// SPDX-License-Identifier: MIT
#pragma once

#include "../render/scene.hpp"
#include "map-set.hpp"
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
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

// The textures of a scene for a caller who uploads one after the other. Threads transcode the universal ones a
// few ahead of it, so that it rarely waits. Where there are no threads, or nothing to transcode, take() does the
// work itself. `textures` and `path` have to outlive this.
class TexturesAhead {
  public:
    // What is ready and not yet taken holds at most `waiting` bytes, or a single texture that is larger.
    TexturesAhead(std::span<const render::Texture> textures, render::CompressionSupport support, std::string_view path,
                  std::size_t waiting = std::size_t(256) << 20);
    ~TexturesAhead();
    TexturesAhead(const TexturesAhead&) = delete;
    TexturesAhead& operator=(const TexturesAhead&) = delete;
    // The same as resolveTexture() for this one, errors included. Any order works, a rising one is fastest.
    [[nodiscard]] ResolvedTexture take(std::size_t index);

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace engine::gpu::detail
