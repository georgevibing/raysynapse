// SPDX-License-Identifier: MIT
#include "particles.hpp"

#include "../passes/particles.hpp"
#include "effects.hpp"
#include "pass-timing.hpp"

namespace engine::gpu::vk {
namespace {
void visible(VkCommandBuffer cmd, VkPipelineStageFlags src, VkAccessFlags write, VkPipelineStageFlags dst,
             VkAccessFlags read) {
    const VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, write, read};
    vkCmdPipelineBarrier(cmd, src, dst, 0, 1, &barrier, 0, nullptr, 0, nullptr);
}

void copy(VkCommandBuffer cmd, const Buffer& from, const Buffer& to, VkDeviceSize bytes,
          VkDeviceSize offset = 0) {
    const VkBufferCopy region{0, offset, bytes};
    vkCmdCopyBuffer(cmd, from.buffer, to.buffer, 1, &region);
}

} // namespace

struct ParticleBatch::State {
    Context& context;
    EffectContext gpu;
    passes::particles::Batch<EffectContext> batch;
    std::shared_ptr<const Buffer> velocity; // Of the last run.

    State(Context& ctx, const std::filesystem::path& directory, const passes::particles::Pool& pool)
        : context(ctx), gpu(ctx, directory), batch(gpu, pool, [&](const rhi::KernelDesc& desc) { return gpu.kernel(desc); }) {}

    // Refuses a device before anything is made for it.
    static const passes::particles::Pool& fits(const Context& ctx, const passes::particles::Pool& pool) {
        if (pool.moving && !pool.contacts)
            throw std::invalid_argument("Moving contacts require particleInteract");
        const auto& limits = ctx.properties.limits;
        const unsigned stores = pool.contacts ? 6 : 4;
        if (pool.count &&
            (limits.maxComputeWorkGroupInvocations < particle::BLOCK || limits.maxComputeWorkGroupSize[0] < particle::BLOCK ||
             limits.maxComputeWorkGroupCount[0] < particle::layout(pool.count, true).groups ||
             stores > limits.maxPerStageDescriptorStorageBuffers || stores > limits.maxDescriptorSetStorageBuffers ||
             stores + 1 > limits.maxPerStageResources || sizeof(particle::Frame) > limits.maxUniformBufferRange))
            throw std::runtime_error("Particle batch exceeds Vulkan compute or descriptor limits");
        return pool;
    }

    // How many cells the programs can read there.
    [[nodiscard]] VkDeviceSize readable(const ParticleFlow& flow) const {
        if (!flow.buffer || !flow.buffer->storageOn(context))
            throw std::invalid_argument("Particle flow requires a storage buffer on this device");
        for (const vk::Buffer* own : {&batch.particles, &batch.keys, &batch.counts, &batch.hits, &batch.rules})
            if (flow.buffer->buffer == own->buffer)
                throw std::invalid_argument("Particle flow cannot alias batch buffers");
        return (std::min)(flow.buffer->size, VkDeviceSize(context.properties.limits.maxStorageBufferRange)) / sizeof(particle::Vec4);
    }

    // Every list is a submission of its own, after all that the context got before.
    void send(auto&& record) {
        const auto cmd = context.begin();
        gpu.begin(0);
        visible(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
        EffectContext::Recorder recorder(cmd);
        record(recorder);
        visible(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT);
        // A diagnostic can throw after the native queue has accepted the work.
        trackSubmission(context, [&] { context.submit(); },
                        [&](std::uint64_t serial, bool) { gpu.submitted(serial), batch.submitted(); }, [] {});
    }
};

ParticleBatch::ParticleBatch(Context& ctx, const std::filesystem::path& directory, unsigned capacity,
                             float dt, bool interactions, unsigned maxTriangles, bool moving) {
    const passes::particles::Pool pool{capacity, dt, maxTriangles, interactions, moving};
    state = std::make_unique<State>(ctx, directory, State::fits(ctx, pool));
}

ParticleBatch::~ParticleBatch() {
    try {
        state->context.wait();
    } catch (...) { /* Destruction after device loss. */
    }
}

unsigned ParticleBatch::tick() const noexcept { return state->batch.tick(); }
unsigned ParticleBatch::roots() const noexcept { return state->batch.roots(); }
bool ParticleBatch::ready() const noexcept { return state->batch.ready(); }
VkBuffer ParticleBatch::pool() const noexcept { return state->batch.pool.count ? state->batch.particles.buffer : VK_NULL_HANDLE; }
VkBuffer ParticleBatch::order() const noexcept { return state->batch.pool.count ? state->batch.keys.buffer : VK_NULL_HANDLE; }
VkBuffer ParticleBatch::arguments() const noexcept { return state->batch.pool.count ? state->batch.counts.buffer : VK_NULL_HANDLE; }
VkBuffer ParticleBatch::eventCounters() const noexcept {
    return state->batch.pool.count && state->batch.interacting() ? state->batch.hits.buffer : VK_NULL_HANDLE;
}

void ParticleBatch::reset() noexcept { state->batch.reset(); }

void ParticleBatch::setInteractions(std::span<const particle::Triangle> mesh,
                                    std::span<const particle::Child> chain, float friction) {
    state->batch.interact(mesh, chain, friction);
}

void ParticleBatch::setMovingCollider(std::span<const particle::Triangle> before,
                                      std::span<const particle::Triangle> after) {
    state->batch.move(before, after);
}

void ParticleBatch::load(std::span<const particle::Particle> records) {
    auto& p = *state;
    if (!p.batch.prepare(records))
        return;
    p.send([&](auto& recorder) { p.batch.load(p.gpu, recorder, records); });
    p.context.wait();
}

bool ParticleBatch::run(const ParticleInput& input) {
    auto& p = *state;
    if (!p.batch.prepare(input, [&](const ParticleFlow& flow) { return p.readable(flow); }))
        return false;
    std::optional<EffectContext::Source> flow;
    if (input.flow) {
        const auto& field = *input.flow;
        flow = {.buffer = field.buffer->buffer,
                .bytes = VkDeviceSize(field.grid[0]) * field.grid[1] * field.grid[2] * sizeof(particle::Vec4),
                .serial = field.buffer->serial};
    }
    p.send([&](auto& recorder) {
        p.velocity = input.flow ? input.flow->buffer : nullptr;
        p.batch.record(p.gpu, recorder, flow);
    });
    return true;
}

void ParticleBatch::bind(VkDescriptorSet set, unsigned poolBinding, unsigned orderBinding) const {
    const auto& batch = state->batch;
    if (!set || poolBinding == orderBinding || !batch.pool.count)
        throw std::invalid_argument("Bind a nonempty particle batch to two distinct storage slots");
    constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindBuffer(state->context.device, set, poolBinding, storage, batch.particles);
    bindBuffer(state->context.device, set, orderBinding, storage, batch.keys, 0, batch.pool.count * sizeof(uint32_t) * 2);
}

void ParticleBatch::draw(VkCommandBuffer cmd) const {
    if (ready())
        vkCmdDrawIndirect(cmd, state->batch.counts.buffer, 0, 1, sizeof(VkDrawIndirectCommand));
}

ParticleSnapshot ParticleBatch::readback() const {
    auto& [context, gpu, batch, velocity] = *state;
    if (!ready())
        throw std::logic_error("Run the particle batch before diagnostic readback");
    ParticleSnapshot result;
    result.pool.resize(batch.pool.count);
    result.order.resize(batch.pool.count);
    if (batch.interacting())
        result.events.resize(batch.pool.moving ? 2 * batch.pool.count : batch.pool.count);
    const auto keys = result.order.size() * sizeof(result.order.front());
    const auto hits = result.events.size() * sizeof(result.events.front());
    const auto orderOffset = size_t(batch.sizes.particleBytes);
    const auto argsOffset = orderOffset + keys;
    const auto eventsOffset = argsOffset + sizeof(result.arguments);
    Buffer staging(context, eventsOffset + hits, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    const auto cmd = context.begin();
    visible(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    copy(cmd, batch.particles, staging, orderOffset);
    copy(cmd, batch.keys, staging, keys, orderOffset);
    copy(cmd, batch.counts, staging, sizeof(result.arguments), argsOffset);
    if (hits)
        copy(cmd, batch.hits, staging, hits, eventsOffset);
    visible(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_HOST_READ_BIT);
    context.submit();
    context.wait();
    staging.read(result.pool.data(), orderOffset);
    staging.read(result.order.data(), keys, orderOffset);
    staging.read(&result.arguments, sizeof(result.arguments), argsOffset);
    if (hits)
        staging.read(result.events.data(), hits, eventsOffset);
    return result;
}
} // namespace engine::gpu::vk
