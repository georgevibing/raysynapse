// SPDX-License-Identifier: MIT
#pragma once

#include "graphics.hpp"
#include "../transport.hpp"

namespace engine::gpu::passes::volume {
class Pending;
}
namespace engine::gpu::passes::view {
struct Air;
}
namespace engine::gpu::vk {
class Pages;

// Each simulation occupies a stable slot. All cameras see the latest cells,
// but compute their own light, depth layer and screen-space projection.
class VolumePass {
  public:
    VolumePass(Context&, const Config&, const Quality&, const Pages*,
               std::span<const Buffer, Context::maxFlights> frames, const Image& normals);
    ~VolumePass();
    void replacePages(const Pages&);
    void prepare(const detail::ViewPacket&, const Effects&, const detail::Constants&, const passes::view::Air&,
                 const Image& color, const Image& depth, const Buffer& lights, const Buffer& air,
                 const Buffer* cloudShadow, const Buffer* skyShares, unsigned flight);
    [[nodiscard]] bool active() const noexcept;
    [[nodiscard]] bool advancing() const noexcept;
    [[nodiscard]] const detail::VolumeFrame& frame() const noexcept;
    [[nodiscard]] uint64_t bytes() const noexcept;
    [[nodiscard]] uint64_t extraBytes() const noexcept;
    // `pending` takes the steps and hands them on once the queue accepts this list.
    void step(VkCommandBuffer, detail::VolumePlan&, passes::volume::Pending& pending);
    void shine(VkCommandBuffer) const;
    void draw(VkCommandBuffer, size_t begin, size_t end);
    void depthChanged() noexcept;
    void submitted(uint64_t serial = 0) noexcept;

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace engine::gpu::vk
