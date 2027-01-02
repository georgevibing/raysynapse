// SPDX-License-Identifier: MIT
#include "upscale-part.hpp"
#include <algorithm>

namespace raysynapse::gpu::vk {
// Keep the scene, motion and depth of the opaque pass, and the mask that the frame has cleared. Later steps sample all four.
Pass maskPass(Context& ctx) {
    constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const auto attachment = [](VkFormat format) {
        return VkAttachmentDescription{0,
                                       format,
                                       VK_SAMPLE_COUNT_1_BIT,
                                       VK_ATTACHMENT_LOAD_OP_LOAD,
                                       VK_ATTACHMENT_STORE_OP_STORE,
                                       VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                       VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                       sampled,
                                       sampled};
    };
    // TransportPasses::prepareUpscale only creates this pass for a sampled D32 camera.
    const VkAttachmentDescription attachments[]{attachment(hdr), attachment(hdr), attachment(VK_FORMAT_R8G8_UNORM), attachment(VK_FORMAT_D32_SFLOAT)};
    const VkAttachmentReference colors[]{{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
                                         {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
                                         {2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    const VkAttachmentReference depth{3, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 3;
    subpass.pColorAttachments = colors;
    subpass.pDepthStencilAttachment = &depth;
    constexpr auto raster = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    constexpr auto shaders = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    constexpr auto writes =
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    constexpr auto reads = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    const VkSubpassDependency dependencies[]{
        {VK_SUBPASS_EXTERNAL, 0, raster | shaders, raster, writes | VK_ACCESS_SHADER_READ_BIT,
         reads | writes},
        {0, VK_SUBPASS_EXTERNAL, raster, shaders, writes, VK_ACCESS_SHADER_READ_BIT}};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 4;
    info.pAttachments = attachments;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 2;
    info.pDependencies = dependencies;
    return Pass::make(ctx.device, "Create Vulkan upscaling mask pass", vkCreateRenderPass, &info);
}

upscaling::Limits upscaleLimits(const Context& context) noexcept {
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

UpscaleFormatTier upscaleTier(const Context& context) noexcept {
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
        return UpscaleFormatTier::none;
    if (context.features.shaderStorageImageExtendedFormats &&
        supports(VK_FORMAT_R8_UNORM, storage | filtered) &&
        supports(VK_FORMAT_R16_SFLOAT, storage | filtered) &&
        supports(VK_FORMAT_R16G16_SFLOAT, storage | filtered))
        return UpscaleFormatTier::narrow;
    return UpscaleFormatTier::wide;
}
} // namespace raysynapse::gpu::vk

// Native staging retains this object with the same symbol on both platforms.
extern "C" const int raysynapse_upscaling = 1;
