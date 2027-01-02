// SPDX-License-Identifier: MIT
// Destroy a pipeline whose worker threads exist or still prepare programs. When the destructor returns, no thread of
// the renderer may be left and nothing may hold the device. Threads of a driver are not counted.
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#ifndef _WIN32
#error "This test reads the thread list of Windows"
#endif
#include "../workers.hpp"
#ifndef RAYSYNAPSE_VULKAN_WORKERS
#include <d3d12.h>
#include <dxgi1_6.h>
#endif

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

unsigned ownThreads() { return unsigned(gpu::test::ownThreads().size()); }

#ifdef RAYSYNAPSE_VULKAN_WORKERS
void run(const gpu::Config& config) {
    auto scene = gpu::test::crowd();
    const auto before = ownThreads();
    for (unsigned turn = 0; turn < 3; ++turn) {
        auto pipeline = std::make_unique<gpu::Pipeline>(
            scene, config, gpu::test::crowdQuality());
        pipeline->setShadowPages(render::shadows::Options::sun(1, 5));
        for (unsigned i = 0; i <= turn; ++i)
            pipeline->draw(gpu::test::camera(config), {.ambient = glm::vec3(.08f), .direction = {1, .21f + .01f * float(i), 1}},
                           {.extent = 3, .indirect = 0, .reflections = 0}, gpu::test::Casters{});
        require(pipeline->shadowStats().draws >= 512, "The shadow page has too few casters for a recording worker");
        const auto running = ownThreads();
        require(running > before, "No worker started. The scene no longer reaches its limits");
        pipeline.reset();
        const auto after = ownThreads();
        require(after == before, std::to_string(after - before) + " worker threads outlived the pipeline");
        std::printf("Turn %u: %u worker threads before the destructor, 0 after it\n", turn, running - before);
    }
}
#else
template <class T> struct Held {
    T* p = nullptr;
    ~Held() { if (p) p->Release(); }
    unsigned references() const { return p->AddRef(), unsigned(p->Release()); }
};
void run(const gpu::Config& config) {
    // One device exists per adapter and process, so this is the renderer's own device and its count shows every holder.
    Held<IDXGIFactory6> factory;
    Held<IDXGIAdapter1> adapter;
    Held<ID3D12Device> device;
    require(SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory.p))) &&
                SUCCEEDED(factory.p->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter.p))) &&
                SUCCEEDED(D3D12CreateDevice(adapter.p, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device.p))),
            "Cannot open the hardware adapter");
    const auto before = device.references();
    const auto threads = ownThreads();
    auto scene = gpu::test::receiverAndBlocker();
    for (unsigned turn = 0; turn < 3; ++turn) {
        auto pipeline = std::make_unique<gpu::Pipeline>(
            scene, config,
            gpu::Quality{.shadowResolution = 128, .photometric = true, .virtualGeometry = 0, .occlusionCulling = false, .openSky = true, .outputPass = true});
        gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
        effects.openSky.tier = render::SkyTier::medium;
        effects.openSky.clouds = {.cover = .8f, .heaps = .45f, .height = 1200, .thickness = 1100};
        pipeline->draw(gpu::test::camera(config), {.clear = {0, 0, 0, 1}}, effects);
        require(pipeline->openSkyState().cloudsComing, "The cloud programs were ready at once, so no worker was running");
        const auto running = device.references();
        const auto from = std::chrono::steady_clock::now();
        pipeline.reset();
        const auto waited = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
        const auto after = device.references();
        require(running > before && after == before, std::to_string(int(after) - int(before)) + " references to the device outlived the pipeline");
        require(ownThreads() == threads, "A worker thread outlived the pipeline");
        std::printf("Turn %u: programs were still compiling, the destructor took %.0f ms, device references %u to %u\n", turn, waited, running, after);
    }
    // The control: a thread that is never joined keeps the device alive, and the count shows it.
    device.p->AddRef();
    std::thread late([&] { std::this_thread::sleep_for(std::chrono::milliseconds(200)); device.p->Release(); });
    const bool seen = device.references() != before && ownThreads() == threads + 1;
    late.join();
    require(seen && device.references() == before, "The check cannot see a thread that still holds the device");
}
#endif
} // namespace

int main(int argc, char** argv) try {
    const auto config = gpu::test::captureConfig(argc, argv);
    run(config);
    std::puts("Every worker joined before its device closed");
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
