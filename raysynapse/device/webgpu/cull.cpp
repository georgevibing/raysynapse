// SPDX-License-Identifier: MIT
// Exported functions. The shared implementation is in private headers.
#include "cull.hpp"
#include "../passes/cull.hpp"
#include "effects.hpp"

namespace raysynapse::webgpu {

struct CullPass::State {
    EffectContext effects;
    gpu::passes::CullPass<EffectContext> pass;
    EffectContext::Source instances;
};

CullPass::CullPass() = default;
CullPass::~CullPass() = default;

gpu::cull::Limits CullPass::limits(const wgpu::Device& device) {
    wgpu::Limits limits;
    if (device.GetLimits(&limits) != wgpu::Status::Success)
        throw std::runtime_error("WebGPU device limits unavailable");
    return {.bytes = limits.maxStorageBufferBindingSize, .groups = limits.maxComputeWorkgroupsPerDimension,
            .missing = supported(device) ? nullptr : "The WebGPU device was created without the feature indirect-first-instance"};
}

void CullPass::enable(const Device& device, const render::Scene& scene, const wgpu::Buffer& instances,
                      const std::function<wgpu::ShaderModule()>& load) {
    if (state)
        throw std::invalid_argument("Invalid culling allocation");
    const auto most = limits(device);
    const auto module = gpu::cull::obstacle(scene.draws.size(), most) ? nullptr : load();
    auto next = std::make_unique<State>(EffectContext(device, [module](const char*) { return module; }, {}));
    next->instances = {.buffer = instances};
    next->pass.create(next->effects, scene, gpu::cull::FIRST_INSTANCE_ID, most);
    state = std::move(next);
}

bool CullPass::onGpu() const { return state && state->pass.arguments(); }
const char* CullPass::reason() const { return state ? state->pass.reason() : ""; }

const wgpu::Buffer& CullPass::argumentBuffer() const {
    static const wgpu::Buffer none;
    return onGpu() ? state->pass.arguments()->buffer : none;
}

const gpu::cull::Plan& CullPass::selected() const noexcept {
    static const gpu::cull::Plan empty;
    return state ? state->pass.selected() : empty;
}

bool CullPass::prepare(std::span<const render::Draw> draws, std::span<const unsigned> ids, bool instanceRuns,
                       uint32_t firstSkinned) {
    if (!enabled())
        throw std::logic_error("Enable Config::gpuCulling for gpuDriven frames");
    return state->pass.prepare(draws, ids, firstSkinned, instanceRuns);
}

std::span<const unsigned> CullPass::survivors(const glm::mat4& viewProjection, std::span<const render::Instance> instances,
                                              std::span<const unsigned> ids) {
    if (!enabled())
        throw std::logic_error("Enable culling before selecting host draws");
    return state->pass.survivors(viewProjection, instances, ids);
}

void CullPass::encode(const wgpu::Queue&, const wgpu::CommandEncoder& encoder, const glm::mat4& viewProjection,
                      size_t instanceCount) {
    if (!onGpu())
        throw std::logic_error("GPU culling unavailable");
    state->effects.begin(0), state->effects.open(); // Queue writes are ordered, so one set of constants is enough.
    EffectContext::Recorder recorder(encoder);
    state->pass.record(state->effects, recorder, viewProjection, state->instances, instanceCount);
    state->pass.submitted(); // The bounds are uploaded even when the encoder is discarded.
}

} // namespace raysynapse::webgpu
