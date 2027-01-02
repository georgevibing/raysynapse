// SPDX-License-Identifier: MIT
#pragma once
#include "../../../raysynapse/device/vulkan/effects.hpp"
#include "pack.hpp"

namespace hardware {
// Vulkan for offscreen.cpp.
struct Card {
    using Gpu = raysynapse::gpu::vk::EffectContext;
    Card() : gpu(context, packed("shaders")) {}
    [[nodiscard]] std::string_view name() const { return context.properties.deviceName; }
    [[nodiscard]] raysynapse::gpu::rhi::Limits limits() const {
        return {context.properties.limits.maxStorageBufferRange, context.properties.limits.maxImageDimension2D, 1, true};
    }
    void begin() {
        gpu.begin(0);
        list = context.beginSlot(0);
        gpu.open();
    }
    [[nodiscard]] Gpu::Recorder recorder() const { return Gpu::Recorder(list); }
    void submit() {
        context.submit();
        gpu.submitted(context.submittedSerial());
    }
    [[nodiscard]] bool over() const { return context.finished(context.submittedSerial()); } // Throws on a lost device.
    void drain() noexcept {
        try {
            context.wait();
        } catch (...) {} // A device that has stopped reads nothing any more.
    }

    raysynapse::gpu::vk::Context context{raysynapse::gpu::Config{.width = 1, .height = 1}};
    Gpu gpu;
    VkCommandBuffer list{};
};
} // namespace hardware
