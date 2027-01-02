// SPDX-License-Identifier: MIT
#pragma once

#include "geometry.hpp"

namespace raysynapse::gpu::vk {
// Optional inline visibility and one-bounce shading on the stock camera.
// The original raster draw index is also the shader's ray instance ID.
class RayTransport {
  public:
    static std::unique_ptr<RayTransport> create(Context&, const Geometry&, const Quality&);
    ~RayTransport();
    [[nodiscard]] VkDescriptorSetLayout layout() const;
    void prepare(const Geometry&, std::span<const render::Instance>, std::span<const uint8_t> masks);
    void encode(VkCommandBuffer) const;
    void bind(VkCommandBuffer, VkPipelineLayout) const;
    void submitted() noexcept;

  private:
    RayTransport(Context&, const Geometry&, const Quality&);
    struct State;
    std::unique_ptr<State> state;
};
} // namespace raysynapse::gpu::vk
