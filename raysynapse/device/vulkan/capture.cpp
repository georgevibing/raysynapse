// SPDX-License-Identifier: MIT
#include "capture.hpp"
#include "resources.hpp"
#include "../picture-file.hpp"

#include <stdexcept>

namespace raysynapse::gpu::vk {
void capture(Context& context, const Image& color, const std::filesystem::path& path, float paperWhite) {
    const bool hdr = color.format == VK_FORMAT_R16G16B16A16_SFLOAT;
    const auto stride = hdr ? 8u : 4u;
    if (!color.image || (!hdr && color.format != VK_FORMAT_R8G8B8A8_UNORM) || !color.extent.width ||
        !color.extent.height || uint64_t(color.extent.width) * color.extent.height > SIZE_MAX / stride || path.empty())
        throw std::invalid_argument("Vulkan capture needs an RGBA8 or scRGB surface and output path");
    const auto size = VkDeviceSize(color.extent.width) * color.extent.height * stride;
    Buffer pixels(context, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    const auto commands = context.begin();
    const VkImageMemoryBarrier source{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                      nullptr,
                                      VK_ACCESS_MEMORY_WRITE_BIT,
                                      VK_ACCESS_TRANSFER_READ_BIT,
                                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                      VK_QUEUE_FAMILY_IGNORED,
                                      VK_QUEUE_FAMILY_IGNORED,
                                      color.image,
                                      {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &source);
    const VkBufferImageCopy copy{
        0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {}, {color.extent.width, color.extent.height, 1}};
    vkCmdCopyImageToBuffer(commands, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, pixels.buffer, 1,
                           &copy);
    const VkBufferMemoryBarrier ready{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
                                      nullptr,
                                      VK_ACCESS_TRANSFER_WRITE_BIT,
                                      VK_ACCESS_HOST_READ_BIT,
                                      VK_QUEUE_FAMILY_IGNORED,
                                      VK_QUEUE_FAMILY_IGNORED,
                                      pixels.buffer,
                                      0,
                                      size};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr,
                         1, &ready, 0, nullptr);
    context.submit();
    context.wait();

    detail::savePicture(path, {.width = color.extent.width, .height = color.extent.height, .linear = hdr, .paperWhite = paperWhite,
                               .read = [&](uint32_t y, std::span<std::byte> row) { pixels.read(row.data(), row.size(), size_t(y) * row.size()); }});
}
} // namespace raysynapse::gpu::vk
