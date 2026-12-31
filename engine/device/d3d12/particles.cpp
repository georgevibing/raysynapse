// SPDX-License-Identifier: MIT
#include "particles.hpp"

#include "../passes/particles.hpp"
#include "effects.hpp"

namespace engine::gpu::d3d12 {

struct ParticleBatch::State {
    using Batch = passes::particles::Batch<EffectContext>;
    struct Submission {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<List> list;
        UINT64 fence = 0;
        Resource flow;
    };
    Context& context;
    EffectContext gpu;
    Batch batch;
    ComPtr<ID3D12CommandSignature> signature;
    std::array<Submission, FRAME_COUNT> frames;
    unsigned next = 0;

    State(Context& device, const Shaders& shaders, std::span<const std::byte> contacts, const passes::particles::Pool& pool)
        : context(device), gpu(device, {}), batch(gpu, pool, [&](const rhi::KernelDesc& desc) {
              const auto entry = std::ranges::find(entries, std::string_view(desc.entry));
              return gpu.kernel(desc, entry == entries.end() ? contacts : shaders[std::size_t(entry - entries.begin())]);
          }), signature(indirect(*device.gpu.Get(), D3D12_INDIRECT_ARGUMENT_TYPE_DRAW, sizeof(D3D12_DRAW_ARGUMENTS))) {
        for (auto& frame : frames) {
            frame.allocator = context.allocator();
            frame.list = context.commandList(*frame.allocator.Get());
            check(frame.list->Close(), "Close particle list");
        }
    }

    // Every list is a submission of its own.
    UINT64 send(auto&& record) {
        auto& frame = frames[next];
        context.wait(frame.fence);
        gpu.begin(next);
        check(frame.allocator->Reset(), "Reset particle allocator");
        check(frame.list->Reset(frame.allocator.Get(), nullptr), "Reset particle list");
        gpu.open();
        try {
            EffectContext::Recorder recorder(*frame.list.Get(), gpu);
            record(recorder);
        } catch (...) {
            frame.list->Close(); // An open one cannot start again.
            throw;
        }
        frame.fence = context.submit(*frame.list.Get());
        next = (next + 1) % FRAME_COUNT;
        gpu.submitted(frame.fence), batch.submitted();
        return frame.fence;
    }

    // How many cells the programs can read there.
    [[nodiscard]] UINT64 readable(const ParticleFlow& flow) const {
        if (!flow.buffer)
            throw std::invalid_argument("Particle flow requires a buffer");
        for (const auto* own : {&batch.particles, &batch.keys, &batch.counts, &batch.hits, &batch.rules})
            if (flow.buffer == own->resource)
                throw std::invalid_argument("Particle velocity cannot alias batch buffers");
        ComPtr<ID3D12Device> device;
        ComPtr<IUnknown> owner, expected;
        D3D12_HEAP_PROPERTIES heap{};
        if (FAILED(flow.buffer->GetDevice(IID_PPV_ARGS(&device))) || FAILED(device.As(&owner)) ||
            FAILED(context.gpu.As(&expected)) || owner != expected ||
            FAILED(flow.buffer->GetHeapProperties(&heap, nullptr)) ||
            heap.Type == D3D12_HEAP_TYPE_READBACK)
            throw std::invalid_argument("Particle velocity requires a readable buffer on this device");
        const auto info = flow.buffer->GetDesc();
        if (info.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
            (info.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE))
            throw std::invalid_argument("Invalid particle velocity buffer");
        return std::min<UINT64>(info.Width / sizeof(particle::Vec4), UINT32_MAX);
    }
};

ParticleBatch::ParticleBatch(Context& device, const Shaders& shaders, unsigned capacity, float dt,
                             std::span<const std::byte> interactionShader, unsigned maxTriangles, bool moving) {
    if (moving && interactionShader.empty())
        throw std::invalid_argument("Moving contacts require particleInteract.dxil");
    for (auto bytes : shaders)
        if (bytes.empty())
            throw std::invalid_argument("Missing particle shader");
    state = std::make_unique<State>(device, shaders, interactionShader,
                                    passes::particles::Pool{capacity, dt, maxTriangles, !interactionShader.empty(), moving});
}
ParticleBatch::~ParticleBatch() {
    // Draws submitted by the caller may still reference pool, order and args.
    try {
        state->context.drain();
    } catch (...) { /* Destruction after device loss. */
    }
}

unsigned ParticleBatch::tick() const { return state->batch.tick(); }
bool ParticleBatch::ready() const { return state->batch.ready(); }
ID3D12Resource& ParticleBatch::pool() const { return *state->batch.particles.resource.Get(); }
ID3D12Resource& ParticleBatch::order() const { return *state->batch.keys.resource.Get(); }
ID3D12Resource& ParticleBatch::arguments() const { return *state->batch.counts.resource.Get(); }
unsigned ParticleBatch::roots() const { return state->batch.roots(); }
ID3D12Resource* ParticleBatch::eventCounters() const {
    return state->batch.interacting() ? state->batch.hits.resource.Get() : nullptr;
}

void ParticleBatch::setInteractions(std::span<const particle::Triangle> mesh, std::span<const particle::Child> chain,
                                    float friction) {
    state->batch.interact(mesh, chain, friction);
}
void ParticleBatch::setMovingCollider(std::span<const particle::Triangle> before, std::span<const particle::Triangle> after) {
    state->batch.move(before, after);
}
void ParticleBatch::reset() { state->batch.reset(); }

void ParticleBatch::load(std::span<const particle::Particle> records) {
    auto& [context, gpu, batch, signature, frames, next] = *state;
    if (batch.prepare(records))
        context.wait(state->send([&](auto& recorder) { batch.load(gpu, recorder, records); }));
}

UINT64 ParticleBatch::run(const ParticleInput& input) {
    auto& batch = state->batch;
    if (!batch.prepare(input, [&](const ParticleFlow& flow) { return state->readable(flow); }))
        return 0;
    return state->send([&](auto& recorder) {
        auto& held = state->frames[state->next].flow;
        held = input.flow ? input.flow->buffer : nullptr;
        batch.record(state->gpu, recorder, held ? std::optional(EffectContext::Source{held}) : std::nullopt);
    });
}

void ParticleBatch::bind(List& list, UINT poolRoot, UINT orderRoot) const {
    list.SetGraphicsRootShaderResourceView(poolRoot, pool().GetGPUVirtualAddress());
    list.SetGraphicsRootShaderResourceView(orderRoot, order().GetGPUVirtualAddress());
}
void ParticleBatch::draw(List& list) const {
    if (ready())
        list.ExecuteIndirect(state->signature.Get(), 1, &arguments(), 0, nullptr, 0);
}

} // namespace engine::gpu::d3d12
