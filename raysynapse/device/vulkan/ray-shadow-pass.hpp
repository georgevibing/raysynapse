// SPDX-License-Identifier: MIT
#pragma once

#include "ray-scene.hpp"
#include "../passes/rays.hpp"
#include <functional>

namespace raysynapse::gpu::vk {
// Inline ray queries run in two compute passes. The camera reads their
// resolved masks in the same part of the light list as contact shadows.
class RayShadowPass {
  public:
    RayShadowPass(Context&, const Config&, const Quality&, bool hardware);
    ~RayShadowPass();

    [[nodiscard]] bool available() const noexcept { return bool(state); }
    [[nodiscard]] bool ready() const noexcept;
    [[nodiscard]] RayShadowState result() const noexcept { return last; }
    [[nodiscard]] std::uint64_t bytes() const noexcept; // Of the acceleration structures.
    VkDeviceSize prepare(const Geometry&, std::span<const render::Instance>, const RayInputs&, const Effects&,
                         detail::Constants&, VkExtent2D, bool reverse, std::span<const uint32_t> lights,
                         std::span<const uint32_t> pages, unsigned first,
                         const std::function<void(VkDeviceSize)>& reserveLight);
    void bind(const Image& depth, const Buffer& lights, std::span<const VkDescriptorSet> materials);
    [[nodiscard]] bool pending() const noexcept;
    void build(VkCommandBuffer) const;
    void encode(VkCommandBuffer) const;
    void submitted() noexcept;
    void edited(const render::SceneEdit&, std::size_t vertices, std::size_t indices, const render::Scene&);
    void posed(); // Call before prepare() if this view moves the animated vertices.

  private:
    struct State;
    std::unique_ptr<State> state;
    passes::rays::Needs needs; // Requirements that are constant for a configuration.
    RayShadowState last{};
    bool prepared{};
};
} // namespace raysynapse::gpu::vk
