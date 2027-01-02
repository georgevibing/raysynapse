// SPDX-License-Identifier: MIT
// Functional profiler checks only. No timing threshold or performance claims.
#include "context.hpp"
#include "graphics.hpp"
#include "pass-timing.hpp"
#include "resources.hpp"
#include "../tests/pictures/test-scene.hpp"
#include "../../render/profile.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;

struct Clock {
    std::string adapter;
    bool supported;
};

Clock probe(const gpu::Config& config) {
    gpu::vk::Context context(config);
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(context.physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(context.physical, &count, families.data());
    const auto bits = families.at(context.family).timestampValidBits;
    const auto tick = context.properties.limits.timestampPeriod;
    std::printf("Vulkan on %s, queue %u, %u timestamp bits, %.9g ns per tick\n",
                context.properties.deviceName, context.family, bits, double(tick));
    return {context.properties.deviceName, bits && bits <= 64 && std::isfinite(tick) && tick > 0};
}

void check(const Clock& clock, std::string_view adapter, const auto& draw,
           std::initializer_list<std::string_view> expected, bool countCamera) {
    if (clock.adapter != adapter)
        throw std::runtime_error("Vulkan selected a different adapter after probing timestamps");
    render::Profiler profiler;
    draw(); // Warm camera, profiler off.
    for (unsigned session = 0; session < 2; ++session) {
        profiler.start();
        profiler.frame();
        draw();
        profiler.frame();
        draw(); // Collect the first submission on the next recording.
        const auto frame = profiler.latest();
        const auto rows = profiler.rows(render::ProfileTrack::graphics);
        if (!frame || bool(frame->gpu) != clock.supported || rows.empty() == clock.supported)
            throw std::runtime_error("Vulkan profiler results do not match queue timestamp support");
        if (clock.supported) {
            double sum = 0;
            for (const auto& row : rows) {
                if (!std::isfinite(row.ms) || row.ms < 0 || row.calls != 1)
                    throw std::runtime_error("Invalid Vulkan pass duration or stale profiling ticket");
                sum += row.ms;
            }
            if (!(sum > 0) || std::abs(sum - *frame->gpu) > 1e-6 || rows.size() != expected.size())
                throw std::runtime_error("Vulkan pass totals do not match the recorded frame");
            for (const auto name : expected)
                if (std::ranges::find(rows, name, &render::ProfileRow::name) == rows.end())
                    throw std::runtime_error("Missing Vulkan pass " + std::string(name));
        }
        if (countCamera) {
            const auto stats = profiler.counters();
            const auto verify = [&](std::string_view name, double value) {
                const auto at = std::ranges::find(stats, name, &render::ProfileCount::name);
                if (at == stats.end() || at->value != value)
                    throw std::runtime_error("Incorrect Vulkan profiler counter " + std::string(name));
            };
            verify("Draws", 2);
            verify("Triangles", 4);
            verify("Objects", 2);
        }
        profiler.stop(); // The second submission must not leak into the next recording.
    }
    draw(); // Turning profiling off keeps the same camera counts.
}

// A frame can submit several lists before the first one has run. The time of each counts.
void countAll(const Clock& clock, const gpu::Config& config) {
    if (!clock.supported)
        return;
    namespace vk = gpu::vk;
    vk::Context context(config);
    constexpr VkDeviceSize size = 64 << 20;
    constexpr unsigned copies = 32; // Some milliseconds, much longer than the time between two submissions.
    constexpr std::array<render::ProfileName, 2> names{"First", "Second"};
    const vk::Buffer from(context, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, vk::Buffer::Placement::local);
    const vk::Buffer to(context, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::Buffer::Placement::local);
    // Timestamps of the test itself, around each pass.
    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = 2 * names.size();
    const auto around = vk::Owner<VkQueryPool, vkDestroyQueryPool>::make(context.device, "Create timestamps", vkCreateQueryPool, &info);
    vk::PassTimer timer(context);
    render::Profiler profiler;
    profiler.start();
    profiler.frame();
    for (unsigned i = 0; i < names.size(); ++i) {
        const auto cmd = timer.beginSlot(i);
        vkCmdResetQueryPool(cmd, around, 2 * i, 2);
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, around, 2 * i);
        timer.pass(names[i]);
        for (unsigned copy = 0; copy < copies; ++copy) {
            const VkMemoryBarrier written{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT,
                                          VK_ACCESS_TRANSFER_WRITE_BIT};
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &written, 0, nullptr, 0,
                                 nullptr);
            const VkBufferCopy region{0, 0, size};
            vkCmdCopyBuffer(cmd, from.buffer, to.buffer, 1, &region);
        }
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, around, 2 * i + 1);
        timer.submit();
    }
    profiler.frame();
    (void)timer.begin(); // Waits for both and reads them.
    timer.submit();
    context.wait();
    std::array<uint64_t, 2 * names.size()> ticks{};
    vk::check(vkGetQueryPoolResults(context.device, around, 0, info.queryCount, sizeof(ticks), ticks.data(), sizeof(uint64_t),
                                    VK_QUERY_RESULT_64_BIT), "Read timestamps");
    const auto between = [&](uint64_t begin, uint64_t end) {
        return end > begin ? double(end - begin) * double(context.properties.limits.timestampPeriod) / 1e6 : 0;
    };
    // The second list can reach its first timestamp while the first list still runs.
    const std::array took{between(ticks[0], ticks[1]), between(std::max(ticks[1], ticks[2]), ticks[3])};
    const auto rows = profiler.rows(render::ProfileTrack::graphics, 0);
    if (rows.size() != names.size())
        throw std::runtime_error("A list has no time");
    double whole = 0, sum = 0;
    for (std::size_t i = 0; i < names.size(); ++i) {
        std::printf("%s: %.4f ms of %.4f\n", names[i].c_str(), rows[i].worst, took[i]);
        whole += took[i];
        sum += rows[i].worst;
    }
    if (!(sum > .9 * whole && sum < 1.01 * whole))
        throw std::runtime_error("The passes do not add up to the time of both lists");
}

// Active offscreen + main pair over consecutive frames with no intermediate waits,
// verifying per-frame pass totals, call counts (2 per pass), reset mid-burst and
// clean ticket retirement across profiler stop/start sessions.
void checkOverlapPair(const Clock& clock, gpu::Pipeline& pipeline, render::Scene& scene,
                      const gpu::Config& config, const render::ViewInput& view, const gpu::Effects& effects,
                      const gpu::FrameStats::Totals& expectedMain) {
    if (clock.adapter != pipeline.adapter())
        throw std::runtime_error("Vulkan selected a different adapter for overlapped timing");
    const gpu::RenderTarget offscreen{config.width / 2, config.height / 2};
    pipeline.setTargets({&offscreen, 1});
    auto feedView = view;
    feedView.width = offscreen.width;
    feedView.height = offscreen.height;
    feedView.camera.aspect = float(offscreen.width) / float(offscreen.height);
    auto expectedFeed = expectedMain;
    expectedFeed.pixels = offscreen.width * offscreen.height;
    const std::initializer_list<std::string_view> expectedPasses{
        "Light uploads", "Reflective shadow map", "Opaque", "Transparent", "Temporal resolve"};
    const auto pair = [&](unsigned tick) {
        scene.nodes[1].local[3].x = .4f + .03f * float(tick);
        scene.updateWorld();
        auto f = feedView;
        auto m = view;
        f.camera.eye.x = -.02f * float(tick);
        m.camera.eye.x = .02f * float(tick);
        f.time = m.time = float(tick) / 60.f;
        gpu::FrameStats::Totals targetStats{}, mainStats{};
        pipeline.renderTo(0, f, {}, effects, render::ScenePolicy{}, &targetStats);
        if (targetStats != expectedFeed)
            throw std::runtime_error("Incorrect Vulkan overlapped target camera counts");
        pipeline.draw(m, {}, effects, render::ScenePolicy{}, nullptr, &mainStats);
        if (mainStats != expectedMain)
            throw std::runtime_error("Incorrect Vulkan overlapped main camera counts");
    };

    render::Profiler profiler;
    pair(0); // Warm both views (clears initial history) while profiler is off.
    constexpr unsigned frames = 6;
    constexpr std::size_t measured = frames - 1;
    for (unsigned session = 0; session < 2; ++session) {
        profiler.start();
        for (unsigned i = 0; i < frames; ++i) {
            if (i == 3)
                pipeline.reset();
            profiler.frame();
            pair(i);
        }
        double frameGpuSum = 0;
        for (std::size_t before = 0; before < measured; ++before) {
            const auto frame = profiler.latest(before);
            if (!frame || bool(frame->gpu) != clock.supported)
                throw std::runtime_error("Missing Vulkan overlapped frame timestamp");
            if (clock.supported) {
                if (!std::isfinite(*frame->gpu) || !(*frame->gpu > 0))
                    throw std::runtime_error("Invalid Vulkan overlapped frame GPU total");
                frameGpuSum += *frame->gpu;
            }
        }
        const auto rows = profiler.rows(render::ProfileTrack::graphics, measured);
        if (rows.empty() == clock.supported)
            throw std::runtime_error("Vulkan overlapped pass rows do not match timestamp support");
        if (clock.supported) {
            double rowSum = 0;
            for (const auto& row : rows) {
                if (!std::isfinite(row.ms) || row.ms < 0 || row.calls != 2.)
                    throw std::runtime_error("Invalid Vulkan overlapped pass duration or call count");
                rowSum += row.ms;
            }
            if (!(rowSum > 0) || std::abs(rowSum - frameGpuSum / double(measured)) > 1e-6 ||
                rows.size() != expectedPasses.size())
                throw std::runtime_error("Vulkan overlapped pass totals do not match recorded frames");
            for (const auto name : expectedPasses)
                if (std::ranges::find(rows, name, &render::ProfileRow::name) == rows.end())
                    throw std::runtime_error("Missing Vulkan overlapped pass " + std::string(name));
        }
        const auto stats = profiler.counters(measured);
        const auto verify = [&](std::string_view name, double value) {
            const auto at = std::ranges::find(stats, name, &render::ProfileCount::name);
            if (at == stats.end() || at->value != value)
                throw std::runtime_error("Incorrect Vulkan overlapped profiler counter " + std::string(name));
        };
        verify("Draws", 4);
        verify("Triangles", 8);
        verify("Objects", 4);
        profiler.stop(); // In-flight slots from the last pair must not leak into the next session.
    }
    pair(0); // Turning profiling off keeps the same dual-view camera counts.
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    const auto clock = probe(config);
    countAll(clock, config);
    const auto view = gpu::test::camera(config);
    auto scene = gpu::test::receiverAndBlocker();
    scene.materials[1].blend = true;
    scene.materials[1].base.a = .5f;
    {
        gpu::Device device(scene, config);
        render::Renderer<> renderer(scene);
        const auto draw = [&] { device.render(renderer.prepare(view)); };
        check(clock, device.adapter(), draw, {"Forward"}, false);
    }
    gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .photometric = true});
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    const gpu::FrameStats::Pass pass{.instances = 1, .calls = 1, .triangles = 2, .binds = 1};
    const gpu::FrameStats::Totals expected{
        .views = 1, .pixels = config.width * config.height, .opaque = pass, .transparent = pass};
    gpu::FrameStats::Totals stats;
    const auto direct = [&] {
        pipeline.draw(view, {}, effects, render::ScenePolicy{}, nullptr, &stats);
        if (stats != expected)
            throw std::runtime_error("Incorrect Vulkan direct camera counts");
    };
    check(clock, pipeline.adapter(), direct,
          {"Light uploads", "Reflective shadow map", "Opaque", "Transparent", "Temporal resolve"}, true);
    const gpu::RenderTarget feed{config.width, config.height};
    pipeline.setTargets({&feed, 1});
    const auto compose = [&] {
        pipeline.renderTo(0, view, {}, effects, render::ScenePolicy{}, &stats);
        pipeline.present({});
        if (stats != expected)
            throw std::runtime_error("Incorrect Vulkan target camera counts");
    };
    check(clock, pipeline.adapter(), compose,
          {"Light uploads", "Reflective shadow map", "Opaque", "Transparent", "Temporal resolve", "Clear"}, true);
    checkOverlapPair(clock, pipeline, scene, config, view, effects, expected);
    std::printf("Forward, camera, composition and overlapped pair counters passed. %s\n",
                clock.supported ? "Pass timestamps recorded." : "GPU clock unavailable. CPU counters only.");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Vulkan profiler check failed. %s\n", error.what());
    return 1;
}
