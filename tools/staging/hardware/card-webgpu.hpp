// SPDX-License-Identifier: MIT
#pragma once
#include "../../../raysynapse/device/webgpu/effects.hpp"

namespace hardware {
// A browser for offscreen.cpp. Only a pass of the scene makes programs that draw, so this is one, with a scene of one empty draw.
struct Card : private raysynapse::webgpu::ScenePass {
    using Gpu = raysynapse::webgpu::EffectContext;
    Card() : ScenePass(nothing(), "#surface", 16),
             gpu(ScenePass::gpu, [this](const char* file) { return shader("/shaders", file); },
                 [this](const raysynapse::webgpu::Program& program, bool later) { return pipeline(program, later, nullptr, later); }) {
        wgpu::AdapterInfo info;
        if (ScenePass::gpu.GetAdapterInfo(&info) != wgpu::Status::Success)
            throw std::runtime_error("WebGPU adapter information unavailable");
        for (const std::string_view field : {info.vendor, info.architecture, info.device, info.description})
            if (!field.empty())
                label.append(label.empty() ? "" : " ").append(field);
        if (label.empty())
            label = "WebGPU (adapter details withheld)";
    }
    [[nodiscard]] std::string_view name() const { return label; }
    [[nodiscard]] raysynapse::gpu::rhi::Limits limits() const {
        return {ScenePass::limits.maxStorageBufferBindingSize, ScenePass::limits.maxTextureDimension2D, 1, true};
    }
    void begin() {
        gpu.begin(0);
        list = ScenePass::gpu.CreateCommandEncoder();
        gpu.open();
    }
    [[nodiscard]] Gpu::Recorder recorder() const { return Gpu::Recorder(list); }
    void submit() {
        ScenePass::submit(list);
        gpu.submitted();
    }
    [[nodiscard]] static bool over() { return true; } // The bytes come when they can.
    static void drain() {} // A browser keeps what its queue still reads.

    static const raysynapse::render::Scene& nothing() {
        static const raysynapse::render::Scene scene{.draws = std::vector<raysynapse::render::Draw>(1)};
        return scene;
    }
    std::string label;
    wgpu::CommandEncoder list;
    Gpu gpu;
};
} // namespace hardware
