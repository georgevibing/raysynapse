#pragma once
#include "lighting.hpp"
#ifdef _WIN32
#include <psapi.h>
#else
#include <sys/resource.h>
#endif
#include <cctype>
#include <chrono>
#include <cstdint>
#include <vector>

namespace {
struct Step {
    unsigned shot, pose;
};

struct Measurement {
    unsigned tick;
    Step step;
    double cpuMs, wallMs;
    raysynapse::gpu::BenchmarkSample gpu;
};

// The driver sends the same integer schedule to both players. Read all inputs before timing.
void benchmark(const std::filesystem::path& directory, const std::filesystem::path& output,
               std::string_view backend, std::string_view mode) {
    using namespace raysynapse;
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::duration<double, std::milli>;
#ifdef RAYSYNAPSE_VULKAN
    const bool rays = backend == "vulkan-ray";
    if (!rays && backend != "vulkan-raster")
        throw std::invalid_argument("Use vulkan-raster or vulkan-ray with the Vulkan studio benchmark");
#else
    const bool rays = backend == "dxr";
    if (!rays && backend != "raster")
        throw std::invalid_argument("Use raster or dxr with the D3D12 studio benchmark");
#endif
    if (mode != "control" && mode != "capture" && mode != "timing")
        throw std::invalid_argument("Invalid studio benchmark mode");
    const auto number = [](unsigned& value) {
        std::cin >> std::ws;
        return std::isdigit(std::cin.peek()) && (std::cin >> value);
    };
    unsigned warmup{}, length{};
    if (!number(warmup) || !number(length) || warmup > 600 || !length || length > 3600)
        throw std::invalid_argument("Invalid studio warmup or length");
    std::vector<Step> route(warmup + length);
    for (auto& step : route)
        if (!number(step.shot) || !number(step.pose) || step.shot >= LightingStudio::count || step.pose > 120)
            throw std::invalid_argument("Expected a studio shot and a 60 Hz ribbon tick");
    std::cin >> std::ws;
    if (!std::cin.eof() || std::cin.bad())
        throw std::invalid_argument("Unexpected data after the studio schedule");
    std::vector<Measurement> samples;
    samples.reserve(length);
    const auto start = Clock::now();
    LightingStudio room(directory, rays ? gpu::Tracing::required : gpu::Tracing::raster, false,
                        false, gpu::Quality{.benchmark = mode == "timing"});
    const auto setup = Milliseconds(Clock::now() - start).count();
    if (room.tracing() != rays)
        throw std::runtime_error("Studio benchmark did not activate the requested tracing mode");
#ifdef RAYSYNAPSE_VULKAN
    std::cout << "Backend Vulkan\nTechnique " << backend << "\nAdapter " << room.pipeline().adapter()
              << "\nTracing " << room.tracing() << '\n';
#endif
    const auto expectUnavailable = [&](const char* reason) {
        try {
            (void)room.pipeline().benchmarkSample();
        } catch (const std::logic_error&) {
            return;
        }
        throw std::logic_error(reason);
    };
    expectUnavailable("Studio accepted timestamps before the first draw");
    double firstWallMs = 0;
    for (size_t i = 0; i < route.size(); ++i) {
        const auto begin = Clock::now();
        room.draw(route[i].shot, double(route[i].pose) / 60.);
        const auto submitted = Clock::now();
        if (mode == "capture") {
            if (i >= warmup)
                room.capture(output / (std::to_string(i - warmup) + ".png"));
            continue;
        }
        // Exactly one frame in flight for both modes. Resolve outside the CPU submission interval.
        room.pipeline().benchmarkWait();
        const auto end = Clock::now();
        if (i == 0)
            firstWallMs = Milliseconds(end - begin).count();
        if (i == 0 && mode == "control")
            expectUnavailable("Studio accepted timestamps with queries disabled");
        const auto gpu = mode == "timing" ? room.pipeline().benchmarkSample() : gpu::BenchmarkSample{};
        if (i >= warmup)
            samples.push_back({static_cast<unsigned>(i - warmup), route[i],
                               Milliseconds(submitted - begin).count(), Milliseconds(end - begin).count(),
                               gpu});
    }
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS memory{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)))
        throw std::runtime_error("Cannot query peak working set");
    const auto peakBytes = memory.PeakWorkingSetSize;
#else
    // Linux and Android return ru_maxrss in KiB.
    rusage memory{};
    if (getrusage(RUSAGE_SELF, &memory) != 0 || memory.ru_maxrss <= 0)
        throw std::runtime_error("Cannot query peak resident memory with getrusage");
    const auto peakBytes = std::uint64_t(memory.ru_maxrss) * 1024;
#endif
    std::cout << "Setup " << setup << " Peak " << peakBytes << " First " << firstWallMs << '\n';
    for (const auto& m : samples)
        std::cout << "Frame " << m.tick << ' ' << m.step.shot << ' ' << m.step.pose << ' ' << m.cpuMs << ' '
                  << m.wallMs << ' ' << m.gpu.lightMs << ' ' << m.gpu.sceneMs << ' ' << m.gpu.resolveMs << ' '
                  << m.gpu.gpuMs << ' ' << m.gpu.videoBytes << '\n';
}
} // namespace
