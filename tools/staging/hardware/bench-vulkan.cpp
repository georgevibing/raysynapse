// SPDX-License-Identifier: MIT
#define VK_USE_PLATFORM_WIN32_KHR
#include "bench.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <vulkan/vulkan.h>
#include <array>
#include <bit>
#include <cstring>
#include <deque>
#include <map>

namespace hardware {
namespace {
constexpr auto color = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
constexpr VkImageUsageFlags pictureUse = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

void check(VkResult result, const char* action) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(action) + " failed with VkResult " + std::to_string(result));
}
struct Meaning {
    VkPipelineStageFlags stage;
    VkAccessFlags access;
    VkImageLayout layout;
};
Meaning native(State state) {
    const VkPipelineStageFlags shader = state.stage == Stage::compute ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    switch (state.access) {
    case Access::sample: return {shader, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    case Access::storageRead: return {shader, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_GENERAL};
    case Access::storageWrite: return {shader, VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL};
    case Access::atomic: return {shader, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_IMAGE_LAYOUT_GENERAL};
    case Access::color: return {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    case Access::copySource: return {VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    case Access::copyTarget: return {VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL};
    case Access::indirect: return {VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, VK_ACCESS_INDIRECT_COMMAND_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED};
    case Access::present: return {VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
    default: throw Unsupported("No Vulkan state for this access");
    }
}
Meaning native(std::span<const State> states) {
    Meaning all{VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_IMAGE_LAYOUT_UNDEFINED};
    if (states.empty()) return all;
    all = native(states.front());
    for (auto state : states) {
        const auto next = native(state);
        if (next.layout != all.layout) throw std::logic_error("One barrier cannot name several Vulkan layouts");
        all.stage |= next.stage;
        all.access |= next.access;
    }
    return all;
}

// Every object keeps the device alive. The last one closes it.
struct Machine {
    VkInstance instance{};
    VkPhysicalDevice gpu{};
    VkDevice device{};
    VkQueue queue{};
    VkPhysicalDeviceProperties properties{};
    VkPhysicalDeviceMemoryProperties memory{};
    VkDescriptorPool sets{};
    VkCommandPool commands{};
    VkQueryPool clock{};
    std::map<std::pair<Load, Store>, VkRenderPass> passes;
    std::uint32_t family = 0;

    ~Machine() {
        if (device) {
            for (auto& [key, pass] : passes) vkDestroyRenderPass(device, pass, nullptr);
            vkDestroyQueryPool(device, clock, nullptr);
            vkDestroyDescriptorPool(device, sets, nullptr);
            vkDestroyCommandPool(device, commands, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
    }
    VkRenderPass pass(Load load, Store store) {
        auto& pass = passes[{load, store}];
        if (pass) return pass;
        VkAttachmentDescription target{};
        target.format = color;
        target.samples = VK_SAMPLE_COUNT_1_BIT;
        target.loadOp = load == Load::load ? VK_ATTACHMENT_LOAD_OP_LOAD : load == Load::clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        target.storeOp = store == Store::store ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        target.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        target.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        target.initialLayout = target.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        const VkAttachmentReference reference{0, target.initialLayout};
        VkSubpassDescription subpass{};
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &reference;
        VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        info.attachmentCount = info.subpassCount = 1;
        info.pAttachments = &target;
        info.pSubpasses = &subpass;
        check(vkCreateRenderPass(device, &info, nullptr, &pass), "Create render pass");
        return pass;
    }
    std::uint32_t kind(std::uint32_t allowed, VkMemoryPropertyFlags wanted) const {
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i)
            if ((allowed & (1u << i)) && (memory.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
        throw std::runtime_error("No Vulkan memory of this kind");
    }
    VkDeviceMemory allocate(std::uint64_t bytes, std::uint32_t type) const {
        VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        info.allocationSize = bytes;
        info.memoryTypeIndex = type;
        VkDeviceMemory result{};
        check(vkAllocateMemory(device, &info, nullptr, &result), "Allocate memory");
        return result;
    }
};
using Owner = std::shared_ptr<Machine>;
std::uint64_t key(auto handle) { return std::bit_cast<std::uint64_t>(handle); }

struct NativeWords final : Words {
    Owner gpu;
    Memory kind{};
    VkBuffer buffer{};
    VkDeviceMemory storage{};
    void* mapped = nullptr;
    ~NativeWords() {
        vkDestroyBuffer(gpu->device, buffer, nullptr);
        vkFreeMemory(gpu->device, storage, nullptr);
    }
};
struct NativeBlock final : Block {
    Owner gpu;
    VkDeviceMemory storage{};
    ~NativeBlock() { vkFreeMemory(gpu->device, storage, nullptr); }
};
struct NativePicture final : Picture {
    Owner gpu;
    std::shared_ptr<Block> block;
    VkImage image{};
    VkDeviceMemory storage{}; // Its own allocation, if it has one.
    VkImageView view{};
    VkFramebuffer frame{};
    bool owned = true;
    ~NativePicture() {
        vkDestroyFramebuffer(gpu->device, frame, nullptr);
        vkDestroyImageView(gpu->device, view, nullptr);
        if (owned) vkDestroyImage(gpu->device, image, nullptr);
        vkFreeMemory(gpu->device, storage, nullptr);
    }
};
struct Program {
    Owner gpu;
    VkDescriptorSetLayout set{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    ~Program() {
        vkDestroyPipeline(gpu->device, pipeline, nullptr);
        vkDestroyPipelineLayout(gpu->device, layout, nullptr);
        vkDestroyDescriptorSetLayout(gpu->device, set, nullptr);
    }
};
struct NativeKernel final : Kernel { Program program; };
struct NativeRaster final : Raster { Program program; };
struct NativeSurface final : Surface {
    Owner gpu;
    HWND window{};
    VkSurfaceKHR surface{};
    VkSwapchainKHR chain{};
    VkSemaphore acquired{}, finished{};
    std::vector<VkImage> images;
    std::shared_ptr<Picture> held;
    std::uint32_t index = 0;
    void drop() {
        held.reset();
        vkDestroySwapchainKHR(gpu->device, chain, nullptr);
        chain = {};
    }
    ~NativeSurface() {
        if (gpu) {
            vkQueueWaitIdle(gpu->queue);
            drop();
            vkDestroySemaphore(gpu->device, acquired, nullptr);
            vkDestroySemaphore(gpu->device, finished, nullptr);
            vkDestroySurfaceKHR(gpu->instance, surface, nullptr);
        }
        if (window) DestroyWindow(window);
    }
};

class NativeCommands final : public Commands {
  public:
    explicit NativeCommands(Owner owner) : gpu(std::move(owner)) {
        VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        info.commandPool = gpu->commands;
        info.commandBufferCount = 1;
        check(vkAllocateCommandBuffers(gpu->device, &info, &list), "Allocate commands");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(list, &begin), "Begin commands");
        const VkFenceCreateInfo pending{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(vkCreateFence(gpu->device, &pending, nullptr, &fence), "Create fence");
    }
    ~NativeCommands() {
        vkDestroyFence(gpu->device, fence, nullptr);
        vkFreeCommandBuffers(gpu->device, gpu->commands, 1, &list);
    }
    void transition(Object& object, std::span<const State> before, std::span<const State> after) override {
        const auto next = native(after);
        const auto from = native(before);
        if (auto* words = dynamic_cast<NativeWords*>(&object)) {
            if (words->kind == Memory::upload || before.empty()) return;
            VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
            barrier.srcAccessMask = from.access;
            barrier.dstAccessMask = next.access;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.buffer = words->buffer;
            barrier.size = VK_WHOLE_SIZE;
            vkCmdPipelineBarrier(list, from.stage, next.stage, 0, 0, nullptr, 1, &barrier, 0, nullptr);
            return;
        }
        change(dynamic_cast<NativePicture&>(object), from, next);
    }
    void alias(Picture&, std::span<const State> before, Picture& next, std::span<const State> after) override {
        Meaning from{0, 0, VK_IMAGE_LAYOUT_UNDEFINED}; // The new picture starts without contents.
        for (auto state : before) {
            from.stage |= native(state).stage;
            from.access |= native(state).access;
        }
        change(dynamic_cast<NativePicture&>(next), from, native(after));
    }
    void dispatch(Kernel& kernel, std::span<const Bound> bound, rhi::Groups groups) override {
        set(dynamic_cast<NativeKernel&>(kernel).program, bound, VK_PIPELINE_BIND_POINT_COMPUTE);
        vkCmdDispatch(list, groups.x, groups.y, groups.z);
    }
    void dispatchIndirect(Kernel& kernel, std::span<const Bound> bound, Words& arguments, std::uint64_t offset) override {
        set(dynamic_cast<NativeKernel&>(kernel).program, bound, VK_PIPELINE_BIND_POINT_COMPUTE);
        vkCmdDispatchIndirect(list, dynamic_cast<NativeWords&>(arguments).buffer, offset);
    }
    void begin(Picture& picture, Load load, Store store, std::span<const float, 4> clear, const Clock* clock) override {
        auto& target = dynamic_cast<NativePicture&>(picture);
        running = clock ? *clock : Clock{UINT32_MAX, UINT32_MAX};
        if (clock) {
            vkCmdResetQueryPool(list, gpu->clock, clock->first, clock->last - clock->first + 1);
            vkCmdWriteTimestamp(list, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, gpu->clock, clock->first);
        }
        VkClearValue value{};
        std::copy(clear.begin(), clear.end(), value.color.float32);
        VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        info.renderPass = gpu->pass(load, store);
        info.framebuffer = target.frame;
        info.renderArea.extent = {target.extent.width, target.extent.height};
        info.clearValueCount = 1;
        info.pClearValues = &value;
        vkCmdBeginRenderPass(list, &info, VK_SUBPASS_CONTENTS_INLINE);
        const auto height = float(target.extent.height);
        const VkViewport view{0, height, float(target.extent.width), -height, 0, 1};
        vkCmdSetViewport(list, 0, 1, &view);
        vkCmdSetScissor(list, 0, 1, &info.renderArea);
    }
    void end() override {
        vkCmdEndRenderPass(list);
        if (running.last != UINT32_MAX) vkCmdWriteTimestamp(list, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, gpu->clock, running.last);
    }
    void draw(Raster& raster, std::span<const Bound> bound) override {
        set(dynamic_cast<NativeRaster&>(raster).program, bound, VK_PIPELINE_BIND_POINT_GRAPHICS);
        vkCmdDraw(list, 3, 1, 0, 0);
    }
    void bind(Raster& raster, Words& vertices, unsigned, Words& indices) override {
        vkCmdBindPipeline(list, VK_PIPELINE_BIND_POINT_GRAPHICS, dynamic_cast<NativeRaster&>(raster).program.pipeline);
        constexpr VkDeviceSize start = 0;
        vkCmdBindVertexBuffers(list, 0, 1, &dynamic_cast<NativeWords&>(vertices).buffer, &start);
        vkCmdBindIndexBuffer(list, dynamic_cast<NativeWords&>(indices).buffer, 0, VK_INDEX_TYPE_UINT16);
    }
    void drawIndexed(unsigned count) override { vkCmdDrawIndexed(list, count, 1, 0, 0, 0); }
    void drawIndirect(Words& arguments, std::uint64_t offset) override {
        vkCmdDrawIndexedIndirect(list, dynamic_cast<NativeWords&>(arguments).buffer, offset, 1, sizeof(VkDrawIndexedIndirectCommand));
    }
    void copy(Words& from, Words& to, std::uint64_t bytes) override {
        const VkBufferCopy region{0, 0, bytes};
        vkCmdCopyBuffer(list, dynamic_cast<NativeWords&>(from).buffer, dynamic_cast<NativeWords&>(to).buffer, 1, &region);
        arrive(to);
    }
    void copy(Picture& from, Words& to) override {
        VkBufferImageCopy region{};
        region.bufferRowLength = Bench::footprint(from.extent).rowPitch / 4;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {from.extent.width, from.extent.height, 1};
        vkCmdCopyImageToBuffer(list, dynamic_cast<NativePicture&>(from).image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dynamic_cast<NativeWords&>(to).buffer, 1, &region);
        arrive(to);
    }
    void resolve(Clock clock, Words& to) override {
        vkCmdCopyQueryPoolResults(list, gpu->clock, clock.first, clock.last - clock.first + 1, dynamic_cast<NativeWords&>(to).buffer, 0, 8,
                                  VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
        arrive(to);
    }

    VkCommandBuffer list{};
    VkFence fence{};

  private:
    // The CPU reads a readback buffer after the fence. Vulkan wants the copy made visible to it.
    void arrive(Words& to) {
        auto& words = dynamic_cast<NativeWords&>(to);
        if (words.kind != Memory::readback) return;
        VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = words.buffer;
        barrier.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(list, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &barrier, 0, nullptr);
    }
    void change(NativePicture& picture, Meaning from, Meaning to) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask = from.access;
        barrier.dstAccessMask = to.access;
        barrier.oldLayout = from.layout;
        barrier.newLayout = to.layout;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = picture.image;
        barrier.subresourceRange = whole;
        vkCmdPipelineBarrier(list, from.stage, to.stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }
    void set(const Program& program, std::span<const Bound> bound, VkPipelineBindPoint point) {
        vkCmdBindPipeline(list, point, program.pipeline);
        VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        info.descriptorPool = gpu->sets;
        info.descriptorSetCount = 1;
        info.pSetLayouts = &program.set;
        VkDescriptorSet result{};
        check(vkAllocateDescriptorSets(gpu->device, &info, &result), "Allocate descriptors");
        std::vector<VkWriteDescriptorSet> writes;
        std::deque<VkDescriptorImageInfo> images;
        std::deque<VkDescriptorBufferInfo> buffers;
        for (const auto& b : bound) {
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = result;
            write.dstBinding = b.slot;
            write.descriptorCount = 1;
            if (b.slot >= firstWords) {
                write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                write.pBufferInfo = &buffers.emplace_back(dynamic_cast<NativeWords&>(*b.object).buffer, 0, VK_WHOLE_SIZE);
            } else {
                const bool stored = b.slot >= firstStore;
                write.descriptorType = stored ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
                write.pImageInfo = &images.emplace_back(VkSampler{}, dynamic_cast<NativePicture&>(*b.object).view,
                    stored ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            }
            writes.push_back(write);
        }
        vkUpdateDescriptorSets(gpu->device, std::uint32_t(writes.size()), writes.data(), 0, nullptr);
        vkCmdBindDescriptorSets(list, point, program.layout, 0, 1, &result, 0, nullptr);
    }
    Owner gpu;
    Clock running{};
};

class NativeBench final : public Bench {
  public:
    explicit NativeBench(Options options) : gpu(std::make_shared<Machine>()) {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        info.pApplicationInfo = &app;
        const char* windows[]{VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
        if (options.surface) {
            info.enabledExtensionCount = 2;
            info.ppEnabledExtensionNames = windows;
        }
        check(vkCreateInstance(&info, nullptr, &gpu->instance), "Create instance");
        std::uint32_t count = 0;
        check(vkEnumeratePhysicalDevices(gpu->instance, &count, nullptr), "Count devices");
        std::vector<VkPhysicalDevice> devices(count);
        check(vkEnumeratePhysicalDevices(gpu->instance, &count, devices.data()), "List devices");
        for (auto device : devices) {
            vkGetPhysicalDeviceProperties(device, &gpu->properties);
            if (gpu->properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) continue;
            gpu->gpu = device;
            break;
        }
        if (!gpu->gpu) throw std::runtime_error("No discrete Vulkan device");
        vkGetPhysicalDeviceMemoryProperties(gpu->gpu, &gpu->memory);
        std::uint32_t families = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu->gpu, &families, nullptr);
        std::vector<VkQueueFamilyProperties> list(families);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu->gpu, &families, list.data());
        constexpr VkQueueFlags wanted = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
        while (gpu->family < families && (list[gpu->family].queueFlags & wanted) != wanted) ++gpu->family;
        if (gpu->family == families) throw std::runtime_error("No Vulkan queue for graphics and compute");
        constexpr float priority = 1;
        VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queue.queueFamilyIndex = gpu->family;
        queue.queueCount = 1;
        queue.pQueuePriorities = &priority;
        const char* chain[]{VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        VkDeviceCreateInfo device{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        device.queueCreateInfoCount = 1;
        device.pQueueCreateInfos = &queue;
        device.enabledExtensionCount = options.surface;
        device.ppEnabledExtensionNames = chain;
        check(vkCreateDevice(gpu->gpu, &device, nullptr, &gpu->device), "Create device");
        vkGetDeviceQueue(gpu->device, gpu->family, 0, &gpu->queue);

        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.queueFamilyIndex = gpu->family;
        check(vkCreateCommandPool(gpu->device, &pool, nullptr, &gpu->commands), "Create command pool");
        constexpr std::uint32_t sets = 256;
        const VkDescriptorPoolSize sizes[]{{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, sets * 4}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, sets * 2}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, sets * 2}};
        VkDescriptorPoolCreateInfo descriptors{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        descriptors.maxSets = sets;
        descriptors.poolSizeCount = 3;
        descriptors.pPoolSizes = sizes;
        check(vkCreateDescriptorPool(gpu->device, &descriptors, nullptr, &gpu->sets), "Create descriptor pool");
        if (options.clock) {
            if (!list[gpu->family].timestampValidBits) throw Unsupported("This Vulkan queue has no timestamps");
            VkQueryPoolCreateInfo queries{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
            queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
            queries.queryCount = 16;
            check(vkCreateQueryPool(gpu->device, &queries, nullptr, &gpu->clock), "Create query pool");
        }
    }
    ~NativeBench() { finish(); }

    std::string name() const override { return gpu->properties.deviceName; }
    bool shares() const override { return true; }
    double tick() const override { return gpu->properties.limits.timestampPeriod; }
    bool supports(Format format, Access access) const override {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(gpu->gpu, format == Format::rgba8 ? color : VK_FORMAT_R8G8B8A8_SRGB, &properties);
        const auto need = access == Access::storageWrite ? VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT
            : access == Access::color ? VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT : VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        return (properties.optimalTilingFeatures & need) != 0;
    }

    std::shared_ptr<Words> words(Memory kind, std::uint64_t bytes, std::span<const std::byte> initial) override {
        auto words = std::make_shared<NativeWords>();
        words->gpu = gpu;
        words->kind = kind;
        words->bytes = bytes;
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = bytes;
        info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                     VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
        check(vkCreateBuffer(gpu->device, &info, nullptr, &words->buffer), "Create buffer");
        VkMemoryRequirements need{};
        vkGetBufferMemoryRequirements(gpu->device, words->buffer, &need);
        const auto wanted = kind == Memory::device ? VkMemoryPropertyFlags(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
                                                   : VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        words->storage = gpu->allocate(need.size, gpu->kind(need.memoryTypeBits, wanted));
        check(vkBindBufferMemory(gpu->device, words->buffer, words->storage, 0), "Bind buffer");
        if (kind != Memory::device) check(vkMapMemory(gpu->device, words->storage, 0, VK_WHOLE_SIZE, 0, &words->mapped), "Map buffer");
        if (!initial.empty()) std::memcpy(words->mapped, initial.data(), initial.size());
        words->handle = key(words->buffer);
        words->memory = key(words->storage);
        return words;
    }
    std::uint64_t need(rhi::Extent extent) const override {
        const auto image = create(extent, VK_FORMAT_R8G8B8A8_UNORM, false);
        VkMemoryRequirements need{};
        vkGetImageMemoryRequirements(gpu->device, image, &need);
        vkDestroyImage(gpu->device, image, nullptr);
        kinds = need.memoryTypeBits;
        return (need.size + need.alignment - 1) / need.alignment * need.alignment;
    }
    std::shared_ptr<Block> block(std::uint64_t bytes) override {
        (void)need({8, 8});
        auto block = std::make_shared<NativeBlock>();
        block->gpu = gpu;
        block->storage = gpu->allocate(bytes, gpu->kind(kinds, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));
        block->bytes = bytes;
        block->handle = block->memory = key(block->storage);
        return block;
    }
    std::shared_ptr<Picture> picture(rhi::Extent extent, Format format) override {
        if (!supports(format, Access::storageWrite)) throw Unsupported("This device cannot store to the picture format");
        auto picture = std::make_shared<NativePicture>();
        picture->gpu = gpu;
        picture->image = create(extent, format == Format::rgba8 ? color : VK_FORMAT_R8G8B8A8_SRGB, true);
        VkMemoryRequirements need{};
        vkGetImageMemoryRequirements(gpu->device, picture->image, &need);
        picture->storage = gpu->allocate(need.size, gpu->kind(need.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));
        check(vkBindImageMemory(gpu->device, picture->image, picture->storage, 0), "Bind picture");
        picture->memory = key(picture->storage);
        picture->bytes = need.size;
        return finish(picture, extent, true);
    }
    std::shared_ptr<Picture> picture(rhi::Extent extent, std::shared_ptr<Block> block, std::uint64_t offset) override {
        auto picture = std::make_shared<NativePicture>();
        picture->gpu = gpu;
        picture->bytes = need(extent);
        picture->image = create(extent, color, false);
        check(vkBindImageMemory(gpu->device, picture->image, dynamic_cast<NativeBlock&>(*block).storage, offset), "Place picture");
        picture->memory = block->handle;
        picture->block = std::move(block);
        return finish(picture, extent, false);
    }
    std::shared_ptr<Kernel> kernel(std::span<const std::byte> code, std::span<const rhi::BindingSlot> slots) override {
        auto kernel = std::make_shared<NativeKernel>();
        layout(kernel->program, slots, VK_SHADER_STAGE_COMPUTE_BIT);
        const Module module(*gpu, code);
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.stage = module.stage(VK_SHADER_STAGE_COMPUTE_BIT);
        info.layout = kernel->program.layout;
        check(vkCreateComputePipelines(gpu->device, {}, 1, &info, nullptr, &kernel->program.pipeline), "Create kernel");
        kernel->handle = key(kernel->program.pipeline);
        return kernel;
    }
    std::shared_ptr<Raster> raster(std::span<const std::byte> vertex, std::span<const std::byte> fragment,
                                   std::span<const rhi::BindingSlot> slots, bool vertices) override {
        auto raster = std::make_shared<NativeRaster>();
        layout(raster->program, slots, VK_SHADER_STAGE_FRAGMENT_BIT);
        const Module vs(*gpu, vertex), ps(*gpu, fragment);
        const VkPipelineShaderStageCreateInfo stages[]{vs.stage(VK_SHADER_STAGE_VERTEX_BIT), ps.stage(VK_SHADER_STAGE_FRAGMENT_BIT)};
        const VkVertexInputBindingDescription binding{0, 20, VK_VERTEX_INPUT_RATE_VERTEX};
        const VkVertexInputAttributeDescription attributes[]{{0, 0, VK_FORMAT_R32G32_SFLOAT, 0}, {1, 0, VK_FORMAT_R32G32B32_SFLOAT, 8}};
        VkPipelineVertexInputStateCreateInfo inputs{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        if (vertices) {
            inputs.vertexBindingDescriptionCount = 1;
            inputs.pVertexBindingDescriptions = &binding;
            inputs.vertexAttributeDescriptionCount = 2;
            inputs.pVertexAttributeDescriptions = attributes;
        }
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo view{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        view.viewportCount = view.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo fill{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        fill.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState target{};
        target.colorWriteMask = 15;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount = 1;
        blend.pAttachments = &target;
        const VkDynamicState moving[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = moving;
        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.stageCount = 2;
        info.pStages = stages;
        info.pVertexInputState = &inputs;
        info.pInputAssemblyState = &assembly;
        info.pViewportState = &view;
        info.pRasterizationState = &fill;
        info.pMultisampleState = &samples;
        info.pColorBlendState = &blend;
        info.pDynamicState = &dynamic;
        info.layout = raster->program.layout;
        info.renderPass = gpu->pass(Load::clear, Store::store);
        check(vkCreateGraphicsPipelines(gpu->device, {}, 1, &info, nullptr, &raster->program.pipeline), "Create raster program");
        raster->handle = key(raster->program.pipeline);
        return raster;
    }

    std::shared_ptr<Surface> surface(rhi::Extent extent) override {
        auto surface = std::make_shared<NativeSurface>();
        surface->gpu = gpu;
        WNDCLASSW type{};
        type.lpfnWndProc = DefWindowProcW;
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = L"hardware-check";
        RegisterClassW(&type);
        surface->window = CreateWindowExW(0, type.lpszClassName, L"Hardware check", WS_POPUP, 0, 0, int(extent.width), int(extent.height), nullptr, nullptr, type.hInstance, nullptr);
        if (!surface->window) throw std::runtime_error("Cannot create a window");
        VkWin32SurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
        info.hinstance = type.hInstance;
        info.hwnd = surface->window;
        check(vkCreateWin32SurfaceKHR(gpu->instance, &info, nullptr, &surface->surface), "Create surface");
        VkBool32 usable = VK_FALSE;
        check(vkGetPhysicalDeviceSurfaceSupportKHR(gpu->gpu, gpu->family, surface->surface, &usable), "Ask for presentation");
        if (!usable) throw Unsupported("This queue cannot present");
        const VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        check(vkCreateSemaphore(gpu->device, &semaphore, nullptr, &surface->acquired), "Create semaphore");
        check(vkCreateSemaphore(gpu->device, &semaphore, nullptr, &surface->finished), "Create semaphore");
        build(*surface);
        return surface;
    }
    void resize(Surface& surface, rhi::Extent extent) override {
        auto& s = dynamic_cast<NativeSurface&>(surface);
        check(vkQueueWaitIdle(gpu->queue), "Wait before the resize");
        SetWindowPos(s.window, nullptr, 0, 0, int(extent.width), int(extent.height), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        build(s);
    }
    std::shared_ptr<Picture> acquire(Surface& surface) override {
        auto& s = dynamic_cast<NativeSurface&>(surface);
        if (!s.chain) return {};
        check(vkAcquireNextImageKHR(gpu->device, s.chain, UINT64_MAX, s.acquired, {}, &s.index), "Acquire picture");
        auto picture = std::make_shared<NativePicture>();
        picture->gpu = gpu;
        picture->image = s.images[s.index];
        picture->owned = false;
        s.held = picture;
        return finish(picture, s.extent, true);
    }

    std::shared_ptr<Commands> record() override { return std::make_shared<NativeCommands>(gpu); }
    std::uint64_t submit(std::shared_ptr<Commands> commands, Surface* surface) override {
        auto list = std::dynamic_pointer_cast<NativeCommands>(commands);
        check(vkEndCommandBuffer(list->list), "End commands");
        VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        info.commandBufferCount = 1;
        info.pCommandBuffers = &list->list;
        constexpr VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        if (surface) {
            auto& s = dynamic_cast<NativeSurface&>(*surface);
            info.waitSemaphoreCount = info.signalSemaphoreCount = 1;
            info.pWaitSemaphores = &s.acquired;
            info.pWaitDstStageMask = &stage;
            info.pSignalSemaphores = &s.finished;
        }
        check(vkQueueSubmit(gpu->queue, 1, &info, list->fence), "Submit");
        pending.push_back({++serial, std::move(list)});
        return serial;
    }
    void present(Surface& surface) override {
        auto& s = dynamic_cast<NativeSurface&>(surface);
        VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        info.waitSemaphoreCount = info.swapchainCount = 1;
        info.pWaitSemaphores = &s.finished;
        info.pSwapchains = &s.chain;
        info.pImageIndices = &s.index;
        check(vkQueuePresentKHR(gpu->queue, &info), "Present");
        check(vkQueueWaitIdle(gpu->queue), "Wait for the presentation"); // One pair of semaphores is enough then.
        s.held.reset();
    }
    std::uint64_t completed() override {
        while (!pending.empty()) {
            const auto status = vkGetFenceStatus(gpu->device, pending.front().list->fence);
            if (status == VK_NOT_READY) break;
            check(status, "Fence");
            done = pending.front().serial;
            pending.pop_front();
        }
        return done;
    }
    bool read(Words& words, std::span<std::byte> out) override {
        std::memcpy(out.data(), dynamic_cast<NativeWords&>(words).mapped, out.size());
        return true;
    }
    void finish() noexcept override {
        if (!pending.empty()) vkQueueWaitIdle(gpu->queue);
    }

  private:
    struct Module {
        Module(Machine& machine, std::span<const std::byte> code) : gpu(machine) {
            std::vector<std::uint32_t> words(code.size() / 4);
            std::memcpy(words.data(), code.data(), words.size() * 4);
            VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            info.codeSize = words.size() * 4;
            info.pCode = words.data();
            check(vkCreateShaderModule(gpu.device, &info, nullptr, &handle), "Create module");
        }
        ~Module() { vkDestroyShaderModule(gpu.device, handle, nullptr); }
        VkPipelineShaderStageCreateInfo stage(VkShaderStageFlagBits kind) const {
            return {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, kind, handle, "main", nullptr};
        }
        Machine& gpu;
        VkShaderModule handle{};
    };
    VkImage create(rhi::Extent extent, VkFormat format, bool target) const {
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = format;
        info.extent = {extent.width, extent.height, 1};
        info.mipLevels = info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.usage = pictureUse | (target ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0);
        VkImage image{};
        check(vkCreateImage(gpu->device, &info, nullptr, &image), "Create picture");
        return image;
    }
    std::shared_ptr<Picture> finish(const std::shared_ptr<NativePicture>& picture, rhi::Extent extent, bool target) const {
        picture->extent = extent;
        picture->handle = key(picture->image);
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = picture->image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = color;
        view.subresourceRange = whole;
        check(vkCreateImageView(gpu->device, &view, nullptr, &picture->view), "Create view");
        if (!target) return picture;
        VkFramebufferCreateInfo frame{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        frame.renderPass = gpu->pass(Load::clear, Store::store);
        frame.attachmentCount = 1;
        frame.pAttachments = &picture->view;
        frame.width = extent.width;
        frame.height = extent.height;
        frame.layers = 1;
        check(vkCreateFramebuffer(gpu->device, &frame, nullptr, &picture->frame), "Create framebuffer");
        return picture;
    }
    void layout(Program& program, std::span<const rhi::BindingSlot> slots, VkShaderStageFlags stage) const {
        program.gpu = gpu;
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        for (const auto& slot : slots)
            bindings.push_back({slot.slot, slot.slot >= firstWords ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER
                : slot.slot >= firstStore ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, stage, nullptr});
        VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        set.bindingCount = std::uint32_t(bindings.size());
        set.pBindings = bindings.data();
        check(vkCreateDescriptorSetLayout(gpu->device, &set, nullptr, &program.set), "Create set layout");
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = 1;
        info.pSetLayouts = &program.set;
        check(vkCreatePipelineLayout(gpu->device, &info, nullptr, &program.layout), "Create layout");
    }
    void build(NativeSurface& s) const {
        s.drop();
        VkSurfaceCapabilitiesKHR able{};
        check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu->gpu, s.surface, &able), "Ask the surface");
        s.extent = {able.currentExtent.width, able.currentExtent.height};
        if (!s.extent.width || !s.extent.height) return; // Nothing to show on. No swap chain can exist.
        VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        info.surface = s.surface;
        info.minImageCount = std::max(2u, able.minImageCount);
        info.imageFormat = format(s.surface);
        info.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        info.imageExtent = able.currentExtent;
        info.imageArrayLayers = 1;
        info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        info.preTransform = able.currentTransform;
        info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        info.clipped = VK_FALSE; // The copy of a hidden window must hold every pixel.
        check(vkCreateSwapchainKHR(gpu->device, &info, nullptr, &s.chain), "Create swap chain");
        std::uint32_t count = 0;
        check(vkGetSwapchainImagesKHR(gpu->device, s.chain, &count, nullptr), "Count pictures");
        s.images.resize(count);
        check(vkGetSwapchainImagesKHR(gpu->device, s.chain, &count, s.images.data()), "List pictures");
    }
    VkFormat format(VkSurfaceKHR surface) const {
        std::uint32_t count = 0;
        check(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu->gpu, surface, &count, nullptr), "Count surface formats");
        std::vector<VkSurfaceFormatKHR> formats(count);
        check(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu->gpu, surface, &count, formats.data()), "List surface formats");
        for (const auto& f : formats)
            if (f.format == color) return color;
        throw Unsupported("The surface does not take RGBA8");
    }

    struct Submission {
        std::uint64_t serial;
        std::shared_ptr<NativeCommands> list;
    };
    Owner gpu;
    std::deque<Submission> pending;
    std::uint64_t serial = 0, done = 0;
    mutable std::uint32_t kinds = ~0u; // Memory that takes a picture.
};
} // namespace

std::unique_ptr<Bench> Bench::open(Options options) { return std::make_unique<NativeBench>(options); }
} // namespace hardware
