// SPDX-License-Identifier: MIT
#pragma once

#include "ray-device.hpp"
#include "diagnostics.hpp"
#include "../no-memory.hpp"
#include "../../render/memory.hpp"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <vector>
#include <vulkan/vulkan.h>

namespace raysynapse::gpu {
struct Config;
enum class Hdr;
struct Output;
struct OutputState;

namespace vk {
class PipelineCache;
using OutOfMemory = NoMemory;
[[noreturn]] void fail(VkResult result, const char* action, const char* adapter,
                       const Diagnostics* diagnostics = nullptr);
inline void check(VkResult result, const char* action) {
    if (result != VK_SUCCESS)
        fail(result, action, "");
}

// Surface format changes must be handled before the next batch records a
// view. Ordinary out-of-date and minimized swapchains can retry independently.
class OutputCheck {
  public:
    void rebuilt(bool compatible) noexcept { lost = !compatible; }
    void applied() noexcept {
        lost = false;
        checks = 0;
    }
    [[nodiscard]] bool due(Hdr mode, bool window) noexcept;

  private:
    bool lost = false;
    unsigned checks = 0;
};

// Bounded in-flight submissions. Legacy begin() drains all flights before
// slot 0; beginSlot() waits only for the target slot's previous fence.
class Context final {
  public:
    static constexpr unsigned maxFlights = 2;

    explicit Context(const Config& config, bool requestRays = false);
    ~Context();
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;

    // Counts Vulkan memory allocations, including alignment and dedicated allocations.
    // The WSI driver owns its swapchain images.
    std::optional<render::detail::MemoryBook> memory;
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    std::uint32_t family = 0;
    VkPhysicalDeviceProperties properties{};
    VkPhysicalDeviceFeatures features{}; // Exactly the features enabled at device creation.
    RayDevice rays;
    bool rayQueries = false;
    float anisotropy = 1; // Of every sampler with rhi::Filter::anisotropic. The device maximum, at most 16, until a Pipeline lowers it.
    bool memoryBudget = false;
    std::uint64_t reserved = 0; // Config::reservedMiB in bytes. Counts as used in localMemory().
    bool splitLamps = false; // Geometry selects the layout before compiling any mesh pipelines.
    OutputCheck outputCheck;
    struct LocalMemory {
        std::uint64_t budget = 0, used = 0;
    };
    // The largest device-local heap in bytes: the budget of this process, and its usage with the reserved part. Empty without
    // VK_EXT_memory_budget.
    [[nodiscard]] std::optional<LocalMemory> localMemory() const noexcept;
    // Its free bytes.
    [[nodiscard]] std::optional<std::uint64_t> headroom() const noexcept;
    // Bytes left for an optional resource. A Pipeline sets `spare`, because it knows the optional parts of all views. Without
    // it everything that is free.
    std::function<std::optional<std::uint64_t>()> spare;
    [[nodiscard]] std::optional<std::uint64_t> optionalRoom() const { return spare ? spare() : headroom(); }
    std::uint64_t presented = 0; // Images accepted by vkQueuePresentKHR, excluding skipped and out-of-date frames.

    [[nodiscard]] VkPipelineCache pipelineCache() const noexcept;
    [[nodiscard]] VkInstance instanceHandle() const noexcept { return instance; }
    [[nodiscard]] bool dynamicStride() const noexcept;
#ifdef VK_EXT_extended_dynamic_state
    PFN_vkCmdSetDepthWriteEnableEXT setDepthWrite{};
#endif
    void bindVertex(VkCommandBuffer cmd, uint32_t slot, VkBuffer buffer, VkDeviceSize offset,
                    VkDeviceSize stride) const;
    [[nodiscard]] VkCommandBuffer begin();
    [[nodiscard]] VkCommandBuffer beginSlot(unsigned slot);
    // Reserve a second primary on this slot. A split places one independently
    // recorded primary between the two, all covered by the same queue fence.
    void reserveSplit();
    [[nodiscard]] VkCommandBuffer split(VkCommandBuffer middle);
    void markPass(const char* name) {
        if (diagnostics && recording)
            diagnostics->pass(flights[active].commands, name);
    }
    void describe(LostDevice& loss) const {
        if (diagnostics)
            diagnostics->describe(loss);
    }
    // Record a blit from the selected output in TRANSFER_SRC_OPTIMAL. Source
    // and swapchain encoding agree (RGBA8 display values or linear FP16 scRGB).
    // submit() queues presentation. Offscreen does nothing.
    void present(VkImage src, VkExtent2D extent);
    void submit();
    [[nodiscard]] bool finished() const;
    [[nodiscard]] bool finished(std::uint64_t serial) const;
    [[nodiscard]] bool inFlight() const noexcept;
    [[nodiscard]] std::uint64_t submittedSerial() const noexcept { return lastSerial; }
    void wait();
    void wait(std::uint64_t serial);
    void waitSlot(unsigned slot);
    void resize(std::uint32_t width, std::uint32_t height);
    [[nodiscard]] OutputState evaluate(const Output& request, const OutputState& current);

  private:
    void createInstance(const Config& config);
    void createDevice(const Config& config);
    bool rebuild();
    void releaseSwapchain() noexcept;
    void release() noexcept;
    void verify(VkResult result, const char* action) const {
        if (result != VK_SUCCESS)
            fail(result, action, properties.deviceName, diagnostics.get());
    }

    std::unique_ptr<PipelineCache> pipelines;
    std::unique_ptr<Diagnostics> diagnostics;
#ifdef VK_EXT_extended_dynamic_state
    PFN_vkCmdBindVertexBuffers2EXT bindVertices{};
#endif
    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    void (*destroySurface)(VkInstance, VkSurfaceKHR) noexcept = nullptr;
    struct Flight {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer commands = VK_NULL_HANDLE;
        VkCommandBuffer spare = VK_NULL_HANDLE;
        VkFence completed = VK_NULL_HANDLE;
        VkSemaphore available = VK_NULL_HANDLE;
        std::uint64_t serial = 0;
        bool pending = false;
        bool semaphoreDirty = false;
    };
    std::array<Flight, maxFlights> flights{};
    unsigned active = 0;
    VkCommandBuffer inserted = VK_NULL_HANDLE;
    std::uint64_t nextSerial = 1;
    std::uint64_t lastSerial = 0;
    bool recording = false;

    struct Monitor;
    std::unique_ptr<Monitor> monitor;
    bool colorSpaces = false, scRgb = false;
    VkExtent2D requested{}, drawable{};
    bool vsync = true, dirty = false;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    std::vector<VkImage> images;
    // A submission fence does not cover the presentation engine. Only when
    // acquired again is an image's presentation semaphore safe to signal again.
    std::vector<VkSemaphore> ready;
    std::uint32_t acquired = UINT32_MAX;
};
} // namespace vk
} // namespace raysynapse::gpu
