// SPDX-License-Identifier: MIT
#include "bend.hpp"
#include "../passes/bend.hpp"
#include "effects.hpp"

namespace raysynapse::gpu::d3d12 {
struct BendPass::Shared {
    Shared(Context& context, const std::filesystem::path& shaders) : gpu(context, shaders) {}
    EffectContext gpu;
    passes::deform::BendPass<EffectContext> pass;
};

void BendPass::create(Context& context, const std::filesystem::path& shaderDirectory,
                      std::span<const render::Vertex> source, size_t maxVertices) {
    if (shared)
        throw std::invalid_argument("Invalid bend allocation");
    auto made = std::make_shared<Shared>(context, shaderDirectory);
    made->pass.create(made->gpu, source, maxVertices, {});
    shared = std::move(made);
}

void BendPass::encode(List& list, ID3D12Resource& destination, UINT64 offset, const render::BendProfile& job,
                      bool reuseScratch) const {
    if (!shared)
        throw std::logic_error("Create a bend pass before it records");
    // Root constants are copied into the list, so one slot serves every range and frame.
    shared->pass.prepare(shared->gpu, 0, job, offset, destination.GetDesc().Width);
    EffectContext::Recorder recorder(list, shared->gpu);
    shared->pass.record(shared->gpu, recorder, {{&destination}, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_DEST}, reuseScratch);
}
} // namespace raysynapse::gpu::d3d12
