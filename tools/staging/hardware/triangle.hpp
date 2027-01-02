// SPDX-License-Identifier: MIT
#pragma once
#include "../../../raysynapse/device/rhi/types.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <span>
#include <string>
#include <vector>

// One triangle with a color at each corner, and the picture that it must give.
namespace hardware {
inline std::vector<std::byte> load(const std::string& name) {
    std::ifstream input("shaders/" + name, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (size <= 0 || size > 1'048'576) throw std::runtime_error("Bad program " + name);
    std::vector<std::byte> code(static_cast<std::size_t>(size));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(code.data()), size)) throw std::runtime_error("Incomplete program");
    return code;
}
inline void save(const std::string& name, std::span<const std::byte> bytes) {
    std::ofstream output(name, std::ios::binary);
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (!output) throw std::runtime_error("Cannot save readback");
}

struct Vertex { float x, y, red, green, blue; };
static_assert(sizeof(Vertex) == 20);
inline constexpr std::array geometry{
    Vertex{4, 4, 1, 1, 1}, Vertex{-0.75f, -0.75f, 1, 0, 0},
    Vertex{0, 0.75f, 0, 1, 0}, Vertex{0.75f, -0.75f, 0, 0, 1},
};
inline constexpr std::array<std::uint16_t, 3> order{1, 2, 3};
inline constexpr std::array background{8.0f / 255, 16.0f / 255, 32.0f / 255, 64.0f / 255};
struct Case { raysynapse::gpu::rhi::Extent size; bool draw; const char* file; };

inline void compare(Case test, std::span<const std::byte> pixels) {
    const auto [width, height] = test.size;
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            const double nx = (2.0 * x + 1) / width - 1;
            const double ny = 1 - (2.0 * y + 1) / height;
            const double g = (ny + 0.75) / 1.5;
            const double b = (1 - g + nx / 0.75) * 0.5;
            const double r = 1 - b - g;
            const double edge = std::min({r, g, b});
            const auto offset = 4 * (y * width + x);
            const auto alpha = std::to_integer<int>(pixels[offset + 3]);
            if (alpha != 64 && alpha != 192) throw std::runtime_error("Unexpected alpha or incomplete readback");
            if (test.draw && std::abs(edge) < 0.0002) continue;
            const bool inside = test.draw && edge > 0;
            const std::array<int, 4> expected = inside
                ? std::array<int, 4>{int(std::round(r * 255)), int(std::round(g * 255)), int(std::round(b * 255)), 192}
                : std::array<int, 4>{8, 16, 32, 64};
            for (std::size_t k = 0; k < expected.size(); ++k) {
                const auto actual = std::to_integer<int>(pixels[offset + k]);
                if (std::abs(actual - expected[k]) > (inside && k < 3 ? 1 : 0))
                    throw std::runtime_error(std::string(test.file) + " unexpected pixel at " + std::to_string(x)
                        + "," + std::to_string(y) + " channel " + std::to_string(k) + " got "
                        + std::to_string(actual) + " expected " + std::to_string(expected[k]));
            }
        }
    }
}
} // namespace hardware
