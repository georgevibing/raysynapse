#include <raysynapse/device/pipeline.hpp>
#ifdef FIELD_TIDAL
#include "basin.hpp"
#elif defined(FIELD_EXCHANGE)
#include "exchange.hpp"
#elif defined(FIELD_HISTOGRAM)
#include "histogram.hpp"
#elif defined(FIELD_PROBE)
#include "probe-readback.hpp"
#elif defined(FIELD_PRISM)
#include "prism.hpp"
#endif
#include <algorithm>
#include <array>
#include <stdexcept>
#include <string_view>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#else
#include <charconv>
#include <chrono>
#include <iostream>
#include <numeric>
#include <windows.h>
#endif

// Fixed-tick capture driver. The exchange example also runs a CPU control.
namespace {
using namespace raysynapse;
constexpr unsigned width = 640, height = 360;
#if defined(FIELD_EXCHANGE)
constexpr unsigned records = stream::records;
[[maybe_unused]] constexpr unsigned substeps = 5;
using Simulation = stream::Exchange;
#elif defined(FIELD_HISTOGRAM)
constexpr unsigned records = histogram::records;
[[maybe_unused]] constexpr unsigned substeps = 3;
using Simulation = histogram::Histogram;
#elif defined(FIELD_PLUME)
constexpr unsigned records = 221184, substeps = 10;
#elif defined(FIELD_PROBE)
constexpr unsigned records = 257, substeps = 3;
#elif defined(FIELD_TIDAL)
constexpr unsigned records = 65536, substeps = 4;
#endif
constexpr auto modes = std::to_array<std::string_view>(
    {"run", "off", "reset", "pause", "resize", "resume", "clear", "uncoupled", "fixed", "snapshots", "recenter"});
constexpr bool supported(std::string_view mode) {
#ifndef FIELD_PRISM
    if (mode == "recenter")
        return false;
#endif
    if (std::ranges::find(modes, mode) == modes.end())
        return false;
#ifndef FIELD_PROBE
    if (mode == "snapshots")
        return false;
#endif
#ifndef FIELD_TIDAL
    if (mode == "uncoupled")
        return false;
#ifndef FIELD_EXCHANGE
    if (mode == "fixed")
        return false;
#endif
#endif
    return true;
}

#ifdef FIELD_TIDAL
constexpr unsigned inputCount = basin::count;
render::Scene marker() {
    return basin::boat();
}
#else
#ifndef FIELD_PRISM
constexpr unsigned inputCount = 1;
#endif
// The probe and prism need a foreground depth discontinuity. Keep that same fixture
// outside the frustum for programs which fill the canvas independently.
render::Scene marker() {
    render::Scene scene;
    scene.nodes.push_back({"Depth marker"});
#if !defined(FIELD_PROBE) && !defined(FIELD_PRISM)
    scene.nodes.front().local[3].x = 50;
#endif
    scene.materials.push_back({"Marker", {.8f, .22f, .08f, 1}});
    for (int axis = 0; axis < 3; ++axis) {
        for (float sign : {-1.f, 1.f}) {
            glm::vec3 normal{}, u{}, v{};
            normal[axis] = sign;
            u[(axis + 1) % 3] = 1;
            v[(axis + 2) % 3] = sign;
            const auto base = unsigned(scene.vertices.size());
            for (glm::vec2 p : {glm::vec2{-1, -1}, {1, -1}, {1, 1}, {-1, 1}})
                scene.vertices.push_back({.5f * (normal + p.x * u + p.y * v), normal, (p + 1.f) * .5f,
                                          glm::vec4(u, 1), glm::vec4(1)});
            for (unsigned i : {0u, 1u, 2u, 0u, 2u, 3u})
                scene.indices.push_back(base + i);
        }
    }
    scene.draws.push_back({0, 0, 0, 36, glm::vec3(-.5f), glm::vec3(.5f)});
    scene.updateWorld();
    return scene;
}

#endif

gpu::Quality profile(unsigned frames, unsigned samples, std::string_view mode, bool timing) {
    if (!frames || frames > 3600 || (samples != 1 && samples != 4) || !supported(mode))
        throw std::invalid_argument("Check frame count (1..3600), sample count (1 or 4) and mode");
    gpu::Quality quality{.shadowResolution = 128, .sceneSamples = samples, .photometric = true};
#ifdef FIELD_PRISM
    quality.resolve = &prism::program();
#else
    quality.field = {inputCount, records};
#endif
#ifdef GRAPH_DRIVER
    quality.field.graph = true;
#endif
#if defined(RAYSYNAPSE_STUDIO_BENCHMARK) && !defined(__EMSCRIPTEN__)
    quality.benchmark = timing;
#else
    if (timing)
        throw std::invalid_argument("Enable RAYSYNAPSE_STUDIO_BENCHMARK on the native build for timing");
#endif
    return quality;
}

struct Take {
    render::Scene scene = marker();
    gpu::Pipeline pipeline;
#ifdef FIELD_TIDAL
    basin::Basin terrain;
#elif defined(FIELD_PROBE)
    ProbeReadback snapshots;
#elif defined(GRAPH_DRIVER)
    Simulation feedback;
    bool complete = false, apply = false;
#endif
    unsigned frames, index = 0;
    std::string_view mode;

    Take(const gpu::Config& config, unsigned count, unsigned samples, std::string_view control, bool timing)
        : pipeline(scene, config, profile(count, samples, control, timing)), frames(count), mode(control) {}

    // The browser yields while a snapshot is pending. No extra physics ticks.
    bool advance() {
#ifdef GRAPH_DRIVER
        if (!feedback.poll(pipeline, apply))
            return false;
        if (complete)
            return true;
#endif
        const bool extra = index >= frames;
        const bool reset = extra && mode == "reset";
        const bool bypass = mode == "off" || (mode == "resume" && index == frames);
        const unsigned tick = reset ? 0 : std::min(index, frames - 1);
        const float time = float(tick) / 60.f;
        if (extra && mode == "resize") {
            pipeline.resize(width / 2, height / 2);
            pipeline.resize(width, height);
        }
        const glm::vec3 eye{0, 2.4f, 4};
        const render::Perspective lens{
            eye, glm::normalize(-eye), glm::radians(45.f), float(width) / height, .04f, 100.f};
        const bool recenter = mode == "recenter";
        const render::ViewInput view{.camera = lens,
                                     .width = width,
                                     .height = height,
                                     .time = time,
                                     .sampling = recenter ? render::Sampling::temporal : render::Sampling::single,
                                     .jitter = recenter};
#ifdef FIELD_PROBE
        if (mode == "snapshots") {
            const bool done = snapshots.advance(pipeline, view);
            index = snapshots.draws;
            return done;
        }
#endif
        gpu::FrameStats::Totals submitted{};
#ifdef FIELD_PRISM
        gpu::Effects effects{.indirect = 0, .feedback = 0, .shadows = false, .samples = 1};
        effects.recenter = recenter;
        effects.resolve = prism::frame(tick, !bypass && !(extra && mode == "clear"));
        pipeline.draw(view, {.clear = {.01f, .02f, .04f, 1}}, effects, render::ScenePolicy{}, nullptr, &submitted);
#else
#ifdef GRAPH_DRIVER
        apply = mode != "fixed" && !extra;
        auto field = bypass ? gpu::FieldFrame{}
                            : feedback.frame(tick, reset, extra && !reset, extra && mode == "clear");
#else
#ifdef FIELD_TIDAL
        terrain.update(scene, time, mode != "uncoupled", mode != "fixed");
        const auto& inputs = terrain.data;
#else
        const std::array inputs{glm::vec4(time, 0, 0, 0)};
#endif
        gpu::FieldFrame field{inputs, extra && !reset ? 0u : substeps, reset || (extra && mode == "clear")};
        if (bypass)
            field = {};
#endif
        pipeline.draw(view, {.clear = {.01f, .02f, .04f, 1}},
                      {.indirect = 0, .feedback = 0, .shadows = false, .samples = 1},
                      render::ScenePolicy{}, nullptr, &submitted, field);
#endif
        if (!submitted.views)
            return false; // Retry the same tick when the surface or camera programs are ready.
        ++index;
        const bool last =
            index == frames + (mode == "resume" ? 2u
                               : (mode == "reset" || mode == "resize" || mode == "pause" || mode == "clear")
                                   ? 1u
                                   : 0u);
#ifdef GRAPH_DRIVER
#ifdef __EMSCRIPTEN__
        complete = last;
        if (feedback.pending)
            return false;
#else
        // This deterministic test explicitly waits. Pipeline::pollField never waits.
        while (!feedback.poll(pipeline, apply))
            SwitchToThread();
#endif
#endif
        return last;
    }
};
} // namespace

#ifdef __EMSCRIPTEN__
namespace {
std::unique_ptr<Take> take;
std::string status;
} // namespace
extern "C" {
EMSCRIPTEN_KEEPALIVE int beginTake(unsigned frames, unsigned samples, unsigned mode) {
    try {
        take.reset();
        take = std::make_unique<Take>(gpu::Config{width, height, "/shaders"}, frames, samples, modes.at(mode),
                                      false);
        status = take->pipeline.adapter();
        return 1;
    } catch (const std::exception& e) {
        status = e.what();
        return 0;
    }
}
EMSCRIPTEN_KEEPALIVE int advanceTake() {
    try {
        if (!take)
            throw std::logic_error("Create a field capture first");
        if (take->pipeline.compiling())
            return 3; // Yield for the browser's background compiler without advancing a tick.
        const unsigned before = take->index;
        const bool done = take->advance();
#ifdef FIELD_EXCHANGE
        if (done)
            status = stream::Exchange::describe(take->feedback.received);
#endif
        return (done ? 2 : 1) + (take->index == before ? 2 : 0);
    } catch (const std::exception& e) {
        status = e.what();
        return 0;
    }
}
EMSCRIPTEN_KEEPALIVE const char* message() {
    return status.c_str();
}
}
#else
namespace {
#ifdef RAYSYNAPSE_VULKAN
constexpr auto api = "Vulkan";
#else
constexpr auto api = "D3D12";
#endif
constexpr auto usage = "fields out.png [frames=60] [samples=1] [mode=run] [--timing] [--debug]\nfields "
                       "new_dir frames samples run --sequence\n"
                       "1..3600 frames, 1 or 4 samples, mode run|off|reset|pause|resize|resume|clear (prism adds recenter, tidal "
                       "adds uncoupled|fixed, exchange adds fixed, probe adds snapshots)\n";

unsigned number(std::string_view value) {
    unsigned n{};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), n);
    if (error != std::errc{} || end != value.data() + value.size())
        throw std::invalid_argument("Expected an unsigned integer, got " + std::string(value));
    return n;
}

std::filesystem::path shaders() {
    std::array<wchar_t, 32768> path{};
    const auto length = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    if (!length || length >= path.size())
        throw std::runtime_error("Cannot locate executable");
    return std::filesystem::path(path.data()).parent_path() / "shaders";
}

#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
void summary(std::string_view name, std::vector<double> samples) {
    std::ranges::sort(samples);
    std::cout << name << " ms mean "
              << std::accumulate(samples.begin(), samples.end(), 0.) / double(samples.size()) << " p95 "
              << samples[(95 * samples.size() - 1) / 100] << " p99 "
              << samples[(99 * samples.size() - 1) / 100] << " worst " << samples.back() << '\n';
}
#endif
} // namespace

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << usage;
        return 0;
    }
    bool debug = false, timing = false, sequence = false;
    while (argc > 2) {
        const std::string_view option = argv[argc - 1];
        if (option == "--sequence")
            sequence = true;
        else if (option == "--debug")
            debug = true;
        else if (option == "--timing")
            timing = true;
        else
            break;
        --argc;
    }
    if (argc < 2 || argc > 5)
        throw std::invalid_argument("Provide an output file and up to three capture settings");
    const std::filesystem::path output = argv[1];
    if ((!sequence && output.extension() != ".png") || std::filesystem::exists(output))
        throw std::invalid_argument("Use a fresh output directory for --sequence or a new .png path for " +
                                    output.string());
    const unsigned frames = argc > 2 ? number(argv[2]) : 60;
    const unsigned samples = argc > 3 ? number(argv[3]) : 1;
    const std::string_view mode = argc > 4 ? argv[4] : "run";
    if (mode == "snapshots" && timing)
        throw std::invalid_argument("Snapshot lifecycle control does not support timing");
    if (sequence && (timing || mode != "run"))
        throw std::invalid_argument("Use --sequence with run and without --timing");
    Take take({.width = width, .height = height, .shaderDirectory = shaders(), .debug = debug}, frames,
              samples, mode, timing);
    std::cout << api << " raster | " << take.pipeline.adapter() << " | " << width << "x" << height << " "
              << samples << "x MSAA | ";
#ifdef FIELD_PRISM
    std::cout << "custom resolve | ";
#else
    std::cout << records << " records | " << substeps << " steps | ";
#endif
    std::cout << frames << " ticks | " << mode << '\n';
    if (sequence) {
        if (!std::filesystem::create_directories(output))
            throw std::runtime_error("Cannot create sequence folder");
        while (take.index < frames) {
            const auto path = output / (std::to_string(take.index) + ".png");
            take.advance();
            take.pipeline.capture(path);
        }
        return 0;
    }
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
    if (timing) {
        using Clock = std::chrono::steady_clock;
        const unsigned warmup = std::min(30u, frames / 2);
        std::vector<double> gpuMs, resolveMs, sceneMs, lightMs, submitMs;
        uint64_t peak = 0;
        for (;;) {
            const auto start = Clock::now();
            const bool done = take.advance();
            const auto cpu = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            const auto sample = take.pipeline.benchmarkSample();
            if (take.index > warmup && take.index <= frames) {
                gpuMs.push_back(sample.gpuMs);
                resolveMs.push_back(sample.resolveMs);
                lightMs.push_back(sample.lightMs);
                sceneMs.push_back(sample.sceneMs);
                submitMs.push_back(cpu);
                peak = std::max(peak, sample.videoBytes);
            }
            if (done)
                break;
        }
        std::cout << "Serialized ticks " << warmup << ".." << frames - 1 << " peak video bytes " << peak
                  << '\n';
        summary("Submit", submitMs);
        summary("Light", lightMs);
        summary("Scene", sceneMs);
        summary("Resolve", resolveMs);
        summary("GPU", gpuMs);
    } else
#endif
        while (!take.advance()) {
        }
#ifdef FIELD_EXCHANGE
    std::cout << "Exchange " << stream::Exchange::describe(take.feedback.received) << '\n';
#endif
    take.pipeline.capture(output);
    return 0;
} catch (const std::exception& e) {
    std::cerr << "Fields capture failed. " << e.what() << '\n' << usage;
    return 1;
}
#endif
