// SPDX-License-Identifier: MIT
#pragma once
#include "../render/scene.hpp"
#include <glm/vec4.hpp>
#include <array>
#include <cstdint>
#include <span>

namespace raysynapse::gpu {
// Application-authored photometric resolve. Borrowed only during construction.
// Supply one tightly packed image, or one or more matching mip chains.
struct ResolveTexture {
    std::span<const render::Texture> layers{}; // One is 2D. Two or more form a 2D array.
    unsigned width{}, height{};
    std::span<const uint16_t> rgba16f{};
    std::span<const uint8_t> rgba8{};
};
enum class ResolveSampler { nearestClamp, linearClamp, linearRepeat, anisotropicRepeat };
struct ResolveProgram {
    static constexpr unsigned maxTextures = 12, maxSamplers = 4;
    std::span<const ResolveTexture> textures{};
    std::span<const ResolveSampler> samplers{};
};
struct ResolveFrame {
    bool enabled = false;
    std::array<glm::vec4, 9> parameters{};
    bool operator==(const ResolveFrame&) const = default;
};
} // namespace raysynapse::gpu
