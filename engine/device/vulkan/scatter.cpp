// SPDX-License-Identifier: MIT
#include "scatter.hpp"

namespace engine::gpu::vk {
Pass scatterPass(VkDevice device, VkFormat depth, VkSampleCountFlagBits samples) {
    constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    // Keep the solid camera colour, motion and depth. Zero only the two
    // diffuse targets so that the blur can skip non-scattering samples.
    const auto target = [&](VkFormat format, bool keep) {
        return VkAttachmentDescription{0,
                                       format,
                                       samples,
                                       keep ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR,
                                       VK_ATTACHMENT_STORE_OP_STORE,
                                       VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                       VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                       keep ? sampled : VK_IMAGE_LAYOUT_UNDEFINED,
                                       sampled};
    };
    const std::array attachments{target(hdr, true), target(hdr, true), target(hdr, false),
                                 target(output, false), target(depth, true)};
    std::array<VkAttachmentReference, 4> colors{};
    for (unsigned i = 0; i < colors.size(); ++i)
        colors[i] = {i, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkAttachmentReference z{4, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = uint32_t(colors.size());
    subpass.pColorAttachments = colors.data();
    subpass.pDepthStencilAttachment = &z;
    constexpr VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    constexpr VkAccessFlags writes =
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    constexpr VkAccessFlags reads =
        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    const VkSubpassDependency dependencies[] = {
        {VK_SUBPASS_EXTERNAL, 0, stages, stages, writes, reads | writes},
        {0, VK_SUBPASS_EXTERNAL, stages,
         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, writes,
         VK_ACCESS_SHADER_READ_BIT}};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = uint32_t(attachments.size());
    info.pAttachments = attachments.data();
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 2;
    info.pDependencies = dependencies;
    return Pass::make(device, "Create Vulkan scattering pass", vkCreateRenderPass, &info);
}

void beginScatter(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer frame, VkExtent2D extent) {
    const VkClearValue zeros[4]{};
    VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    info.renderPass = pass;
    info.framebuffer = frame;
    info.renderArea.extent = extent;
    info.clearValueCount = 4;
    info.pClearValues = zeros;
    vkCmdBeginRenderPass(cmd, &info, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport viewport{0, float(extent.height), float(extent.width), -float(extent.height), 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &info.renderArea);
}
} // namespace engine::gpu::vk
