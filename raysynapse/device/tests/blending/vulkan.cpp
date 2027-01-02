// SPDX-License-Identifier: MIT
// A comparison program with --alike sees a device without independentBlend, which blends every target of a pass alike. The
// library is static, so its calls arrive here before the loader. The definitions also watch what each pass loads and keeps.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include "../pictures/test-scene.hpp"
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <vector>
#include <vulkan/vulkan.h>

namespace {
using raysynapse::gpu::test::blendsAlike;

template<class Function> Function exported(const char* name) {
#ifdef _WIN32
    const auto found = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("vulkan-1.dll"), name));
#else
    void* const found = dlsym(RTLD_NEXT, name);
#endif
    if (!found)
        std::fprintf(stderr, "Missing %s\n", name), std::exit(1);
    return reinterpret_cast<Function>(found);
}
#define NEXT(name) (static_cast<PFN_##name>([] { static const auto real = exported<PFN_##name>(#name); return real; }()))

struct Shape {
    std::vector<VkAttachmentDescription> images;
    unsigned colours = 0;
    bool depth = false;
};
enum class Left { unknown, dropped, waiting }; // `waiting`: a depth that only a later pass can read.
std::mutex mutex; // Programs with their passes are also made beside the frame.
std::map<VkRenderPass, Shape> shapes;
std::map<VkFramebuffer, std::vector<VkImageView>> frames;
std::map<VkImageView, Left> contents;

struct Count {
    unsigned colour = 0;
    ~Count() {
        if (blendsAlike)
            std::printf("Blends alike: %u passes over one target\n", colour);
    }
} count;

[[noreturn]] void fail(const char* what) {
    std::fprintf(stderr, "Blends alike: %s\n", what);
    std::fflush(stderr);
    std::_Exit(3);
}
} // namespace

extern "C" {
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures(VkPhysicalDevice physical, VkPhysicalDeviceFeatures* found) {
    NEXT(vkGetPhysicalDeviceFeatures)(physical, found);
    if (blendsAlike)
        found->independentBlend = VK_FALSE;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateRenderPass(VkDevice device, const VkRenderPassCreateInfo* info,
                                                  const VkAllocationCallbacks* callbacks, VkRenderPass* pass) {
    const auto result = NEXT(vkCreateRenderPass)(device, info, callbacks, pass);
    const std::lock_guard lock(mutex);
    if (result == VK_SUCCESS)
        shapes[*pass] = {{info->pAttachments, info->pAttachments + info->attachmentCount},
                         info->pSubpasses->colorAttachmentCount, info->pSubpasses->pDepthStencilAttachment != nullptr};
    return result;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo* info,
                                                   const VkAllocationCallbacks* callbacks, VkFramebuffer* frame) {
    const auto result = NEXT(vkCreateFramebuffer)(device, info, callbacks, frame);
    const std::lock_guard lock(mutex);
    if (result == VK_SUCCESS)
        frames[*frame] = {info->pAttachments, info->pAttachments + info->attachmentCount};
    return result;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyFramebuffer(VkDevice device, VkFramebuffer frame, const VkAllocationCallbacks* callbacks) {
    {
        const std::lock_guard lock(mutex);
        if (const auto gone = frames.extract(frame)) // The next image can get the same number.
            for (const auto view : gone.mapped())
                contents.erase(view);
    }
    NEXT(vkDestroyFramebuffer)(device, frame, callbacks);
}
VKAPI_ATTR void VKAPI_CALL vkCmdBeginRenderPass(VkCommandBuffer commands, const VkRenderPassBeginInfo* info, VkSubpassContents use) {
    if (blendsAlike) {
        const std::lock_guard lock(mutex);
        const auto& shape = shapes.at(info->renderPass);
        const auto& views = frames.at(info->framebuffer);
        const bool camera = shape.colours && shape.depth;
        for (std::size_t i = 0; i < shape.images.size(); ++i) {
            const auto& image = shape.images[i];
            auto& left = contents[views[i]];
            if (image.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD && left == Left::dropped)
                fail("a pass loads what an earlier one dropped");
            if (image.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR && left == Left::waiting)
                fail("a pass kept a depth that nothing read");
            const bool kept = image.storeOp == VK_ATTACHMENT_STORE_OP_STORE;
            left = !kept ? Left::dropped
                   : camera && i == shape.colours && image.finalLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                       ? Left::waiting
                       : Left::unknown;
        }
        count.colour += camera && shape.colours == 1 && shape.images[0].loadOp == VK_ATTACHMENT_LOAD_OP_LOAD;
    }
    NEXT(vkCmdBeginRenderPass)(commands, info, use);
}
}
