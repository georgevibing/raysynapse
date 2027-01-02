// SPDX-License-Identifier: MIT
#pragma once

#include "../render/scene.hpp"
#include <array>
#include <bit>
#include <cmath>

namespace raysynapse::gpu::detail {
// Sample the coarsest authored colour exactly once per selected draw. The scene and source
// are immutable during a draw. No texture reads from storage, new descriptors or ray payload.
inline std::span<const std::uint8_t> diffuseMip(const render::Texture& t, render::Format expected) {
    if (t.format != expected || !t.width || !t.height || t.levels != unsigned(std::bit_width(std::max(t.width, t.height))) ||
        t.byteCount() != render::textureByteSize(t.format, t.width, t.height, t.levels))
        return {};
    if (t.source) {
        const auto bytes = t.source->lastTexel();
        return bytes.size() == 4 ? bytes : std::span<const std::uint8_t>{};
    }
    return std::span<const std::uint8_t>(t.bytes).last(4);
}

inline glm::vec3 diffuseReflectance(const render::Scene& scene, const render::Material& material,
                                    glm::vec3 base, float metallic, bool unlit, bool mips) {
    if (unlit)
        return glm::vec3(0);
    base = glm::clamp(base, 0.f, 1.f);
    metallic = glm::clamp(metallic, 0.f, 1.f);
    const auto factors = base * (1.f - metallic);
    if (!mips || material.shader >= 0)
        return factors;
    if (material.albedo >= 0) {
        const auto rgba = diffuseMip(scene.textures[material.albedo], render::Format::srgb8);
        if (rgba.empty())
            return factors;
        static const auto linear = [] {
            std::array<float, 256> table;
            for (unsigned i = 0; i < table.size(); ++i) {
                const float v = float(i) / 255.f;
                table[i] = v <= .04045f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f);
            }
            return table;
        }();
        base *= glm::vec3(linear[rgba[0]], linear[rgba[1]], linear[rgba[2]]);
    }
    if (material.orm >= 0 && metallic > 0) {
        const auto orm = diffuseMip(scene.textures[material.orm], render::Format::rgba8);
        if (orm.empty())
            return factors;
        metallic *= float(orm[2]) / 255.f;
    }
    return base * (1.f - metallic);
}
} // namespace raysynapse::gpu::detail
