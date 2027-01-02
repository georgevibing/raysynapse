#pragma once
// The blur of light under scattering surfaces (Quality::scatterBlur).
// See shaders/scatter.slang and render::lobes::scatterKernel.
#include "../render/lobes.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>

namespace raysynapse::gpu::detail {
inline constexpr unsigned scatterMaxLevels = 7;
// The light and its copies, each at half the size of the one before. The widest significant tap spans
// about 50 pixels for a face that fills a 1080p view.
constexpr unsigned scatterLevels(glm::uvec2 view) {
    unsigned levels = 1;
    while (levels < scatterMaxLevels && std::min(view.x, view.y) >> levels)
        ++levels;
    return levels;
}
// Padded side of the images that have copies: a whole number of texels at the smallest level. Otherwise
// uneven halving would shift each copy relative to the one before.
constexpr unsigned scatterPadded(unsigned side, glm::uvec2 view) {
    const unsigned step = 1u << (scatterLevels(view) - 1);
    return (side + step - 1) / step * step;
}
// Mirrors ScatterFrame of scatter.slang.
struct ScatterFrame {
    static constexpr unsigned TAPS = render::lobes::scatterTaps + 1;
    glm::vec4 lens{0};
    glm::vec4 area{0};
    std::array<glm::vec4, render::lobes::scatterProfiles> distance{};
    std::array<glm::vec4, render::lobes::scatterProfiles * TAPS> kernel{};

    // The kernels of a frame's materials. Recomputes only those that changed.
    void profiles(std::span<const glm::vec3> list) {
        // Six times the largest diffusion distance, beyond which the remaining light is negligible.
        lens.w = 0;
        for (const auto& metres : list)
            lens.w = std::max(lens.w, 6 * std::max({metres.r, metres.g, metres.b}));
        for (std::size_t i = 0; i < list.size() && i < distance.size(); ++i) {
            if (glm::vec3(distance[i]) == list[i])
                continue;
            distance[i] = glm::vec4(list[i], 0);
            const auto taps = render::lobes::scatterKernel(list[i]);
            for (unsigned k = 0; k < TAPS; ++k)
                kernel[i * TAPS + k] = taps[k];
        }
    }
    // A view of `size` pixels in images of `storage` pixels.
    void view(const glm::mat4& viewProjection, glm::uvec2 size, glm::uvec2 storage) {
        storage = {scatterPadded(storage.x, storage), scatterPadded(storage.y, storage)};
        const auto row = [&](int r) {
            return glm::vec3(viewProjection[0][r], viewProjection[1][r], viewProjection[2][r]);
        };
        lens = {glm::length(row(0)) * float(size.x) * .5f, glm::length(row(1)) * float(size.y) * .5f,
                row(3) == glm::vec3(0) ? 1.f : 0.f, lens.w};
        area = {float(size.x), float(size.y), 1.f / float(storage.x), 1.f / float(storage.y)};
    }
};
static_assert(sizeof(ScatterFrame) == 2080);
// Texels of copy `level` that hold a part of `side` pixels.
constexpr unsigned scatterSide(unsigned side, unsigned level) {
    return (side + (1u << level) - 1) >> level;
}
// Light and colour for each sample, and two images of the light with their copies.
constexpr std::uint64_t scatterBytes(std::uint64_t width, std::uint64_t height, unsigned samples) {
    const glm::uvec2 view(width, height);
    std::uint64_t bytes = width * height * samples * (8 + 4);
    for (unsigned i = 0; i < scatterLevels(view); ++i)
        bytes += std::uint64_t(scatterPadded(view.x, view) >> i) * (scatterPadded(view.y, view) >> i) * 2 * 8;
    return bytes;
}
} // namespace raysynapse::gpu::detail
