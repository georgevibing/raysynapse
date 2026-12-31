// SPDX-License-Identifier: MIT
#pragma once

#include "graphics.hpp"
#include "../fog.hpp"
#include "../pipeline.hpp"

namespace engine::gpu::passes::view {
struct Air;
}
namespace engine::gpu::vk {
class Pages;
class WeatherPass;
// The scene samples the integrated volume at binding 12. The current view's
// samples and that volume can be shared because submissions are serialized.
class FogPass {
  public:
    FogPass(Context&, const Config&, const Quality&, VkRenderPass, VkPipelineLayout,
            std::span<const Buffer, Context::maxFlights> frames, const Image& normals, const Pages*);
    void replacePages(const Pages&);
    void validate(VkExtent2D) const;
    void background(VkCommandBuffer, bool reversed) const;
    [[nodiscard]] std::uint64_t froxelBytes(glm::uvec2 size) const { return detail::fogVolumeBytes(detail::fogGrid(size.x, size.y, tile, slices)); }

    class Camera {
      public:
        bool prepare(FogPass&, Context&, const render::Perspective&, VkExtent2D, const passes::view::Air&, const Fog&,
                     bool cut, float gain, const Buffer& lights, VkDescriptorSet scene, const Buffer& empty,
                     const WeatherPass* weather, unsigned flight);
        void encode(const FogPass&, VkCommandBuffer) const;
        void submitted() noexcept;

      private:
        std::array<Buffer, 2> scatter;
        detail::FogMemory memory, pending;
        const Buffer* shares{};
        glm::uvec3 grid{};
        uint64_t frames = 0, pendingFrames = 0;
        unsigned write = 0, activeSlot = 0;
        bool stored = false;
    };

    [[nodiscard]] const Buffer& volume() const { return integrated; }

  private:
    static constexpr unsigned flights = Context::maxFlights;
    struct Kernel {
        SetLayout bindings;
        Layout layout;
        Program program;
        std::array<VkDescriptorSet, flights> sets{};
    };
    unsigned tile, slices;
    VkDeviceSize limit;
    Kernel inject, temporal, integrate;
    Program sky;
    std::array<Buffer, flights> constants;
    Buffer raw, integrated;
    Pool pool;
};
} // namespace engine::gpu::vk
