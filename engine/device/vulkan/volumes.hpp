// SPDX-License-Identifier: MIT
#pragma once

#include "effects.hpp"
#include "../passes/smoke.hpp"
#include "../transport.hpp"

namespace engine::gpu::passes::view {
struct Air;
}
namespace engine::gpu::vk {

// Fire and smoke over the scene of a camera. All cameras see the same cells.
class VolumePass {
  public:
    passes::volume::SmokePass<EffectContext> gas;

    VolumePass(Context&, EffectContext&, const Config&, const Quality&, std::span<const Buffer, Context::maxFlights> frames);
    ~VolumePass();
    void prepare(const detail::ViewPacket&, const Effects&, const detail::Constants&, const passes::view::Air&,
                 const Image& color, const Image& depth, const Buffer& air, unsigned flight);
    [[nodiscard]] const detail::VolumeFrame& frame() const noexcept;
    [[nodiscard]] uint64_t bytes() const noexcept;
    void draw(VkCommandBuffer, size_t begin, size_t end);
    void depthChanged() noexcept;
    void submitted(uint64_t serial = 0) noexcept;
    void release(unsigned view) { gas.release(view); }

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace engine::gpu::vk
