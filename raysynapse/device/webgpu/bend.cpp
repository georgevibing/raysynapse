// SPDX-License-Identifier: MIT
#include "bend.hpp"
#include "../passes/bend.hpp"
#include "effects.hpp"

namespace raysynapse::webgpu {
struct BendPass::Shared {
    Shared(const Device& device, const wgpu::ShaderModule& module, unsigned ranges)
        : effects(device, [module](const char*) { return module; }, {}), slots(ranges) {}
    EffectContext effects;
    gpu::passes::deform::BendPass<EffectContext> pass;
    unsigned slots;
};

void BendPass::create(const Device& device, const wgpu::Queue&, const wgpu::ShaderModule& module,
                      std::span<const render::Vertex> bindPose, size_t maxVertices, unsigned count) {
    wgpu::Limits limits;
    if (shared || device.GetLimits(&limits) != wgpu::Status::Success)
        throw std::invalid_argument("Invalid bend allocation");
    auto made = std::make_shared<Shared>(device, module, count);
    made->pass.create(made->effects, bindPose, maxVertices,
                      {.slots = count, .binding = limits.maxStorageBufferBindingSize, .groups = limits.maxComputeWorkgroupsPerDimension});
    shared = std::move(made);
}

void BendPass::encode(const wgpu::Queue&, const wgpu::CommandEncoder& encoder, const wgpu::Buffer& destination,
                      size_t field, size_t offset, const render::BendProfile& job) const {
    if (!shared || field >= shared->slots)
        throw std::out_of_range("Create a bend pass with a slot for each range");
    shared->pass.prepare(shared->effects, unsigned(field), job, offset, destination.GetSize());
    EffectContext::Recorder recorder(encoder);
    shared->pass.record(shared->effects, recorder, {.source = {.buffer = destination}});
}
} // namespace raysynapse::webgpu
