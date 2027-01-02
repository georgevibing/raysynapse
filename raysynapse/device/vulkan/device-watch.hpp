// SPDX-License-Identifier: MIT
#pragma once
#include "../lost-device.hpp"
#include <optional>

namespace raysynapse::gpu::vk {
// A fence wait or a mapped read can be the first call to see a device
// loss, even without drawing a frame. Keep the first exception for the
// lifetime of this pipeline. A replacement pipeline starts independently.
template <class Device> class DeviceWatch {
    const Device& device;
    std::optional<DeviceLost> first;

  public:
    explicit DeviceWatch(const Device& context) : device(context) {}
    bool stopped() const noexcept { return first.has_value(); }
    std::optional<LostDevice> report() const {
        if (first)
            return first->report();
        return std::nullopt;
    }
    void require() const {
        if (first)
            throw *first;
    }
    void simulate() {
        if (first)
            return;
        LostDevice lost;
        lost.adapter = device.properties.deviceName;
        lost.reason = "VK_ERROR_DEVICE_LOST";
        lost.meaning = "the application simulated a Vulkan device loss";
        lost.message = "Recreate the pipeline";
        device.describe(lost);
        first.emplace(std::move(lost));
    }
    [[noreturn]] void stop(const DeviceLost& failure) {
        if (!first) {
            // vk::check on an allocation or mapping has no Context.
            // Context::verify already attached these details at the source.
            if (failure.report().adapter.empty()) {
                auto lost = failure.report();
                lost.adapter = device.properties.deviceName;
                if (!lost.located && lost.waiting.empty())
                    device.describe(lost);
                first.emplace(std::move(lost));
            } else {
                first.emplace(failure);
            }
        }
        throw *first;
    }
    template <class Operation> decltype(auto) run(Operation&& work) {
        require();
        try {
            return work();
        } catch (const DeviceLost& e) {
            stop(e);
        }
    }
};
} // namespace raysynapse::gpu::vk
