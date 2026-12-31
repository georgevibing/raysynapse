// SPDX-License-Identifier: MIT
#pragma once
#include "graphics.hpp"
#include "../transport.hpp"

namespace engine::gpu::vk {
// Quality::computeBend. The camera, its targets and all shadow passes share the result.
// Prepare mapped data only after the previous submission.
class Deform {
    SetLayout bindings;
    Layout layout;
    Program program;
    Buffer rest, result, profile;
    Pool pool;
    VkDescriptorSet set{};
    size_t vertices{}, destination{};
    unsigned groups{};
    VkBufferCopy copy{};

  public:
    Deform(Context&, const Config&, const detail::SkinUpload&);
    void prepare(const detail::SkinUpload&, const render::BendProfile&, const Buffer& stream);
    void encode(VkCommandBuffer, const Buffer& target) const;
    [[nodiscard]] bool active() const { return groups; }
    void committed() { groups = 0; }
};
} // namespace engine::gpu::vk
