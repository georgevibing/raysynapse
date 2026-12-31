// SPDX-License-Identifier: MIT
#include "depth-pass.hpp"
#include "../passes/mixed.hpp"

namespace engine::gpu::vk {
Pass depthOnlyPass(VkDevice device, VkFormat depth, VkSampleCountFlagBits samples, bool load) {
    const VkAttachmentDescription z{0,
                                    depth,
                                    samples,
                                    load ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
                                    VK_ATTACHMENT_STORE_OP_STORE,
                                    VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                    VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                    load ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkAttachmentReference attachment{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.pDepthStencilAttachment = &attachment;
    const auto tests = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkSubpassDependency ready{0,
                                    VK_SUBPASS_EXTERNAL,
                                    tests,
                                    VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                                    VK_ACCESS_SHADER_READ_BIT};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    // A second prepass may reuse depth just sampled by the visibility
    // pyramid or written by the reflection surface pass.
    const VkSubpassDependency reuse{VK_SUBPASS_EXTERNAL,
                                    0,
                                    tests | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                    tests,
                                    VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT};
    const std::array dependencies{reuse, ready};
    info.attachmentCount = info.subpassCount = 1;
    info.dependencyCount = uint32_t(dependencies.size());
    info.pAttachments = &z;
    info.pSubpasses = &subpass;
    info.pDependencies = dependencies.data();
    return Pass::make(device, load ? "Create Vulkan depth load prepass" : "Create Vulkan depth prepass",
                      vkCreateRenderPass, &info);
}

void beginDepth(VkCommandBuffer cmd, VkRenderPass depthPass, VkFramebuffer frame, VkExtent2D extent,
                bool reverse, bool load) {
    VkClearValue clearDepth{};
    clearDepth.depthStencil.depth = reverse ? 0.f : 1.f;
    VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    pass.renderPass = depthPass;
    pass.framebuffer = frame;
    pass.renderArea.extent = extent;
    pass.clearValueCount = load ? 0u : 1u;
    pass.pClearValues = load ? nullptr : &clearDepth;
    vkCmdBeginRenderPass(cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport{0, float(extent.height), float(extent.width), -float(extent.height), 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &pass.renderArea);
}

void restoreDepth(VkCommandBuffer cmd, const Image& depth) {
    // Reuse prepass depth in the camera pass after the last compute read or depth load pass.
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = depth.image;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    constexpr auto range = passes::mixed::Contacts::depthRange;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, range.firstMip, range.mipCount, range.firstLayer, range.layerCount};
    barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask =
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    constexpr auto tests =
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | tests, tests, 0, 0, nullptr, 0, nullptr,
                         1, &barrier);
}
} // namespace engine::gpu::vk
