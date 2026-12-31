// SPDX-License-Identifier: MIT
#pragma once

#include "geometry.hpp"
#include "material.hpp"

namespace engine::gpu::passes::scene {
class SceneTable;
}

namespace engine::gpu::vk {
// Split only camera indices. Keep the original material table, object
// numbers, posed vertices, shadow casters and reflection captures.
struct ThinGeometry {
    const render::Scene& scene;
    detail::ThinDraws draws;
    bool enabled{};
    Buffer widths, indices;

    ThinGeometry(Context&, const render::Scene&, const Quality&);

    template <class Emit>
    void draw(VkCommandBuffer cmd, const Geometry& geometry, bool features, Emit emit) const {
        if (indices.buffer)
            vkCmdBindIndexBuffer(cmd, indices.buffer, 0, VK_INDEX_TYPE_UINT32);
        if (features) {
            const auto slot = geometry.lamps.buffer ? 4u : geometry.baked.buffer ? 3u : 2u;
            geometry.owner.bindVertex(cmd, slot, widths.buffer, 0, sizeof(render::ThinFeature));
        }
        emit(std::span(features ? draws.features : draws.remainders),
             std::span(features ? draws.foreground : draws.background));
        if (indices.buffer)
            vkCmdBindIndexBuffer(cmd, geometry.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
    }
};

// A reconstructed scene no longer has the camera's depth or colour in
// history. Draw the marked strips at output size against the FSR result.
class ThinForeground {
    Pool descriptors;
    std::vector<VkCopyDescriptorSet> copies;

  public:
    Buffer constants;
    VkDescriptorSet scene{};
    ThinForeground(Context&, VkDescriptorSetLayout sceneLayout, VkDescriptorSet sceneSet,
                   const passes::scene::SceneTable&);
    void prepare(VkDevice, const detail::Constants&, VkExtent2D display, bool split, VkDescriptorSet sceneSet);
};

struct ThinPass {
    std::unique_ptr<ThinForeground> foreground;
    MaterialPass sides;

    void prepare(MaterialShaders&, Graphics scene);
};
} // namespace engine::gpu::vk
