// SPDX-License-Identifier: MIT
#pragma once

#include "depth-profile.hpp"
#include "resources.hpp"
#include <array>
#include <utility>

namespace engine::gpu::vk {
// Small, move-only owners. No resource may outlive its context or be destroyed
// before its last submission completes.
template <class T, auto destroy> struct Owner {
    VkDevice device{};
    T value{};
    Owner() = default;
    Owner(Owner&& other) noexcept : device(other.device), value(std::exchange(other.value, {})) {}
    Owner& operator=(Owner&& other) noexcept {
        std::swap(device, other.device);
        std::swap(value, other.value);
        return *this;
    }
    ~Owner() {
        if (value)
            destroy(device, value, nullptr);
    }
    // On failure the output argument of a Vulkan creation call can be undefined.
    // Acquire ownership only after the driver has returned success.
    static Owner make(VkDevice d, const char* label, auto create, auto... args) {
        T built{};
        check(create(d, args..., nullptr, &built), label);
        Owner owner;
        owner.device = d;
        owner.value = built;
        return owner;
    }
    operator T() const { return value; }
};
using Module = Owner<VkShaderModule, vkDestroyShaderModule>;
using SetLayout = Owner<VkDescriptorSetLayout, vkDestroyDescriptorSetLayout>;
using Layout = Owner<VkPipelineLayout, vkDestroyPipelineLayout>;
using Pool = Owner<VkDescriptorPool, vkDestroyDescriptorPool>;
using Sampler = Owner<VkSampler, vkDestroySampler>;
using Pass = Owner<VkRenderPass, vkDestroyRenderPass>;
using Framebuffer = Owner<VkFramebuffer, vkDestroyFramebuffer>;
using Program = Owner<VkPipeline, vkDestroyPipeline>;
using View = Owner<VkImageView, vkDestroyImageView>;

Module shader(VkDevice device, const std::filesystem::path& file);
Sampler sampler(VkDevice device, VkSamplerAddressMode address, float anisotropy = 1.f);
struct Slot {
    uint32_t binding;
    VkDescriptorType type;
    VkShaderStageFlags stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
};
SetLayout descriptorLayout(VkDevice, std::span<const Slot>);
inline SetLayout descriptorLayout(VkDevice d, std::initializer_list<Slot> slots) {
    return descriptorLayout(d, std::span<const Slot>(slots.begin(), slots.size()));
}
Layout pipelineLayout(VkDevice, std::initializer_list<VkDescriptorSetLayout>);
Pool descriptorPool(VkDevice, uint32_t sets, std::span<const VkDescriptorPoolSize> sizes);
inline Pool descriptorPool(VkDevice d, uint32_t sets, std::initializer_list<VkDescriptorPoolSize> sizes) {
    return descriptorPool(d, sets, std::span(sizes.begin(), sizes.size()));
}
VkDescriptorSet allocate(VkDevice, VkDescriptorPool, VkDescriptorSetLayout);
void bindBuffer(VkDevice, VkDescriptorSet, uint32_t binding, VkDescriptorType, const Buffer&,
                VkDeviceSize offset = 0, VkDeviceSize bytes = VK_WHOLE_SIZE);
void bindBuffer(VkDevice, VkDescriptorSet, uint32_t binding, const VkDescriptorBufferInfo&,
                VkDescriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
void bindTexture(VkDevice, VkDescriptorSet, uint32_t binding, VkImageView,
                 VkImageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
void bindStorageImage(VkDevice, VkDescriptorSet, uint32_t binding, VkImageView);
void bindSampler(VkDevice, VkDescriptorSet, uint32_t binding, VkSampler);
struct Graphics {
    VkRenderPass pass;
    VkPipelineLayout layout;
    VkShaderModule vs, ps;
    bool mesh = true, twoSided = false, depth = true, depthWrite = true, blended = false,
         premultiplied = false;
    bool numbered = false, dual = false, emitter = false, invalidateMotion = false, perSample = false;
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkSampleMask mask = ~0u;
    VkCompareOp compare = VK_COMPARE_OP_LESS;
    uint32_t subpass = 0;
    bool depthOnly = false;
    bool countLayers = false;
    bool preserveAlpha = false;
    bool markStencil = false;
    bool bakedLight = false;
    bool volumeMarch = false;
    uint32_t cameraParts = 0; // Zero leaves the fragment shader's default mask unchanged.
    bool thin = false, splitCoverage = false;
    bool additive = false, cloud = false, cloudMotion = false;
    bool clusterLayer = false; // Vertex specialization 15 for PictureLayer::clusters.
    bool upscale = false; // Biased camera. Blended draws also write an RG8 coverage mask.
    bool resolveOnly = false; // Leave the stock temporal history clear.
    bool scatterSurface = false; // Also keep incident diffuse light and pigment.
    bool rayShadows = false;     // Colour programs read the ray mask of a supported camera.
    bool dynamicDepthWrite = false; // Opaque camera with an optional full depth prepass.
    bool strip = false;          // Each vertex after the third makes a triangle with the two before it.
    bool maskMaximum = false;    // The larger number of each channel stays, as for the masks of an upscaler.
};
Program graphics(const Context& context, const Graphics& g);
Program computePipeline(const Context&, VkPipelineLayout, VkShaderModule);
void dispatch(VkCommandBuffer, VkPipelineLayout, VkPipeline, VkDescriptorSet, uint32_t x, uint32_t y,
              uint32_t z = 1);
// Write a whole 2D image from compute, then sample from compute or a fragment shader.
void storageTransition(VkCommandBuffer, VkImage, bool writing);
constexpr VkFormat output = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat hdr = VK_FORMAT_R16G16B16A16_SFLOAT;
DepthSupport depthSupport(const Context&, VkFormat, VkImageUsageFlags);
VkFormat depthFormat(const Context&, DepthProfile = {});
// The optional second attachment stores motion, light flux or temporal history.
// Without independentBlend, a second subpass blends into the first attachment alone.
// An optional third subpass masks stale motion on blended emitters.
struct Attachments {
    VkFormat second = hdr;
    bool resume = false; // Load after sampling an earlier pass on the same images.
    bool reused = false; // Discard after sampling an earlier pass on the same images.
};
Pass colorPass(VkDevice device, VkFormat depth, VkImageLayout finalLayout, VkFormat first = output,
               bool dual = false, VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT, bool split = false,
               bool invalidate = false, bool readDepth = false, bool loadDepth = false,
               Attachments attachments = {});
Pass overlayPass(VkDevice, VkFormat, VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                 VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT, bool clears = false);
Framebuffer framebuffer(VkDevice, VkRenderPass, VkExtent2D, std::span<const VkImageView>);
void beginPass(VkCommandBuffer, VkRenderPass, VkFramebuffer, VkExtent2D, const glm::vec4& clear,
               bool dual = false, float clearDepth = 1);

// Stack-local graphics bind tracker scoped strictly to a single render pass or
// draw loop. Never persist across render passes, subpasses, external callbacks,
// views or frames.
struct DrawBindings {
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout set0Layout = VK_NULL_HANDLE;
    VkDescriptorSet set0 = VK_NULL_HANDLE;
    VkPipelineLayout set1Layout = VK_NULL_HANDLE;
    VkDescriptorSet set1 = VK_NULL_HANDLE;
    VkPipelineLayout set2Layout = VK_NULL_HANDLE;
    VkDescriptorSet set2 = VK_NULL_HANDLE;
    VkBuffer vertex1 = VK_NULL_HANDLE;
    VkDeviceSize vertex1Offset = 0;
    VkDeviceSize vertex1Stride = 0;

    void reset() noexcept { *this = DrawBindings{}; }

    [[nodiscard]] bool needPipeline(VkPipeline next) noexcept {
        if (next == VK_NULL_HANDLE || pipeline == next)
            return false;
        pipeline = next;
        return true;
    }

    [[nodiscard]] bool needSet0(VkPipelineLayout layout, VkDescriptorSet next) noexcept {
        if (layout == VK_NULL_HANDLE || next == VK_NULL_HANDLE || (set0Layout == layout && set0 == next))
            return false;
        if (set1Layout != layout) {
            set1Layout = VK_NULL_HANDLE;
            set1 = VK_NULL_HANDLE;
        }
        if (set2Layout != layout) {
            set2Layout = VK_NULL_HANDLE;
            set2 = VK_NULL_HANDLE;
        }
        set0Layout = layout;
        set0 = next;
        return true;
    }

    [[nodiscard]] bool needSet1(VkPipelineLayout layout, VkDescriptorSet next) noexcept {
        if (layout == VK_NULL_HANDLE || next == VK_NULL_HANDLE || (set1Layout == layout && set1 == next))
            return false;
        // Conservatively invalidate adjacent sets bound under another pipeline layout.
        if (set0Layout != layout) {
            set0Layout = VK_NULL_HANDLE;
            set0 = VK_NULL_HANDLE;
        }
        if (set2Layout != layout) {
            set2Layout = VK_NULL_HANDLE;
            set2 = VK_NULL_HANDLE;
        }
        set1Layout = layout;
        set1 = next;
        return true;
    }

    [[nodiscard]] bool needSet2(VkPipelineLayout layout, VkDescriptorSet next) noexcept {
        if (layout == VK_NULL_HANDLE || next == VK_NULL_HANDLE || (set2Layout == layout && set2 == next))
            return false;
        // Scene and lobe layouts share identical set 0 and set 1 layouts, so binding set 2 preserves them.
        set2Layout = layout;
        set2 = next;
        return true;
    }

    [[nodiscard]] bool needVertex1(VkBuffer buffer, VkDeviceSize offset, VkDeviceSize stride) noexcept {
        if (buffer == VK_NULL_HANDLE ||
            (vertex1 == buffer && vertex1Offset == offset && vertex1Stride == stride))
            return false;
        vertex1 = buffer;
        vertex1Offset = offset;
        vertex1Stride = stride;
        return true;
    }

    bool bindPipeline(VkCommandBuffer cmd, VkPipeline next) noexcept {
        if (!needPipeline(next))
            return false;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, next);
        return true;
    }

    void bindSet0(VkCommandBuffer cmd, VkPipelineLayout layout, VkDescriptorSet next) noexcept {
        if (needSet0(layout, next))
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &next, 0, nullptr);
    }

    void bindSet1(VkCommandBuffer cmd, VkPipelineLayout layout, VkDescriptorSet next) noexcept {
        if (needSet1(layout, next))
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1, &next, 0, nullptr);
    }

    void bindSet2(VkCommandBuffer cmd, VkPipelineLayout layout, VkDescriptorSet next) noexcept {
        if (needSet2(layout, next))
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 2, 1, &next, 0, nullptr);
    }

    void bindVertex1(const Context& context, VkCommandBuffer cmd, VkBuffer buffer, VkDeviceSize offset,
                     VkDeviceSize stride) {
        if (needVertex1(buffer, offset, stride))
            context.bindVertex(cmd, 1, buffer, offset, stride);
    }
};

// Solid stock depth-only pipelines have no fragment stage, so set 1 textures are never read.
[[nodiscard]] inline bool depthOnlyNeedsMaps(bool stockDepthOnly, int shader) noexcept {
    return !stockDepthOnly || shader >= 0;
}
} // namespace engine::gpu::vk
