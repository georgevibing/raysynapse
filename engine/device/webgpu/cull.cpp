// SPDX-License-Identifier: MIT
// The installed calls. The work is that of all APIs, whose headers stay private.
#include "cull.hpp"
#include "../passes/cull.hpp"
#include "effects.hpp"

namespace engine::webgpu {

struct CullPass::State {
    EffectContext effects;
    gpu::passes::CullPass<EffectContext> pass;
    EffectContext::Source instances;
};

CullPass::CullPass() = default;
CullPass::~CullPass() = default;

bool CullPass::available(const wgpu::Device& device, std::size_t draws) {
    if (!draws || draws > gpu::cull::MAX_COMMANDS)
        throw std::invalid_argument("Invalid culling allocation");
    if (!supported(device)) {
        render::writeLog(render::LogLevel::warning, "WebGPU", "GPU culling needs indirect-first-instance. Culling on the host");
        return false;
    }
    wgpu::Limits limits;
    if (device.GetLimits(&limits) != wgpu::Status::Success)
        throw std::runtime_error("WebGPU device limits unavailable");
    if (draws * sizeof(gpu::cull::Bounds) > limits.maxStorageBufferBindingSize ||
        gpu::cull::groups(draws) > limits.maxComputeWorkgroupsPerDimension)
        throw std::invalid_argument("Scene exceeds WebGPU culling limits");
    return true;
}

void CullPass::enable(const Device& device, const render::Scene& scene, const wgpu::Buffer& instances,
                      const std::function<wgpu::ShaderModule()>& load) {
    if (state)
        throw std::invalid_argument("Invalid culling allocation");
    const bool available = CullPass::available(device, scene.draws.size());
    const auto module = available ? load() : nullptr;
    auto next = std::make_unique<State>(EffectContext(device, [module](const char*) { return module; }, {}));
    next->instances = {.buffer = instances};
    next->pass.create(next->effects, scene, gpu::cull::FIRST_INSTANCE_ID, available);
    state = std::move(next);
}

bool CullPass::onGpu() const { return state && state->pass.arguments(); }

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
    state->effects.begin(0), state->effects.open(); // The queue orders its writes itself, so one turn is enough.
    EffectContext::Recorder recorder(encoder);
    state->pass.record(state->effects, recorder, viewProjection, state->instances, instanceCount);
    state->pass.submitted(); // The queue has the bounds, whatever comes of the encoder.
}

} // namespace engine::webgpu
