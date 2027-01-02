// SPDX-License-Identifier: MIT
#pragma once

#include "geometry.hpp"

namespace raysynapse::gpu::passes::scene {
class SceneTable;
}

namespace raysynapse::gpu::vk {
// Split only camera indices. Keep the original material table, object
// numbers, posed vertices, shadow casters and reflection captures.
struct ThinGeometry {
    const render::Scene& scene;
    detail::ThinDraws draws;
    Buffer widths, indices;

    ThinGeometry(Context&, const render::Scene&, const Quality&);

    // With `on`, binds the indices of both parts and the widths. Otherwise restores the index buffer of the scene.
    void bind(VkCommandBuffer cmd, const Geometry& geometry, bool on) const {
        if (indices.buffer)
            vkCmdBindIndexBuffer(cmd, on ? indices.buffer : geometry.indices.buffer, 0, VK_INDEX_TYPE_UINT32);
        if (on)
            geometry.owner.bindVertex(cmd, geometry.lamps.buffer ? 4 : geometry.baked.buffer ? 3 : 2, widths.buffer, 0, sizeof(render::ThinFeature));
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

} // namespace raysynapse::gpu::vk
