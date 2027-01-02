// SPDX-License-Identifier: MIT
#pragma once

#include "game.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace host {
// Resolution policy of the starter. It does not depend on the name of the GPU and never raises the
// resolution of a small window. An empty selection means Auto. A fixed preset controls both the
// resolution and the effects of the game.
inline constexpr std::optional<Preset> parseQuality(std::wstring_view name) {
    if (name == L"auto")
        return std::nullopt;
    if (name == L"low")
        return Preset::low;
    if (name == L"medium" || name == L"balanced")
        return Preset::medium;
    if (name == L"high" || name == L"full")
        return Preset::high;
    throw std::invalid_argument("Use --quality auto, low, medium or high");
}

inline constexpr auto chooseResolution(std::optional<std::uint64_t> headroom) {
    constexpr std::uint64_t GiB = 1ull << 30;
    if (!headroom)
        return Preset::medium;
    return *headroom < GiB ? Preset::low : *headroom < 4 * GiB ? Preset::medium : Preset::high;
}
inline auto renderSize(unsigned width, unsigned height, Preset choice) {
    const auto pixels = choice == Preset::low ? 1280 * 720 : choice == Preset::high ? 2560 * 1440 : 1920 * 1080;
    const auto scale = std::min({1., std::sqrt(pixels / std::max(1., double(width) * height)),
                                 double(maximumSize) / std::max({width, height, 1u})});
    const auto side = [scale](unsigned n) { return std::clamp(unsigned(std::lround(scale * n)), minimumSize, maximumSize); };
    return std::pair{side(width), side(height)};
}
} // namespace host
