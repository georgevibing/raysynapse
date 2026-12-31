// SPDX-License-Identifier: MIT
#include "graphics.hpp"
#include <fstream>

namespace engine::gpu::vk {
Module shader(VkDevice device, const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    const auto bytes = static_cast<std::streamoff>(in.tellg());
    if (bytes < 20 || bytes > 64 * 1024 * 1024 || bytes % 4)
        throw std::runtime_error("Missing or invalid Vulkan shader " + file.string() +
                                 ". Stage the matching .spv files.");
    std::vector<uint32_t> words(static_cast<size_t>(bytes / 4));
    if (!in.seekg(0).read(reinterpret_cast<char*>(words.data()), bytes) || words.front() != 0x07230203)
        throw std::runtime_error("Could not read SPIR-V from " + file.string());
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = size_t(bytes);
    info.pCode = words.data();
    return Module::make(device, file.string().c_str(), vkCreateShaderModule, &info);
}

Sampler sampler(VkDevice d, VkSamplerAddressMode address, float anisotropy) {
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.addressModeU = info.addressModeV = info.addressModeW = address;
    info.minFilter = info.magFilter = VK_FILTER_LINEAR;
    info.anisotropyEnable = anisotropy > 1.f;
    info.maxAnisotropy = anisotropy;
    info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    info.maxLod = VK_LOD_CLAMP_NONE;
    return Sampler::make(d, "Create texture sampler", vkCreateSampler, &info);
}
SetLayout descriptorLayout(VkDevice d, std::span<const Slot> slots) {
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (auto slot : slots)
        bindings.push_back({slot.binding, slot.type, 1, slot.stages, nullptr});
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(bindings.size());
    info.pBindings = bindings.data();
    return SetLayout::make(d, "Create Vulkan descriptor layout", vkCreateDescriptorSetLayout, &info);
}
Layout pipelineLayout(VkDevice d, std::initializer_list<VkDescriptorSetLayout> sets) {
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.setLayoutCount = uint32_t(sets.size());
    info.pSetLayouts = sets.begin();
    return Layout::make(d, "Create Vulkan pipeline layout", vkCreatePipelineLayout, &info);
}
Pool descriptorPool(VkDevice d, uint32_t sets, std::span<const VkDescriptorPoolSize> sizes) {
    VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    info.maxSets = sets;
    info.poolSizeCount = uint32_t(sizes.size());
    info.pPoolSizes = sizes.data();
    return Pool::make(d, "Create Vulkan descriptor pool", vkCreateDescriptorPool, &info);
}
VkDescriptorSet allocate(VkDevice d, VkDescriptorPool pool, VkDescriptorSetLayout layout) {
    VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    info.descriptorPool = pool;
    info.descriptorSetCount = 1;
    info.pSetLayouts = &layout;
    VkDescriptorSet set{};
    check(vkAllocateDescriptorSets(d, &info, &set), "Allocate Vulkan descriptor set");
    return set;
}
static void write(VkDevice d, VkDescriptorSet set, uint32_t binding, VkDescriptorType type,
                  const VkDescriptorBufferInfo* buffer, const VkDescriptorImageInfo* image) {
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.dstBinding = binding;
    w.descriptorCount = 1;
    w.descriptorType = type;
    w.pBufferInfo = buffer;
    w.pImageInfo = image;
    vkUpdateDescriptorSets(d, 1, &w, 0, nullptr);
}
void bindBuffer(VkDevice d, VkDescriptorSet set, uint32_t binding, VkDescriptorType type,
                const Buffer& buffer, VkDeviceSize offset, VkDeviceSize bytes) {
    if (offset >= buffer.size || !bytes || (bytes != VK_WHOLE_SIZE && bytes > buffer.size - offset))
        throw std::invalid_argument("Invalid Vulkan descriptor buffer range");
    const VkDescriptorBufferInfo info{buffer.buffer, offset,
                                      bytes == VK_WHOLE_SIZE ? buffer.size - offset : bytes};
    write(d, set, binding, type, &info, nullptr);
}
void bindBuffer(VkDevice d, VkDescriptorSet set, uint32_t binding, const VkDescriptorBufferInfo& range, VkDescriptorType type) {
    write(d, set, binding, type, &range, nullptr);
}
void bindTexture(VkDevice d, VkDescriptorSet set, uint32_t binding, VkImageView view, VkImageLayout layout) {
    const VkDescriptorImageInfo info{VK_NULL_HANDLE, view, layout};
    write(d, set, binding, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, nullptr, &info);
}
void bindStorageImage(VkDevice d, VkDescriptorSet set, uint32_t binding, VkImageView view) {
    const VkDescriptorImageInfo info{VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL};
    write(d, set, binding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, nullptr, &info);
}
void bindSampler(VkDevice d, VkDescriptorSet set, uint32_t binding, VkSampler sampler) {
    const VkDescriptorImageInfo info{sampler};
    write(d, set, binding, VK_DESCRIPTOR_TYPE_SAMPLER, nullptr, &info);
}

Program computePipeline(const Context& context, VkPipelineLayout layout, VkShaderModule module) {
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  nullptr,
                  0,
                  VK_SHADER_STAGE_COMPUTE_BIT,
                  module,
                  "main"};
    info.layout = layout;
    return Program::make(context.device, "Create Vulkan compute pipeline", vkCreateComputePipelines,
                         context.pipelineCache(), 1u, &info);
}
void dispatch(VkCommandBuffer cmd, VkPipelineLayout layout, VkPipeline pipeline, VkDescriptorSet set,
              uint32_t x, uint32_t y, uint32_t z) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
    vkCmdDispatch(cmd, x, y, z);
}

void storageTransition(VkCommandBuffer cmd, VkImage image, bool writing) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = image;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.oldLayout = writing ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL;
    barrier.newLayout = writing ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = writing ? 0 : VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = writing ? VK_ACCESS_SHADER_WRITE_BIT : VK_ACCESS_SHADER_READ_BIT;
    const auto stage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    vkCmdPipelineBarrier(cmd, writing ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : stage,
                         writing ? stage : stage | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &barrier);
}

Program graphics(const Context& context, const Graphics& g) {
    // Both scene stages specialize the footprint of small blended emitters.
    // The camera fragment program also selects its light path in constants.slang.
    constexpr VkSpecializationMapEntry entries[] = {{12, 0, sizeof(VkBool32)},
                                                    {14, sizeof(VkBool32), sizeof(uint32_t)}};
    const uint32_t values[] = {VK_TRUE, g.cameraParts};
    const VkSpecializationInfo emitter{1, entries, sizeof(values[0]), values};
    constexpr VkSpecializationMapEntry layerEntry{15, 0, sizeof(VkBool32)};
    const VkSpecializationInfo layer{1, &layerEntry, sizeof(values[0]), values};
    const VkSpecializationInfo camera{g.emitter ? 2u : 1u, entries + (g.emitter ? 0 : 1), sizeof(values),
                                      values};
    const VkPipelineShaderStageCreateInfo shaders[] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, g.vs,
         "main", g.clusterLayer ? &layer : g.emitter ? &emitter : nullptr},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, g.ps,
         "main",
         g.cameraParts ? &camera
         : g.emitter   ? &emitter
                       : nullptr}};
    using render::BakedLight;
    using render::ThinFeature;
    using render::Vertex;
    VkVertexInputBindingDescription binding[5] = {{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX},
                                                  {1, sizeof(uint32_t), VK_VERTEX_INPUT_RATE_INSTANCE},
                                                  {2, sizeof(BakedLight), VK_VERTEX_INPUT_RATE_VERTEX}};
    VkVertexInputAttributeDescription attributes[11] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
        {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)},
        {3, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, tangent)},
        {4, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(Vertex, color)},
        // Slang emits the object input of vsScene at location 5 in SPIR-V.
        {5, 1, VK_FORMAT_R32_UINT, 0},
        {6, 2, VK_FORMAT_R32_UINT, offsetof(BakedLight, bounce)},
        {7, 2, VK_FORMAT_R8G8B8A8_UNORM, offsetof(BakedLight, lamps)},
        {8, 2, VK_FORMAT_R32_SFLOAT, offsetof(BakedLight, sky)}};
    VkPipelineVertexInputStateCreateInfo vertices{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    if (g.mesh) {
        vertices.vertexBindingDescriptionCount = g.bakedLight ? 3 : g.numbered ? 2 : 1;
        vertices.pVertexBindingDescriptions = binding;
        vertices.vertexAttributeDescriptionCount = g.bakedLight ? 9 : g.numbered ? 6 : 5;
        vertices.pVertexAttributeDescriptions = attributes;
        if (g.bakedLight && context.splitLamps) {
            binding[2].stride = 8;
            binding[3] = {3, 0, VK_VERTEX_INPUT_RATE_VERTEX};
            ++vertices.vertexBindingDescriptionCount;
            attributes[7].binding = 3;
            attributes[7].offset = 0;
            attributes[8].offset = 4;
        }
        if (g.thin) {
            // In SPIR-V the width axes follow the object number, ahead
            // of any baked light. Keep the existing buffer slots stable.
            if (g.bakedLight)
                for (uint32_t i = 6; i < 9; ++i)
                    attributes[i].location += 2;
            const auto slot = vertices.vertexBindingDescriptionCount++;
            binding[slot] = {slot, sizeof(ThinFeature), VK_VERTEX_INPUT_RATE_VERTEX};
            attributes[vertices.vertexAttributeDescriptionCount++] = {6, slot, VK_FORMAT_R32G32B32A32_SFLOAT,
                                                                      offsetof(ThinFeature, across)};
            attributes[vertices.vertexAttributeDescriptionCount++] = {7, slot, VK_FORMAT_R32G32B32A32_SFLOAT,
                                                                      offsetof(ThinFeature, secondary)};
        }
    }
    VkPipelineInputAssemblyStateCreateInfo assembly{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = g.strip ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = g.twoSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1;
    VkPipelineDepthStencilStateCreateInfo z{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    z.depthTestEnable = g.depth;
    z.depthWriteEnable = g.depth && g.depthWrite && !g.blended;
    z.depthCompareOp = g.compare;
    if (g.markStencil) {
        z.stencilTestEnable = VK_TRUE;
        z.front = z.back = {VK_STENCIL_OP_KEEP,
                            VK_STENCIL_OP_REPLACE,
                            VK_STENCIL_OP_KEEP,
                            VK_COMPARE_OP_ALWAYS,
                            0xff,
                            0xff,
                            0};
    }
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples = g.samples;
    samples.pSampleMask = &g.mask;
    samples.sampleShadingEnable = g.perSample;
    samples.minSampleShading = g.perSample ? 1.f : 0.f;
    VkPipelineViewportStateCreateInfo view{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    view.viewportCount = view.scissorCount = 1;
    VkPipelineColorBlendAttachmentState color{};
    color.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                           VK_COLOR_COMPONENT_A_BIT;
    if (g.preserveAlpha)
        color.colorWriteMask &= ~VK_COLOR_COMPONENT_A_BIT;
    color.blendEnable = g.blended;
    color.srcColorBlendFactor = g.premultiplied ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA;
    color.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    color.dstColorBlendFactor = color.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    if (g.countLayers) {
        // The inspection shader emits one red vote and a zero motion vector.
        // Both targets can use the same blend even without independentBlend.
        color.blendEnable = VK_TRUE;
        color.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
        color.srcColorBlendFactor = color.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
    }
    std::array colors{color, color, color, color};
    if (g.thin) {
        // The silhouette blends radiance but owns depth and motion.
        // The second single-sample coverage band accumulates in motion W.
        colors[0].blendEnable = VK_TRUE;
        if (g.splitCoverage) {
            colors[1].blendEnable = VK_TRUE;
            colors[1].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            colors[1].dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
        }
    } else if (g.additive || g.cloud) {
        // Stars and bolts add light. The cloud alpha is transmittance.
        colors[0].blendEnable = VK_TRUE;
        colors[0].srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        colors[0].dstColorBlendFactor = g.additive ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA;
        colors[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        colors[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        if (!g.cloudMotion)
            colors[1].colorWriteMask = 0;
    } else if (g.volumeMarch) {
        // The first alpha is transmittance. Add the projected heat
        // displacement of every layer in the second attachment.
        colors[0].dstColorBlendFactor = colors[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        colors[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        colors[1].dstColorBlendFactor = colors[1].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    } else if (g.invalidateMotion) {
        auto& motion = colors[g.dual ? 1 : 0];
        motion.srcColorBlendFactor = motion.dstColorBlendFactor = motion.srcAlphaBlendFactor =
            VK_BLEND_FACTOR_ZERO;
        motion.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    } else if (g.dual && g.blended)
        colors[1].colorWriteMask = 0;
    const bool coverage = g.upscale && g.blended;
    if (coverage || g.maskMaximum) {
        auto& mask = colors[coverage ? 2 : 0];
        mask.blendEnable = VK_TRUE;
        if (coverage)
            mask.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT;
        mask.srcColorBlendFactor = mask.dstColorBlendFactor = mask.srcAlphaBlendFactor = mask.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        mask.colorBlendOp = mask.alphaBlendOp = VK_BLEND_OP_MAX;
    }
    if (g.resolveOnly)
        colors[1].colorWriteMask = 0;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount = g.depthOnly ? 0 : g.scatterSurface ? 4 : coverage ? 3 : g.dual ? 2 : 1;
    blend.pAttachments = colors.data();
    VkDynamicState states[5] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    uint32_t stateCount = 2;
    if (g.markStencil)
        states[stateCount++] = VK_DYNAMIC_STATE_STENCIL_REFERENCE;
#ifdef VK_EXT_extended_dynamic_state
    if (g.dynamicDepthWrite)
        states[stateCount++] = VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE_EXT;
    // Keep the stride live across shadow, fullscreen and camera pipeline binds.
    if (context.splitLamps)
        states[stateCount++] = VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE_EXT;
#endif
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = stateCount;
    dynamic.pDynamicStates = states;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.stageCount = g.depthOnly && !g.ps ? 1u : 2u;
    info.pStages = shaders;
    info.pVertexInputState = &vertices;
    info.pInputAssemblyState = &assembly;
    info.pRasterizationState = &raster;
    info.pDepthStencilState = &z;
    info.pMultisampleState = &samples;
    info.pViewportState = &view;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = g.layout;
    info.renderPass = g.pass;
    info.subpass = g.subpass;
    return Program::make(context.device, "Create graphics pipeline", vkCreateGraphicsPipelines,
                         context.pipelineCache(), 1u, &info);
}

DepthSupport depthSupport(const Context& context, VkFormat format, VkImageUsageFlags usage) {
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(context.physical, format, &properties);
    VkImageFormatProperties image{};
    const auto status = vkGetPhysicalDeviceImageFormatProperties(
        context.physical, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, 0, &image);
    if (status == VK_ERROR_FORMAT_NOT_SUPPORTED)
        return {};
    check(status, "Query Vulkan depth image support");
    return {properties.optimalTilingFeatures, image.sampleCounts};
}
VkFormat depthFormat(const Context& context, DepthProfile request) {
    const auto selected = chooseDepth(request, [&](VkFormat format, VkImageUsageFlags usage) {
        return depthSupport(context, format, usage);
    });
    if (selected == VK_FORMAT_UNDEFINED) {
        std::string message = request.requireD32 ? "Vulkan D32 depth" : "Vulkan depth";
        message += " unavailable at " + std::to_string(request.samples) + "x";
        if (request.usage & VK_IMAGE_USAGE_SAMPLED_BIT)
            message += " with sampling";
        if (request.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
            message += " and shadow page copies";
        throw std::invalid_argument(message);
    }
    return selected;
}
Pass overlayPass(VkDevice d, VkFormat format, VkImageLayout layout, VkSampleCountFlagBits samples, bool clears) {
    const VkAttachmentDescription color{0,
                                        format,
                                        samples,
                                        clears ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD,
                                        VK_ATTACHMENT_STORE_OP_STORE,
                                        VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                        VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                        clears ? VK_IMAGE_LAYOUT_UNDEFINED : layout,
                                        layout};
    const VkAttachmentReference target{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &target;
    constexpr VkPipelineStageFlags shaders =
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    constexpr auto write = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    const VkSubpassDependency dependencies[] = {
        {VK_SUBPASS_EXTERNAL, 0, shaders | write, write,
         VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT},
        {0, VK_SUBPASS_EXTERNAL, write, shaders | VK_PIPELINE_STAGE_TRANSFER_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT}};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 1;
    info.pAttachments = &color;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 2;
    info.pDependencies = dependencies;
    return Pass::make(d, "Create Vulkan overlay pass", vkCreateRenderPass, &info);
}
Pass colorPass(VkDevice d, VkFormat depth, VkImageLayout finalLayout, VkFormat first, bool dual,
               VkSampleCountFlagBits samples, bool split, bool invalidate, bool readDepth, bool loadDepth,
               Attachments options) {
    const uint32_t colorCount = dual ? 2 : 1;
    if (split && !dual)
        throw std::invalid_argument("Split blending requires two color attachments");
    if (invalidate && !split)
        throw std::invalid_argument("Motion replay requires split blending");
    VkAttachmentDescription attachments[] = {
        {0, first, samples, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
         VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
         finalLayout},
        {0, options.second, samples, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE,
         VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED,
         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
        {0, depth, samples, loadDepth ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
         readDepth ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE,
         VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
         loadDepth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
         readDepth ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                   : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}};
    if (options.resume) {
        for (auto& attachment : attachments) {
            attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            attachment.initialLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
    }
    const VkAttachmentReference color[] = {{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
                                           {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    const VkAttachmentReference z{colorCount, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = colorCount;
    subpass.pColorAttachments = color;
    subpass.pDepthStencilAttachment = depth == VK_FORMAT_UNDEFINED ? nullptr : &z;
    std::array subpasses{subpass, subpass, subpass};
    constexpr uint32_t keepMotion = 1, keepColor = 0;
    subpasses[1].colorAttachmentCount = 1;
    subpasses[1].preserveAttachmentCount = 1;
    subpasses[1].pPreserveAttachments = &keepMotion;
    subpasses[2].pColorAttachments = &color[1];
    subpasses[2].colorAttachmentCount = 1;
    subpasses[2].preserveAttachmentCount = 1;
    subpasses[2].pPreserveAttachments = &keepColor;
    // The following read is a present/capture copy or a texture sample by a later view.
    VkSubpassDependency ready{0,
                              VK_SUBPASS_EXTERNAL,
                              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                                  VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                              VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT};
    if (readDepth) {
        ready.srcStageMask |=
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        ready.srcAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    }
    constexpr VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    constexpr VkAccessFlags writes =
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    const VkSubpassDependency load{0,
                                   1,
                                   stages,
                                   stages,
                                   writes,
                                   writes | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                       VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
                                   VK_DEPENDENCY_BY_REGION_BIT};
    // A front capture, the depth pyramid and the camera can use the same
    // attachments within one submission. Order automatic layout transitions
    // after prior depth writes and compute reads, even when discarding contents.
    const VkSubpassDependency reuse{
        VK_SUBPASS_EXTERNAL,
        0,
        stages | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        stages,
        writes | VK_ACCESS_SHADER_READ_BIT,
        writes | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT};
    std::array dependencies{reuse, ready, load, ready, load, load, ready};
    dependencies[3].srcSubpass = 1;
    dependencies[4].dstSubpass = 2;
    dependencies[5].srcSubpass = 1;
    dependencies[5].dstSubpass = 2;
    dependencies[6].srcSubpass = 2;
    const std::array single{attachments[0], attachments[2]};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = colorCount + (depth != VK_FORMAT_UNDEFINED);
    info.pAttachments = dual ? attachments : single.data();
    info.subpassCount = invalidate ? 3 : split ? 2 : 1;
    info.pSubpasses = subpasses.data();
    const bool shared = depth != VK_FORMAT_UNDEFINED || options.resume || options.reused;
    info.dependencyCount = (invalidate ? 6u : split ? 3u : 1u) + unsigned(shared);
    info.pDependencies = dependencies.data() + (shared ? 0 : 1);
    return Pass::make(d, "Create Vulkan render pass", vkCreateRenderPass, &info);
}
Framebuffer framebuffer(VkDevice d, VkRenderPass pass, VkExtent2D extent,
                        std::span<const VkImageView> attachments) {
    VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass = pass;
    info.attachmentCount = uint32_t(attachments.size());
    info.pAttachments = attachments.data();
    info.width = extent.width;
    info.height = extent.height;
    info.layers = 1;
    return Framebuffer::make(d, "Create Vulkan framebuffer", vkCreateFramebuffer, &info);
}
void beginPass(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer frame, VkExtent2D extent,
               const glm::vec4& clear, bool dual, float clearDepth) {
    VkClearValue values[3]{};
    values[0].color = {{clear.r, clear.g, clear.b, clear.a}};
    const uint32_t colors = dual ? 2 : 1;
    if (clearDepth >= 0)
        values[colors].depthStencil = {clearDepth, 0};
    VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    info.renderPass = pass;
    info.framebuffer = frame;
    info.renderArea.extent = extent;
    info.clearValueCount = colors + (clearDepth >= 0);
    info.pClearValues = values;
    vkCmdBeginRenderPass(cmd, &info, VK_SUBPASS_CONTENTS_INLINE);
    // Vulkan 1.1 negative height preserves the engine's Y-up clip space.
    const VkViewport viewport{0, float(extent.height), float(extent.width), -float(extent.height), 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &info.renderArea);
}
} // namespace engine::gpu::vk
