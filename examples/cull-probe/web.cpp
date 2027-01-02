// SPDX-License-Identifier: MIT
#include "probe.hpp"
#include <emscripten/emscripten.h>
#include <raysynapse/device/webgpu/cull.hpp>
#include <exception>
#include <memory>

namespace {
std::unique_ptr<CullProbe> probe;
CullProbe::Report report{};
std::string message, name;

template <class F> int checked(F fn) {
    try {
        message.clear();
        fn();
        return 1;
    } catch (const std::exception& error) {
        message = error.what();
        return 0;
    }
}
} // namespace

extern "C" {
// Recreates the device on the same canvas. runs merges adjacent identical blocks.
EMSCRIPTEN_KEEPALIVE int probe_init(unsigned width, unsigned height, int runs) {
    return checked([&] {
        probe.reset();
        const raysynapse::gpu::Config config{
            .width = width, .height = height, .shaderDirectory = "/shaders", .gpuCulling = true};
        // Ask the live device with the same check the renderer uses.
        const auto gpu = wgpu::Device::Acquire(emscripten_webgpu_get_device());
        if (!gpu)
            throw std::runtime_error("Provide a WebGPU device");
        CullProbe::startEmpty(config);
        probe = std::make_unique<CullProbe>(config, runs != 0, raysynapse::webgpu::CullPass::supported(gpu));
    });
}
EMSCRIPTEN_KEEPALIVE int probe_draw(int hidden, int gpuDriven, float time) {
    return checked([&] {
        if (!probe)
            throw std::logic_error("Initialize the probe first");
        report = probe->draw(hidden != 0, gpuDriven != 0, time);
    });
}
EMSCRIPTEN_KEEPALIVE int probe_submitted() {
    return int(report.submitted);
}
EMSCRIPTEN_KEEPALIVE int probe_expected() {
    return int(report.expected);
}
// gpu, host or direct for the last draw.
EMSCRIPTEN_KEEPALIVE const char* probe_route() {
    return CullProbe::describe(report.route);
}
EMSCRIPTEN_KEEPALIVE const char* probe_adapter() {
    name = probe ? probe->view().adapter() : std::string();
    return name.c_str();
}
EMSCRIPTEN_KEEPALIVE const char* probe_status() {
    return message.c_str();
}
}
