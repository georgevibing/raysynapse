#pragma once
// Names of the Direct3D 12 camera programs. Each variant is a separate program without the code of
// unused features. A browser has one program and removes unused code with override constants.
#include <array>
#include <string>
#include <string_view>

namespace raysynapse::gpu::detail {
struct CameraVariant {
    std::string_view air;   // "sky-" for the open sky, "weather-" for open sky with weather, or empty.
    bool rays = false;      // Reads ray-traced shadows.
    std::string_view light; // "grid-", "baked-", "plain-" or empty.

    // `pass`: the base program name. `bare`: the variant for frames in which only the sun casts
    // shadows, where one exists. The build composes its variants in this order.
    // tools/staging.test.mjs reads the line with `parts` and checks that the build produces every
    // combination.
    [[nodiscard]] std::string name(std::string_view pass, bool bare = false) const {
        const std::array<std::string_view, 5> parts{air, bare ? "bare-" : "", rays ? "rays-" : "", light, pass};
        std::string all;
        for (const auto part : parts)
            all += part;
        return all;
    }
};
} // namespace raysynapse::gpu::detail
