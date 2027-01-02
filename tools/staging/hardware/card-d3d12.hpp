// SPDX-License-Identifier: MIT
#pragma once
#include "../../../raysynapse/device/d3d12/effects.hpp"
#include "pack.hpp"

namespace hardware {
// Direct3D 12 for offscreen.cpp.
struct Card {
    using Gpu = raysynapse::gpu::d3d12::EffectContext;
    Card() : gpu(context, packed("shaders")), allocator(context.allocator()) {}
    [[nodiscard]] std::string_view name() const { return context.name; }
    [[nodiscard]] static raysynapse::gpu::rhi::Limits limits() { return {UINT32_MAX, D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION, 1, true}; }
    void begin() {
        gpu.begin(0);
        raysynapse::gpu::d3d12::check(allocator->Reset(), "Reset the commands");
        list = context.commandList(*allocator.Get());
        gpu.open();
    }
    [[nodiscard]] Gpu::Recorder recorder() { return {*list.Get(), gpu}; }
    void submit() { gpu.submitted(context.submit(*list.Get())); }
    [[nodiscard]] bool over() {
        const bool done = context.finished(context.latest());
        context.wait(0); // The fence of a lost device looks done as well. This throws then.
        return done;
    }
    void drain() noexcept {
        try {
            context.drain();
        } catch (...) {} // A device that has stopped reads nothing any more.
    }

    raysynapse::gpu::d3d12::Context context{raysynapse::gpu::d3d12::Context::Choice{}};
    Gpu gpu;
    raysynapse::gpu::d3d12::ComPtr<ID3D12CommandAllocator> allocator;
    raysynapse::gpu::d3d12::ComPtr<raysynapse::gpu::d3d12::List> list;
};
} // namespace hardware
