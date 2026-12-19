// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

namespace host {
// The starter's policy, independent of GPU name. A cap cannot raise a small window's resolution.
enum class Resolution { automatic, low, balanced, full };
inline constexpr auto chooseResolution(std::optional<std::uint64_t> headroom) {
    constexpr std::uint64_t GiB = 1ull << 30;
    if (!headroom)
        return Resolution::balanced;
    return *headroom < GiB ? Resolution::low : *headroom < 4 * GiB ? Resolution::balanced : Resolution::full;
}
inline auto renderSize(unsigned width, unsigned height, Resolution choice) {
    const auto pixels = choice == Resolution::low ? 1280 * 720 : choice == Resolution::full ? 2560 * 1440 : 1920 * 1080;
    const auto scale = std::min({1., std::sqrt(pixels / std::max(1., double(width) * height)),
                                 8192. / std::max({width, height, 1u})});
    const auto side = [scale](unsigned n) { return std::clamp(unsigned(std::lround(scale * n)), 16u, 8192u); };
    return std::pair{side(width), side(height)};
}
} // namespace host
