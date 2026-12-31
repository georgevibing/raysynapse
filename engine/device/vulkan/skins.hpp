// SPDX-License-Identifier: MIT
#pragma once
#include "../passes/skinning.hpp"
#include "effects.hpp"

namespace engine::gpu::vk {
// Quality::skinning.
struct Skins : passes::deform::Skins<EffectContext> {
    // The vertices of the scene from the tail on. Barriers of the frame come before and after the whole pose.
    [[nodiscard]] static EffectContext::Lent tail(const EffectContext& effects, const Buffer& vertices, VkDeviceSize offset, std::size_t count) {
        auto source = effects.source(vertices);
        source.offset = offset, source.bytes = count * sizeof(render::Vertex);
        return {source};
    }
};
} // namespace engine::gpu::vk
