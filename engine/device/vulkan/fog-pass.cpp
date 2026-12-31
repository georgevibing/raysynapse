// SPDX-License-Identifier: MIT
#include "fog-pass.hpp"
#include "pages.hpp"
#include "weather-pass.hpp"
#include "../passes/weather.hpp"
#include "../passes/fog.hpp"
#include "../passes/view-plan.hpp"

namespace engine::gpu::vk {
namespace {
constexpr auto texture = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto uniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr auto filter = VK_DESCRIPTOR_TYPE_SAMPLER;
constexpr auto compute = VK_SHADER_STAGE_COMPUTE_BIT;
constexpr auto stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;

void publish(VkCommandBuffer cmd, VkPipelineStageFlags next = stage) {
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    memory.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, stage, next, 0, 1, &memory, 0, nullptr, 0, nullptr);
}
} // namespace

FogPass::FogPass(Context& ctx, const Config& config, const Quality& quality, VkRenderPass pass,
                 VkPipelineLayout scene, std::span<const Buffer, Context::maxFlights> frames,
                 const Image& normals, const Pages* pages)
    : tile(quality.fogTile), slices(quality.fogSlices), limit(ctx.properties.limits.maxStorageBufferRange) {
    for (auto& c : constants)
        c = Buffer(ctx, sizeof(detail::FogFrame),
                   VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    const auto d = ctx.device;
    pool = descriptorPool(d, 3 * flights,
                          {{uniform, 4 * flights},
                           {texture, 2 * flights},
                           {filter, 2 * flights},
                           {storage, 9 * flights}});
    const auto load = [&](const char* name) {
        const auto prefix = std::string_view(name) == "fog-sky-vs.spv" ? ""
                            : quality.weather                          ? "weather-"
                            : quality.openSky                          ? "sky-"
                                                                       : "";
        return shader(d, config.shaderDirectory / (std::string(prefix) + name));
    };
    const auto make = [&](Kernel& kernel, const char* name, std::span<const Slot> slots) {
        kernel.bindings = descriptorLayout(d, slots);
        kernel.layout = pipelineLayout(d, {kernel.bindings});
        kernel.program = computePipeline(ctx, kernel.layout, load(name));
        for (unsigned k = 0; k < flights; ++k) {
            kernel.sets[k] = allocate(d, pool, kernel.bindings);
            bindBuffer(d, kernel.sets[k], 13, uniform, constants[k]);
        }
    };
    std::vector<Slot> slots{{0, uniform, compute},  {3, texture, compute},  {5, storage, compute},
                            {13, uniform, compute}, {15, storage, compute}, {19, storage, compute}};
    if (pages) {
        slots.reserve(10);
        slots.insert(
            slots.end(),
            {{7, storage, compute}, {8, texture, compute}, {9, filter, compute}, {10, filter, compute}});
    }
    make(inject, pages ? "fog-pages-inject.spv" : "fog-inject.spv", slots);
    for (unsigned k = 0; k < flights; ++k) {
        bindBuffer(d, inject.sets[k], 0, uniform, frames[k]);
        bindTexture(d, inject.sets[k], 3, normals.view);
        if (pages)
            pages->bind(inject.sets[k], k);
    }
    const Slot blend[]{
        {13, uniform, compute}, {14, storage, compute}, {16, storage, compute}, {17, storage, compute}};
    make(temporal, "fog-temporal.spv", blend);
    const Slot sum[]{{13, uniform, compute}, {18, storage, compute}, {19, storage, compute}};
    make(integrate, "fog-integrate.spv", sum);

    const bool split = !ctx.features.independentBlend;
    sky = graphics(ctx, {.pass = pass,
                       .layout = scene,
                       .vs = load("fog-sky-vs.spv"),
                       .ps = load("fog-sky-ps.spv"),
                       .mesh = false,
                       .twoSided = true,
                       .depthWrite = false,
                       .blended = true,
                       .premultiplied = true,
                       .dual = !split,
                       .samples = quality.sceneSamples == 4 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT,
                       .compare = VK_COMPARE_OP_EQUAL,
                       .subpass = split ? 1u : 0u});
}

void FogPass::replacePages(const Pages& pages) {
    for (unsigned k = 0; k < flights; ++k)
        pages.bind(inject.sets[k], k);
}

void FogPass::validate(VkExtent2D extent) const {
    const auto grid = detail::fogGrid(extent.width, extent.height, tile, slices);
    constexpr VkDeviceSize header = detail::fogHeaderWords * sizeof(uint32_t);
    if (limit < header || uint64_t(grid.x) * grid.y > (limit - header) / (8ull * grid.z))
        throw std::invalid_argument(
            "Vulkan fog exceeds maxStorageBufferRange. Increase fogTile or reduce fogSlices.");
}

bool FogPass::Camera::prepare(FogPass& pass, Context& ctx, const render::Perspective& camera, VkExtent2D extent,
                              const passes::view::Air& air, const Fog& fog, bool cut, float gain, const Buffer& lights,
                              VkDescriptorSet scene, const Buffer& empty, const WeatherPass* weather, unsigned flight) {
    const auto d = ctx.device;
    activeSlot = flight;
    shares = weather ? weather->shares() : nullptr;
    if (!air.camera.fogged) {
        bindBuffer(d, scene, 12, storage, weather ? weather->volume() : empty);
        pending.valid = false;
        return false;
    }
    const glm::uvec2 size{extent.width, extent.height};
    auto plan = passes::fog::prepare(fog, camera,
        {memory, grid, frames, write, scatter[0].buffer != VK_NULL_HANDLE, stored},
        {size, pass.tile, pass.slices, gain, cut, air.camera.ambient, air.table.bits});
    const auto bytes = plan.bytes;
    const auto reserve = [&](VkDeviceSize length) {
        return Buffer(ctx, length, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, Buffer::Placement::local);
    };
    const auto volumeBytes = detail::airTable(bytes, {}).bytes;
    if (pass.raw.size < bytes || (!weather && pass.integrated.size < volumeBytes))
        ctx.wait();
    if (pass.raw.size < bytes)
        pass.raw = reserve(bytes);
    if (!weather && pass.integrated.size < volumeBytes)
        pass.integrated = reserve(volumeBytes);
    if (plan.release) {
        scatter = {};
        stored = false;
    }
    grid = plan.grid;
    if (plan.reserve)
        scatter = {reserve(bytes), reserve(bytes)};
    pending = {true, size, plan.basis, fog, gain};
    pendingFrames = plan.frames;
    auto& values = plan.constants;
    if (air.camera.work.misty)
        values.weather = air.camera.work.medium.air;
    pass.constants[flight].write(&values, sizeof(values));
    bindBuffer(d, pass.inject.sets[flight], 5, storage, lights);
    bindBuffer(d, pass.inject.sets[flight], 15, storage, pass.raw);
    if (scatter[0].buffer) {
        bindBuffer(d, pass.temporal.sets[flight], 14, storage, scatter[plan.previous]);
        bindBuffer(d, pass.temporal.sets[flight], 16, storage, pass.raw);
        bindBuffer(d, pass.temporal.sets[flight], 17, storage, scatter[plan.write]);
    }
    bindBuffer(d, pass.integrate.sets[flight], 18, storage, plan.keeping ? scatter[plan.write] : pass.raw);
    const auto& volume = weather ? weather->volume() : pass.integrated;
    // The weather injection variant also reads the air header at 19.
    bindBuffer(d, pass.inject.sets[flight], 19, storage, volume);
    bindBuffer(d, pass.integrate.sets[flight], 19, storage, volume);
    bindBuffer(d, scene, 12, storage, volume);
    return true;
}

void FogPass::Camera::encode(const FogPass& pass, VkCommandBuffer cmd) const {
    const auto run = [&](const Kernel& kernel, glm::uvec3 n) {
        dispatch(cmd, kernel.layout, kernel.program, kernel.sets[activeSlot], n.x, n.y, n.z);
    };
    // Order shared raw/integrated storage writes after any prior flight's shader reads.
    VkMemoryBarrier prior{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    prior.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    prior.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, stage | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, stage, 0, 1, &prior, 0, nullptr,
                         0, nullptr);
    if (shares)
        AirVolume::ambient(cmd, *shares, pass.constants[activeSlot],
                           {AirVolume::fog, offsetof(detail::FogFrame, ambient), 12}, stage);
    passes::fog::encode(grid, scatter[0].buffer != VK_NULL_HANDLE,
                        [&](glm::uvec3 n) { run(pass.inject, n); publish(cmd); },
                        [&](glm::uvec3 n) { run(pass.temporal, n); publish(cmd); },
                        [&](glm::uvec3 n) { run(pass.integrate, n); });
    publish(cmd, stage | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
}

void FogPass::Camera::submitted() noexcept {
    memory = pending;
    if (!memory.valid)
        return;
    frames = pendingFrames + 1;
    stored = scatter[0].buffer != VK_NULL_HANDLE;
    if (stored)
        write = 1 - write;
}

void FogPass::background(VkCommandBuffer cmd, bool reversed) const {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sky);
    vkCmdDraw(cmd, 3, 1, reversed ? 3 : 0, 0);
}
} // namespace engine::gpu::vk
