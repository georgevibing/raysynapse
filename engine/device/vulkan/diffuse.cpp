// SPDX-License-Identifier: MIT
#include "diffuse.hpp"
#include "../passes/lighting.hpp"
#include "../transport.hpp"
#include <bit>

namespace engine::gpu::vk {
namespace li = passes::lighting;
namespace {
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
constexpr auto shaders = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
constexpr auto shaderAccess = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;

void barrier(VkCommandBuffer cmd, VkPipelineStageFlags src, VkAccessFlags writes, VkPipelineStageFlags dst,
             VkAccessFlags access) {
    const VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, writes, access};
    vkCmdPipelineBarrier(cmd, src, dst, 0, 1, &memory, 0, nullptr, 0, nullptr);
}
} // namespace

DiffusePass::DiffusePass(Context& ctx, const Config& config,
                         std::span<const Buffer, Context::maxFlights> constants, std::string_view airPrefix) {
    const auto d = ctx.device;
    const Slot slots[]{{0, uniform, compute}, {1, storage, compute}, {2, storage, compute}};
    bindings = descriptorLayout(d, std::span(slots).first(airPrefix.empty() ? 2 : 3));
    if (!airPrefix.empty()) {
        constexpr std::array<uint32_t, 16> empty{};
        clearSky = Buffer(ctx, sizeof(empty), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        clearSky.write(empty.data(), sizeof(empty));
    }
    layout = pipelineLayout(d, {bindings});
    static_assert(std::tuple_size_v<decltype(kernels)> == li::count);
    for (unsigned i = 0; i < li::count; ++i) {
        const auto& program = li::programs[i];
        const auto prefix = program.clouds ? airPrefix : std::string_view{};
        const auto path = config.shaderDirectory / (std::string(prefix) + program.name + ".spv");
        kernels[i] = computePipeline(ctx, layout, shader(d, path));
    }
    constexpr unsigned flights = Context::maxFlights;
    pool = descriptorPool(d, flights, {{uniform, flights}, {storage, 2 * flights}});
    for (unsigned k = 0; k < flights; ++k) {
        sets[k] = allocate(d, pool, bindings);
        bindBuffer(d, sets[k], 0, uniform, constants[k]);
    }
}

namespace {
std::shared_ptr<Buffer> lightList(Context& ctx, VkDeviceSize bytes) {
    constexpr auto usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                           VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    return std::make_shared<Buffer>(ctx, bytes, usage, Buffer::Placement::local);
}
} // namespace

void DiffusePass::reserve(Context& ctx, VkDeviceSize bytes) {
    if ((!live || live->size < bytes) && (!longer || longer->size < bytes))
        longer = lightList(ctx, bytes);
}

const Buffer& DiffusePass::prepare(Context& ctx, const DiffuseWork& work, std::span<const uint32_t> words,
                                   VkDeviceSize required, VkDescriptorSet scene, const Buffer* cloudShadow,
                                   const Buffer* skyShares, float skyScale, unsigned flight) {
    constexpr std::array<uint32_t, 4> none{};
    if (words.empty())
        words = none;
    const auto& limits = ctx.properties.limits;
    const li::Upload plan(words, work.offset, work.trees, work.grid, work.scratch, work.triangles, work.destination);
    plan.checkPatches(work.flagsWord, work.distantWord, work.scaleWord);
    required = (std::max)(required, VkDeviceSize(plan.prefixBytes()));
    detail::requireBuffer(required, limits.maxStorageBufferRange, "Vulkan lights and diffuse grid");
    activeSlot = flight;
    retained[flight].reset();
    // Keep the previous allocation alive until a successful submission and
    // its fence. Drain any in-flight readers before growing the shared buffer.
    next = live;
    if (!live || live->size < required) {
        ctx.wait();
        retained = {};
        next = longer && longer->size >= required ? std::move(longer) : lightList(ctx, required);
        longer.reset();
    }
    auto& upload = uploads[flight];
    const auto bytes = plan.bytes();
    if (bytes > upload.size)
        upload = Buffer(ctx, std::bit_ceil(bytes), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    regions = 0;
    plan.record(next->size, [&](auto data, size_t cursor, rhi::ByteRange output) {
        upload.write(data.data(), data.size_bytes(), cursor);
        copies[regions++] = {cursor, output.offset, output.size};
    });
    shares = nullptr;
    if (work.offset) {
        // The CPU words stay contiguous in staging, even though the GPU
        // header follows the persistent probe trees. Keep the CPU copy dry.
        if (cloudShadow && clearSky.buffer) {
            const uint32_t flags = words[work.flagsWord] | work.cloudMask;
            upload.write(&flags, sizeof(flags), sizeof(flags) * work.flagsWord);
        }
        if (skyShares && work.distantWord) {
            if (skyShares->size < 64)
                throw std::invalid_argument("Invalid Vulkan probe sky offset");
            distant = plan.gridAddress(work.distantWord, 16);
            upload.write(&skyScale, sizeof(skyScale), sizeof(skyScale) * work.scaleWord);
            shares = skyShares;
        }
    }
    const auto set = sets[flight];
    if (clearSky.buffer)
        bindBuffer(ctx.device, set, 2, storage, cloudShadow ? *cloudShadow : clearSky);
    bindBuffer(ctx.device, set, 1, storage, *next);
    bindBuffer(ctx.device, scene, 5, storage, *next);
    return *next;
}

void DiffusePass::uploadLights(VkCommandBuffer cmd) const {
    if (live)
        barrier(cmd, shaders | transfer, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                shaders | transfer,
                shaderAccess | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
    if (next != live) {
        const auto kept = live ? live->size : 0;
        if (kept) {
            const VkBufferCopy prefix{0, 0, kept};
            vkCmdCopyBuffer(cmd, live->buffer, next->buffer, 1, &prefix);
        }
        // Never let an uninitialised probe key claim a hit on the first frame.
        vkCmdFillBuffer(cmd, next->buffer, kept, next->size - kept, 0);
        barrier(cmd, transfer, VK_ACCESS_TRANSFER_WRITE_BIT, transfer, VK_ACCESS_TRANSFER_WRITE_BIT);
    }
    vkCmdCopyBuffer(cmd, uploads[activeSlot].buffer, next->buffer, regions, copies.data());
    if (shares) {
        barrier(cmd, transfer, VK_ACCESS_TRANSFER_WRITE_BIT, transfer, VK_ACCESS_TRANSFER_WRITE_BIT);
        const VkBufferCopy ambient{0, distant, 64};
        vkCmdCopyBuffer(cmd, shares->buffer, next->buffer, 1, &ambient);
    }
    barrier(cmd, transfer, VK_ACCESS_TRANSFER_WRITE_BIT, shaders, shaderAccess);
}

void DiffusePass::encode(VkCommandBuffer cmd, const DiffuseWork& work) const {
    const li::Bounce bounce(work.cells, work.rounds, work.wide);
    bounce.record(kernels, !work.offset || work.reuse, [&](const Program& program, unsigned groups, bool) {
        dispatch(cmd, layout, program, sets[activeSlot], groups, 1);
        barrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, shaders, shaderAccess);
    });
}
} // namespace engine::gpu::vk
