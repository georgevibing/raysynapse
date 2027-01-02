// SPDX-License-Identifier: MIT
#pragma once
#include "graphics.hpp"
#include "../pipeline.hpp"
#include <array>
#include <chrono>
#include <cmath>
#include <vector>

namespace raysynapse::gpu::vk {
// An optional, serialized studio measurement. A query pair spans the entire
// camera submission up to the final display pass. Presentation and capture
// happen afterwards. The ordinary pass profiler keeps its own query pool.
class StudioTimer {
  public:
    enum Mark : unsigned { start, light, scene, resolve, end, trees, built, shade, shaded, count };
    using Ticks = std::array<uint64_t, count>;
    using Order = std::array<unsigned, count>;

    explicit StudioTimer(Context& context) : device(context.device) {
        uint32_t size = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(context.physical, &size, nullptr);
        std::vector<VkQueueFamilyProperties> families(size);
        vkGetPhysicalDeviceQueueFamilyProperties(context.physical, &size, families.data());
        const auto bits = context.family < size ? families[context.family].timestampValidBits : 0u;
        period = context.properties.limits.timestampPeriod;
        if (!bits || bits > 64 || !std::isfinite(period) || period <= 0)
            throw std::runtime_error("Vulkan studio timing needs a graphics queue with timestamps. Use "
                                     "capture mode on this adapter");
        mask = UINT64_MAX >> (64 - bits);
        VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryType = VK_QUERY_TYPE_TIMESTAMP;
        info.queryCount = count;
        pool = decltype(pool)::make(device, "Create Vulkan studio timestamps", vkCreateQueryPool, &info);
    }

    void begin(VkCommandBuffer cmd) {
        complete = false;
        used = 0;
        order.fill(count);
        began = Clock::now();
        vkCmdResetQueryPool(cmd, pool, 0, count);
        mark(cmd, start);
    }
    void mark(VkCommandBuffer cmd, Mark part) {
        if (order[part] != count)
            throw std::logic_error("Duplicate Vulkan studio timestamp");
        order[part] = used;
        vkCmdWriteTimestamp(
            cmd, part == start ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
            pool, used++);
    }
    void submitted() { complete = true; }

    BenchmarkSample sample() const {
        if (!complete)
            throw std::logic_error("Render a complete Vulkan studio frame before reading timestamps");
        Ticks ticks{};
        // Pipeline::benchmarkWait has already waited on this submission's
        // fence. Read only the queries written by this exact camera.
        check(vkGetQueryPoolResults(device, pool, 0, used, sizeof(ticks), ticks.data(), sizeof(uint64_t),
                                    VK_QUERY_RESULT_64_BIT),
              "Read Vulkan studio timestamps");
        const auto window = std::chrono::duration<double, std::nano>(Clock::now() - began).count();
        return measure(order, ticks, mask, period, window);
    }

    // Subtract before converting to nanoseconds. A finite counter can cross
    // zero once. Longer windows cannot disambiguate a full additional turn.
    static BenchmarkSample measure(const Order& positions, const Ticks& ticks, uint64_t valid, double ns,
                                   double window) {
        if (!(window > 0) || window >= (double(valid) + 1.) * ns || positions[start] != 0 ||
            positions[end] >= count)
            throw std::runtime_error("Vulkan studio timestamp interval is ambiguous");
        const auto elapsed = [&](unsigned i) { return double((ticks[i] - ticks[0]) & valid) * ns; };
        double previous = 0;
        for (unsigned i = 1; i <= positions[end]; ++i) {
            const auto time = elapsed(i);
            if (time < previous || time > window + ns)
                throw std::runtime_error("Invalid Vulkan studio timestamp order");
            previous = time;
        }
        if (!(previous > 0))
            throw std::runtime_error("Vulkan frame is shorter than one timestamp tick");
        const auto ms = [&](Mark first, Mark last) {
            if (positions[first] >= positions[last] || positions[last] > positions[end])
                throw std::logic_error("Missing or unordered Vulkan studio pass");
            return (elapsed(positions[last]) - elapsed(positions[first])) * 1e-6;
        };
        // Vulkan records ray-shadow trees before the light maps. Attribute
        // their work to sceneMs so shadeMs remains a subset of sceneMs.
        const auto buildMs = positions[trees] != count ? ms(trees, built) : 0.;
        return {.lightMs = ms(light, scene) - buildMs,
                .sceneMs = ms(scene, resolve) + buildMs,
                .resolveMs = ms(resolve, end),
                .gpuMs = ms(start, end),
                .shadeMs = buildMs + (positions[shade] != count ? ms(shade, shaded) : 0.)};
    }

  private:
    using Clock = std::chrono::steady_clock;
    VkDevice device;
    Owner<VkQueryPool, vkDestroyQueryPool> pool;
    Clock::time_point began;
    uint64_t mask{};
    double period{};
    Order order{};
    unsigned used{};
    bool complete{};
};
} // namespace raysynapse::gpu::vk
