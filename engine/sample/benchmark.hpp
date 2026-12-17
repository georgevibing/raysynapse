#pragma once
#include "lighting.hpp"
#include <psapi.h>
#include <cctype>
#include <chrono>
#include <vector>

namespace {
struct Step {
    unsigned shot, pose;
};

struct Measurement {
    unsigned tick;
    Step step;
    double cpuMs, wallMs;
    engine::gpu::BenchmarkSample gpu;
};

// The driver sends the same integer schedule to both players. Read all inputs before timing.
void benchmark(const std::filesystem::path& directory, const std::filesystem::path& output,
               std::string_view backend, std::string_view mode) {
    using namespace engine;
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::duration<double, std::milli>;
    if ((backend != "raster" && backend != "dxr") ||
        (mode != "control" && mode != "capture" && mode != "timing"))
        throw std::invalid_argument("Invalid studio benchmark backend or mode");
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
    LightingStudio room(directory, backend == "dxr" ? gpu::Tracing::required : gpu::Tracing::raster, false,
                        false, gpu::Quality{.benchmark = mode == "timing"});
    const auto setup = Milliseconds(Clock::now() - start).count();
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
    PROCESS_MEMORY_COUNTERS memory{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)))
        throw std::runtime_error("Cannot query peak working set");
    std::cout << "Setup " << setup << " Peak " << memory.PeakWorkingSetSize << " First " << firstWallMs
              << '\n';
    for (const auto& m : samples)
        std::cout << "Frame " << m.tick << ' ' << m.step.shot << ' ' << m.step.pose << ' ' << m.cpuMs << ' '
                  << m.wallMs << ' ' << m.gpu.lightMs << ' ' << m.gpu.sceneMs << ' ' << m.gpu.resolveMs << ' '
                  << m.gpu.gpuMs << ' ' << m.gpu.videoBytes << '\n';
}
} // namespace
