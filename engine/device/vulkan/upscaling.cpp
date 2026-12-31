// SPDX-License-Identifier: MIT
#include "upscaling.hpp"
#include "../passes/reconstruction.hpp"
#include <algorithm>
#include <array>
#include <bit>

namespace engine::gpu::vk {
namespace {
namespace reconstruction = passes::reconstruction;
namespace graph = upscaling::fsr31;
using R = graph::Resource;
using F = graph::Format;
using P = graph::Pass;
using B = graph::BindingKind;
using Extent = upscaling::Extent;
using Tier = UpscaleFormatTier;
constexpr unsigned passCount = std::size(graph::passes);

Extent sizeOf(VkExtent2D size) {
    return {size.width, size.height};
}
VkFormat imageFormat(F format) {
    switch (format) {
    case F::rgba8Unorm:
        return VK_FORMAT_R8G8B8A8_UNORM;
    case F::rgba16Float:
        return VK_FORMAT_R16G16B16A16_SFLOAT;
    case F::r32Float:
        return VK_FORMAT_R32_SFLOAT;
    case F::r8Unorm:
        return VK_FORMAT_R8_UNORM;
    case F::rg16Float:
        return VK_FORMAT_R16G16_SFLOAT;
    case F::r16Float:
        return VK_FORMAT_R16_SFLOAT;
    default:
        throw std::logic_error("Invalid FSR storage image format");
    }
}
VkDescriptorType typeOf(B kind) {
    if (kind == B::sampled)
        return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    if (kind == B::storageTexture)
        return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
}
bool external(R name) {
    return name == R::color || name == R::motion || name == R::depth || name == R::masks || name == R::result;
}

// Build the layout and count descriptor slots from the same manifest as the
// WebGPU graph. Its groups 1 and 2 are empty.
struct Kernel {
    std::array<SetLayout, 3> groups;
    Layout layout;
    Program pipeline;
};
struct Programs {
    Sampler linear;
    std::array<Kernel, passCount> kernels;
    std::array<uint32_t, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER + 1> counts{};
    Programs(const Context& ctx, const std::filesystem::path& directory, Tier tier) {
        const auto device = ctx.device;
        VkSamplerCreateInfo clamp{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        clamp.addressModeU = clamp.addressModeV = clamp.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        clamp.minFilter = clamp.magFilter = VK_FILTER_LINEAR;
        clamp.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        clamp.maxLod = VK_LOD_CLAMP_NONE;
        linear = Sampler::make(device, "Create FSR linear clamp sampler", vkCreateSampler, &clamp);
        const auto suffix = tier == Tier::narrow ? "-narrow.spv" : "-wide.spv";
        for (const auto& info : graph::passes) {
            auto& kernel = kernels[unsigned(info.pass)];
            std::array<std::vector<Slot>, 3> slots;
            const auto add = [&](unsigned group, unsigned binding, VkDescriptorType type) {
                slots[group].push_back({binding, type, VK_SHADER_STAGE_COMPUTE_BIT});
                counts[type] += 2; // Two parities of the same view.
            };
            add(0, 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
            if (info.linearSampler)
                add(0, 1, VK_DESCRIPTOR_TYPE_SAMPLER);
            if (info.reductionConstants)
                add(0, 2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
            for (auto b : info.bindings)
                add(0, b.number, typeOf(b.kind));
            for (unsigned g = 0; g < 3; ++g)
                kernel.groups[g] = descriptorLayout(device, slots[g]);
            kernel.layout = pipelineLayout(device, {kernel.groups[0], kernel.groups[1], kernel.groups[2]});
            kernel.pipeline = computePipeline(
                ctx, kernel.layout, shader(device, directory / (std::string(info.shaderStem) + suffix)));
        }
    }
    Pool pool(VkDevice device) const {
        const auto count = [&](VkDescriptorType type) { return VkDescriptorPoolSize{type, counts[type]}; };
        return descriptorPool(device, 2 * passCount * 3,
                              {count(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER), count(VK_DESCRIPTOR_TYPE_SAMPLER),
                               count(VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE),
                               count(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
                               count(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)});
    }
};

// All private images are read and written in GENERAL. A compute memory barrier
// publishes each dispatch to the next, including writes through aliased views.
void bindGeneral(VkDevice device, VkDescriptorSet set, const graph::Binding& b, VkImageView view) {
    const VkDescriptorImageInfo image{VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    write.dstSet = set;
    write.dstBinding = b.number;
    write.descriptorCount = 1;
    write.descriptorType = typeOf(b.kind);
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
}
void publish(VkCommandBuffer cmd, VkPipelineStageFlags stage, VkAccessFlags writes) {
    VkMemoryBarrier access{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    access.srcAccessMask = writes;
    access.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, stage, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &access, 0, nullptr, 0,
                         nullptr);
}

struct Resources {
    struct Owned {
        R name;
        unsigned copy;
        Image image;
        Buffer buffer;
    };
    using Groups = std::array<VkDescriptorSet, 3>;
    VkDevice device;
    Extent scene{};
    reconstruction::Schedule schedule;
    uint64_t bytes;
    Buffer constants, reduction;
    Image exposure;
    std::vector<Owned> owned;
    std::array<View, 3> mipViews;
    Pool pool;
    std::array<std::array<Groups, passCount>, 2> sets{};
    VkImage result{};
    reconstruction::Recording recording;

    Resources(Context& context, const Programs& programs, Tier tier, Extent r, Extent d)
        : device(context.device), schedule(r, d),
          bytes(upscaling::memory(r, d, tier, false).internalBytes),
          constants(context, sizeof(graph::Constants), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT),
          reduction(context, sizeof(graph::ReductionConstants), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT),
          pool(programs.pool(device)) {
        const auto spd = schedule.reduction();
        reduction.write(&spd, sizeof(spd));
        constexpr auto sampled = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        owned.reserve(reconstruction::allocations.size());
        exposure = Image(context, {1, 1}, VK_FORMAT_R32_SFLOAT, sampled);
        reconstruction::requestStorage(r, d, tier,
            [&](const auto& info, unsigned copy, const reconstruction::Storage& spec) {
                Owned item{info.resource, copy, {}, {}};
                if (spec.bufferBytes) {
                    item.buffer =
                        Buffer(context, spec.bufferBytes,
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               Buffer::Placement::local);
                } else {
                    item.image = Image(context, {spec.size.width, spec.size.height}, imageFormat(spec.format),
                                       sampled | VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                                       spec.levels);
                    if (spec.levels > 1)
                        makeMips(item.image);
                }
                owned.push_back(std::move(item));
            });
        for (unsigned parity = 0; parity < 2; ++parity) {
            for (const auto& info : graph::passes) {
                const auto index = unsigned(info.pass);
                auto& groups = sets[parity][index];
                for (unsigned g = 0; g < 3; ++g)
                    groups[g] = allocate(device, pool, programs.kernels[index].groups[g]);
                bindBuffer(device, groups[0], 0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, constants);
                if (info.linearSampler)
                    bindSampler(device, groups[0], 1, programs.linear);
                if (info.reductionConstants)
                    bindBuffer(device, groups[0], 2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, reduction);
                for (auto b : info.bindings) {
                    if (external(b.resource))
                        continue;
                    if (b.resource == R::exposure) {
                        bindGeneral(device, groups[0], b, exposure.view);
                        continue;
                    }
                    const auto& item = owned[reconstruction::index(b.resource, parity)];
                    if (item.buffer.buffer)
                        bindBuffer(device, groups[0], b.number, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                   item.buffer);
                    else {
                        VkImageView view = item.image.view;
                        if (reconstruction::singleMip(b.resource))
                            view = mipViews[reconstruction::mip(b.resource)];
                        bindGeneral(device, groups[0], b, view);
                    }
                }
            }
        }
    }
    void makeMips(const Image& image) {
        VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.image = image.image;
        info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        info.format = image.format;
        for (unsigned level = 0; level < mipViews.size(); ++level) {
            info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1};
            mipViews[level] = View::make(device, "Create FSR pyramid mip", vkCreateImageView, &info);
        }
    }
    void bind(const Image& color, const Image& depth, const Image& motion, const Image& masks,
              const Image& target) {
        const auto size = sizeOf(depth.extent);
        const auto valid = [](const Image& image, Extent expected, VkFormat format) {
            return image.image && image.view && image.format == format &&
                   image.sampleCount == VK_SAMPLE_COUNT_1_BIT && sizeOf(image.extent) == expected;
        };
        const auto render = schedule.render;
        if (size.width < render.width || size.height < render.height || !valid(color, render, hdr) ||
            !valid(depth, size, VK_FORMAT_D32_SFLOAT) || !valid(motion, size, hdr) ||
            !valid(masks, size, VK_FORMAT_R8G8_UNORM) || !valid(target, schedule.output, hdr))
            throw std::invalid_argument("Invalid Vulkan FSR input or result image");
        const auto id = [](const Image& image) { return std::bit_cast<std::uint64_t>(image.image); };
        reconstruction::checkBindings(
            {id(color), id(motion), id(depth), id(masks), id(exposure), id(target)},
            owned.size(), [&](unsigned i) {
                const auto& item = owned[i];
                return reconstruction::Object{{item.name, item.copy}, id(item.image),
                                              std::bit_cast<std::uint64_t>(item.buffer.buffer)};
            });
        for (const auto& parity : sets)
            for (const auto& info : graph::passes)
                for (auto b : info.bindings) {
                    if (!external(b.resource))
                        continue;
                    const auto group = parity[unsigned(info.pass)][0];
                    if (b.resource == R::result)
                        bindStorageImage(device, group, b.number, target.view);
                    else {
                        const auto& input = b.resource == R::color    ? color
                                            : b.resource == R::motion ? motion
                                            : b.resource == R::depth  ? depth
                                                                      : masks;
                        bindTexture(device, group, b.number, input.view);
                    }
                }
        scene = size;
        result = target.image;
    }

    void begin(VkCommandBuffer cmd, const reconstruction::Frame& frame) const {
        // Publish camera attachments and any prior history writes. A cut
        // rewrites the previous accumulation, summary and exposure sentinel.
        VkMemoryBarrier access{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        access.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                               VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                               VK_ACCESS_TRANSFER_WRITE_BIT;
        access.dstAccessMask =
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        std::array<VkImageMemoryBarrier, 2 * std::size(graph::resourceInfos) + 2> images;
        unsigned count = 0;
        const auto discard = [&](VkImage image, VkAccessFlags writes) {
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.image = image;
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            b.dstAccessMask = writes;
            images[count++] = b;
        };
        discard(result, VK_ACCESS_SHADER_WRITE_BIT);
        if (!frame.history.valid) {
            discard(exposure.image, VK_ACCESS_TRANSFER_WRITE_BIT);
            for (const auto& item : owned)
                if (item.image.image)
                    discard(item.image.image, VK_ACCESS_TRANSFER_WRITE_BIT);
        }
        constexpr auto stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
        vkCmdPipelineBarrier(cmd,
                             stages | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                 VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                 VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             stages, 0, 1, &access, 0, nullptr, count, images.data());
        const auto clear = [&](VkImage image, unsigned levels, float first) {
            const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
            VkClearColorValue value{};
            value.float32[0] = first;
            vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_GENERAL, &value, 1, &range);
        };
        if (!frame.history.valid)
            clear(exposure.image, 1, 1.f);
        frame.initialize([&](unsigned i, unsigned levels) { clear(owned[i].image.image, levels, 0.f); },
                         [&](unsigned i) {
                             vkCmdUpdateBuffer(cmd, owned[i].buffer.buffer, 0, sizeof(graph::resetFrameInfo),
                                               graph::resetFrameInfo.data());
                             publish(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
                         });
    }

    void encode(VkCommandBuffer cmd, graph::Constants c, const Programs& programs) {
        // Vulkan retries an abandoned list without an explicit discard call.
        recording.discard(recording.pending());
        if (!cmd || !result)
            throw std::logic_error("Bind FSR inputs before recording");
        const auto start = [&](const reconstruction::Frame& frame) {
            constants.write(&frame.constants, sizeof(frame.constants));
            begin(cmd, frame);
        };
        const auto invoke = [&](const reconstruction::Dispatch& step, unsigned previous) {
            const auto& info = step.program();
            const auto index = unsigned(info.pass);
            const auto& kernel = programs.kernels[index];
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, kernel.pipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, kernel.layout, 0, 3,
                                    sets[previous][index].data(), 0, nullptr);
            vkCmdDispatch(cmd, step.groups.width, step.groups.height, 1);
            if (info.pass != P::accumulate)
                publish(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT);
        };
        recording.encode(schedule, scene, c, start, invoke, [&] { storageTransition(cmd, result, false); });
    }
};
} // namespace

struct Fsr31::State {
    Context& context;
    Tier tier;
    Programs programs;
    std::unique_ptr<Resources> resources;
    State(Context& ctx, const std::filesystem::path& directory, Tier formatTier)
        : context(ctx), tier(formatTier), programs(ctx, directory, tier) {}
};

upscaling::Limits Fsr31::limits(const Context& context) noexcept {
    const auto& l = context.properties.limits;
    VkPhysicalDeviceMaintenance3Properties memory{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES};
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    properties.pNext = &memory;
    vkGetPhysicalDeviceProperties2(context.physical, &properties);
    return {
        .sampledTextures = std::min(l.maxPerStageDescriptorSampledImages, l.maxDescriptorSetSampledImages),
        .storageTextures = std::min(l.maxPerStageDescriptorStorageImages, l.maxDescriptorSetStorageImages),
        .storageBuffers = std::min(l.maxPerStageDescriptorStorageBuffers, l.maxDescriptorSetStorageBuffers),
        .uniformBuffers = std::min(l.maxPerStageDescriptorUniformBuffers, l.maxDescriptorSetUniformBuffers),
        .samplers = std::min(l.maxPerStageDescriptorSamplers, l.maxDescriptorSetSamplers),
        .bindGroups = l.maxBoundDescriptorSets,
        .invocations = l.maxComputeWorkGroupInvocations,
        .workgroupSizeX = l.maxComputeWorkGroupSize[0],
        .workgroupStorage = l.maxComputeSharedMemorySize,
        .textureDimension2D = l.maxImageDimension2D,
        .storageBindingBytes = l.maxStorageBufferRange,
        .bufferBytes = memory.maxMemoryAllocationSize};
}

UpscaleFormatTier Fsr31::supported(const Context& context) noexcept {
    const auto supports = [&](VkFormat format, VkFormatFeatureFlags needed) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(context.physical, format, &properties);
        return (properties.optimalTilingFeatures & needed) == needed;
    };
    constexpr auto storage = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                             VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    constexpr auto filtered = VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    constexpr auto blend =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
    if (!supports(hdr, storage | filtered | blend) ||
        !supports(VK_FORMAT_R8G8B8A8_UNORM, storage | filtered) || !supports(VK_FORMAT_R32_SFLOAT, storage) ||
        !supports(VK_FORMAT_R8G8_UNORM, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | filtered | blend) ||
        !supports(VK_FORMAT_D32_SFLOAT,
                  VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT))
        return Tier::none;
    if (context.features.shaderStorageImageExtendedFormats &&
        supports(VK_FORMAT_R8_UNORM, storage | filtered) &&
        supports(VK_FORMAT_R16_SFLOAT, storage | filtered) &&
        supports(VK_FORMAT_R16G16_SFLOAT, storage | filtered))
        return Tier::narrow;
    return Tier::wide;
}

Fsr31::Fsr31(Context& context, const std::filesystem::path& directory, Tier tier) {
    const auto best = supported(context);
    if (best == Tier::none || (tier != Tier::wide && tier != best) ||
        upscaling::portableLimit({64, 64}, {64, 64}, tier, limits(context)))
        throw std::runtime_error("Vulkan FSR 3.1 format tier or compute limits unavailable");
    state = std::make_unique<State>(context, directory, tier);
}
Fsr31::~Fsr31() = default;
void Fsr31::prepare(VkExtent2D render, VkExtent2D display) {
    const auto r = sizeOf(render), d = sizeOf(display);
    auto& resources = state->resources;
    if (resources && resources->schedule.render == r && resources->schedule.output == d)
        return;
    if (!upscaling::fsrSize(r, d))
        throw std::invalid_argument("Invalid Vulkan FSR 3.1 extents");
    if (const auto failed = upscaling::portableLimit(r, d, state->tier, limits(state->context)))
        throw std::runtime_error(upscaling::limitDetail(*failed, r, d));
    resources = std::make_unique<Resources>(state->context, state->programs, state->tier, r, d);
}
void Fsr31::bindInputs(const Image& color, const Image& depth, const Image& motion, const Image& masks,
                       const Image& result) {
    if (!state->resources)
        throw std::logic_error("Prepare Vulkan FSR before binding inputs");
    state->resources->bind(color, depth, motion, masks, result);
}
void Fsr31::encode(VkCommandBuffer cmd, graph::Constants constants) {
    if (!state->resources)
        throw std::logic_error("Prepare Vulkan FSR before recording");
    state->resources->encode(cmd, constants, state->programs);
}
void Fsr31::submitted() noexcept {
    if (state->resources) {
        auto& recording = state->resources->recording;
        recording.submitted(recording.pending());
    }
}
void Fsr31::reset() noexcept {
    if (state->resources) {
        auto& recording = state->resources->recording;
        recording.discard(recording.pending());
        recording.reset();
    }
}
uint64_t Fsr31::bytes() const noexcept {
    return state->resources ? state->resources->bytes : 0;
}
} // namespace engine::gpu::vk

// Native staging retains this object with the same symbol on both platforms.
extern "C" const int raysynapse_upscaling = 1;
