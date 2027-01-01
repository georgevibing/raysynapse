// SPDX-License-Identifier: MIT
// These definitions take the place of the entry points in the Vulkan import library. Each one notes its
// arguments and passes them on to the loader.
#define VK_USE_PLATFORM_WIN32_KHR
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define NOMINMAX
#include <windows.h>
#include <vulkan/vulkan.h>
#include "witness.hpp"
#include <algorithm>
#include <bit>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

namespace hardware::witness {
namespace {
using Kind = Event::Kind;
std::vector<Event> events;
std::mutex creation; // For the calls that may come from several threads.
std::uint64_t issued = 0;
std::map<std::uint64_t, std::uint64_t> numbers;

struct Image { std::uint64_t number = 0; VkDeviceMemory memory{}; VkDeviceSize offset = 0, size = 0; bool used = false; };
std::map<VkImage, Image> images;
std::map<VkImageView, VkImage> views;
struct Pass { unsigned load, store; };
std::map<VkRenderPass, Pass> passes;
std::map<VkFramebuffer, VkImage> targets;
struct Binding { std::uint64_t object; Word word; };
std::map<VkDescriptorSet, std::map<std::uint32_t, Binding>> sets;
VkDescriptorSet current[2]{};
std::uint64_t vertices = 0, indices = 0;

VkDevice latest{};
struct Gate { VkSemaphore semaphore{}; std::uint64_t last = 0, opened = 0; };
std::map<VkDevice, Gate> gates;
std::map<VkQueue, VkDevice> queues;
bool holding = false;
VkDevice lost{};

std::uint64_t key(auto handle) { return std::bit_cast<std::uint64_t>(handle); }
Event& add(Kind kind, std::uint64_t object = 0) {
    auto& event = events.emplace_back();
    event.kind = kind;
    event.object = object;
    return event;
}
void addPipeline() {
    const std::scoped_lock lock(creation);
    add(Kind::pipeline);
}
std::uint64_t assign(auto handle) { return numbers[key(handle)] = ++issued; }
void use(std::uint64_t object, Word word) {
    auto& event = add(Kind::use, object);
    event.before = event.after = word;
}
Word word(VkImageLayout layout) {
    switch (layout) {
    case VK_IMAGE_LAYOUT_GENERAL: return Word::storage;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: return Word::sampled;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL: return Word::color;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL: return Word::copySource;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: return Word::copyTarget;
    case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR: return Word::present;
    default: return Word::none;
    }
}
Word word(VkAccessFlags access) {
    if (access & (VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT)) return Word::storage;
    if (access & VK_ACCESS_INDIRECT_COMMAND_READ_BIT) return Word::indirect;
    if (access & VK_ACCESS_TRANSFER_READ_BIT) return Word::copySource;
    if (access & VK_ACCESS_TRANSFER_WRITE_BIT) return Word::copyTarget;
    if (access & VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT) return Word::vertex;
    if (access & VK_ACCESS_INDEX_READ_BIT) return Word::index;
    if (access & (VK_ACCESS_HOST_READ_BIT | VK_ACCESS_HOST_WRITE_BIT)) return Word::host;
    return Word::none;
}
void useSet(unsigned kind) {
    if (!current[kind]) return;
    for (const auto& [slot, binding] : sets[current[kind]]) use(binding.object, binding.word);
    current[kind] = {};
}
void useGeometry() {
    useSet(1);
    if (vertices) use(vertices, Word::vertex);
    if (indices) use(indices, Word::index);
}

template<class Function> Function exported(const char* name) {
    static const auto loader = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto function = loader ? GetProcAddress(loader, name) : nullptr;
    if (!function) throw std::runtime_error(std::string("Missing ") + name);
    return reinterpret_cast<Function>(reinterpret_cast<void*>(function));
}
#define NEXT(name) (static_cast<PFN_##name>([] { static const auto real = exported<PFN_##name>(#name); return real; }()))

void openGate(VkDevice device, Gate& gate, std::uint64_t value) {
    if (value <= gate.opened) return;
    gate.opened = value;
    VkSemaphoreSignalInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
    info.semaphore = gate.semaphore;
    info.value = value;
    reinterpret_cast<PFN_vkSignalSemaphoreKHR>(vkGetDeviceProcAddr(device, "vkSignalSemaphoreKHR"))(device, &info);
}
} // namespace

void watch() {} // The linker already put these calls in place.
std::vector<Event> take() { return std::exchange(events, {}); }
void mark(unsigned value) { add(Kind::mark).x = value; }
std::uint64_t number(std::uint64_t native) {
    const auto it = numbers.find(native);
    return it == numbers.end() ? 0 : it->second;
}
void hold() { holding = true; }
void open(unsigned count) {
    if (count == ~0u) holding = false;
    for (auto& [device, gate] : gates)
        if (gate.semaphore) openGate(device, gate, count == ~0u ? gate.last : std::min(gate.last, gate.opened + count));
}
void lose() {
    if (!latest) throw std::runtime_error("No device to lose");
    lost = latest;
}
void renew() {}
bool ready() { return true; }
int messages() { return -1; } // The Khronos layer writes its own log.
} // namespace hardware::witness

using namespace hardware;
using namespace hardware::witness;
#define VK extern "C" VKAPI_ATTR
#define CALL VKAPI_CALL

VK VkResult CALL vkCreateDevice(VkPhysicalDevice gpu, const VkDeviceCreateInfo* info, const VkAllocationCallbacks* a, VkDevice* out) {
    // A gate that the CPU opens later needs a timeline semaphore. Nothing else about the device changes.
    std::vector<const char*> names(info->ppEnabledExtensionNames, info->ppEnabledExtensionNames + info->enabledExtensionCount);
    names.push_back(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
    timeline.pNext = const_cast<void*>(info->pNext);
    timeline.timelineSemaphore = VK_TRUE;
    auto changed = *info;
    changed.pNext = &timeline;
    changed.enabledExtensionCount = std::uint32_t(names.size());
    changed.ppEnabledExtensionNames = names.data();
    const auto result = NEXT(vkCreateDevice)(gpu, &changed, a, out);
    if (result != VK_SUCCESS) return result;
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    const VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
    return vkCreateSemaphore(*out, &semaphore, nullptr, &gates[*out].semaphore);
}
VK void CALL vkDestroyDevice(VkDevice device, const VkAllocationCallbacks* a) {
    if (device) vkDestroySemaphore(device, gates[device].semaphore, nullptr);
    gates.erase(device);
    std::erase_if(queues, [&](const auto& entry) { return entry.second == device; });
    if (lost == device) lost = {};
    if (latest == device) latest = {};
    NEXT(vkDestroyDevice)(device, a);
}
VK void CALL vkGetDeviceQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue* out) {
    NEXT(vkGetDeviceQueue)(device, family, index, out);
    queues[*out] = device;
}
VK VkResult CALL vkCreateBuffer(VkDevice device, const VkBufferCreateInfo* info, const VkAllocationCallbacks* a, VkBuffer* out) {
    const auto result = NEXT(vkCreateBuffer)(device, info, a, out);
    if (result == VK_SUCCESS) {
        auto& event = add(Kind::create, assign(*out));
        event.bytes = info->size;
        event.x = std::uint32_t(info->size);
        event.y = 1;
    }
    return result;
}
VK void CALL vkDestroyBuffer(VkDevice device, VkBuffer buffer, const VkAllocationCallbacks* a) {
    if (buffer) add(Kind::destroy, number(key(buffer)));
    NEXT(vkDestroyBuffer)(device, buffer, a);
}
VK VkResult CALL vkCreateImage(VkDevice device, const VkImageCreateInfo* info, const VkAllocationCallbacks* a, VkImage* out) {
    const auto result = NEXT(vkCreateImage)(device, info, a, out);
    if (result != VK_SUCCESS) return result;
    images[*out] = {assign(*out)};
    auto& event = add(Kind::create, images[*out].number);
    event.x = info->extent.width;
    event.y = info->extent.height;
    return result;
}
VK void CALL vkDestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks* a) {
    if (image) add(Kind::destroy, images[image].number);
    images.erase(image);
    NEXT(vkDestroyImage)(device, image, a);
}
VK VkResult CALL vkBindImageMemory(VkDevice device, VkImage image, VkDeviceMemory memory, VkDeviceSize offset) {
    VkMemoryRequirements need{};
    vkGetImageMemoryRequirements(device, image, &need);
    auto& entry = images[image];
    entry.memory = memory;
    entry.offset = offset;
    entry.size = need.size;
    return NEXT(vkBindImageMemory)(device, image, memory, offset);
}
VK VkResult CALL vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* a, VkDeviceMemory* out) {
    const auto result = NEXT(vkAllocateMemory)(device, info, a, out);
    if (result == VK_SUCCESS) add(Kind::allocate, assign(*out)).bytes = info->allocationSize;
    return result;
}
VK void CALL vkFreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* a) {
    if (memory) add(Kind::free, number(key(memory)));
    NEXT(vkFreeMemory)(device, memory, a);
}
VK VkResult CALL vkCreateImageView(VkDevice device, const VkImageViewCreateInfo* info, const VkAllocationCallbacks* a, VkImageView* out) {
    const auto result = NEXT(vkCreateImageView)(device, info, a, out);
    if (result == VK_SUCCESS) views[*out] = info->image;
    return result;
}
VK VkResult CALL vkCreateRenderPass(VkDevice device, const VkRenderPassCreateInfo* info, const VkAllocationCallbacks* a, VkRenderPass* out) {
    const auto result = NEXT(vkCreateRenderPass)(device, info, a, out);
    const auto& color = info->pAttachments[0];
    const std::scoped_lock lock(creation);
    if (result == VK_SUCCESS)
        passes[*out] = {color.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD ? 0u : color.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR ? 1u : 2u,
                        color.storeOp == VK_ATTACHMENT_STORE_OP_STORE ? 0u : 1u};
    return result;
}
VK VkResult CALL vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo* info, const VkAllocationCallbacks* a, VkFramebuffer* out) {
    const auto result = NEXT(vkCreateFramebuffer)(device, info, a, out);
    if (result == VK_SUCCESS) targets[*out] = views.at(info->pAttachments[0]);
    return result;
}
VK VkResult CALL vkCreateGraphicsPipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
    const VkGraphicsPipelineCreateInfo* infos, const VkAllocationCallbacks* a, VkPipeline* out) {
    addPipeline();
    return NEXT(vkCreateGraphicsPipelines)(device, cache, count, infos, a, out);
}
VK VkResult CALL vkCreateComputePipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
    const VkComputePipelineCreateInfo* infos, const VkAllocationCallbacks* a, VkPipeline* out) {
    addPipeline();
    return NEXT(vkCreateComputePipelines)(device, cache, count, infos, a, out);
}
VK void CALL vkUpdateDescriptorSets(VkDevice device, uint32_t count, const VkWriteDescriptorSet* writes, uint32_t copies, const VkCopyDescriptorSet* copy) {
    for (uint32_t i = 0; i < count; ++i) {
        const auto& write = writes[i];
        auto& slot = sets[write.dstSet][write.dstBinding];
        if (write.pBufferInfo) slot = {number(key(write.pBufferInfo->buffer)), Word::storage};
        else slot = {images[views.at(write.pImageInfo->imageView)].number,
                     write.descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE ? Word::storage : Word::sampled};
    }
    NEXT(vkUpdateDescriptorSets)(device, count, writes, copies, copy);
}
VK VkResult CALL vkAllocateDescriptorSets(VkDevice device, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* out) {
    const auto result = NEXT(vkAllocateDescriptorSets)(device, info, out);
    for (uint32_t i = 0; result == VK_SUCCESS && i < info->descriptorSetCount; ++i) sets[out[i]].clear();
    return result;
}
VK void CALL vkCmdBindDescriptorSets(VkCommandBuffer list, VkPipelineBindPoint point, VkPipelineLayout layout, uint32_t first,
    uint32_t count, const VkDescriptorSet* bound, uint32_t offsets, const uint32_t* offset) {
    current[point == VK_PIPELINE_BIND_POINT_GRAPHICS] = bound[0];
    NEXT(vkCmdBindDescriptorSets)(list, point, layout, first, count, bound, offsets, offset);
}
VK void CALL vkCmdPipelineBarrier(VkCommandBuffer list, VkPipelineStageFlags from, VkPipelineStageFlags to, VkDependencyFlags flags,
    uint32_t memories, const VkMemoryBarrier* memory, uint32_t buffers, const VkBufferMemoryBarrier* buffer, uint32_t count, const VkImageMemoryBarrier* image) {
    for (uint32_t i = 0; i < buffers; ++i) {
        auto& event = add(Kind::transition, number(key(buffer[i].buffer)));
        event.before = word(buffer[i].srcAccessMask);
        event.after = word(buffer[i].dstAccessMask);
        event.x = buffer[i].srcAccessMask;
        event.y = buffer[i].dstAccessMask;
        event.z = from;
    }
    for (uint32_t i = 0; i < count; ++i) {
        auto& next = images[image[i].image];
        auto& event = add(Kind::transition, next.number);
        event.before = word(image[i].oldLayout);
        event.after = word(image[i].newLayout);
        event.x = image[i].srcAccessMask;
        event.y = image[i].dstAccessMask;
        event.z = from;
        // Vulkan has no barrier of its own for shared memory. New contents over a used neighbour are one.
        if (image[i].oldLayout == VK_IMAGE_LAYOUT_UNDEFINED)
            for (const auto& [handle, other] : images)
                if (handle != image[i].image && other.used && other.memory && other.memory == next.memory &&
                    other.offset < next.offset + next.size && next.offset < other.offset + other.size) {
                    event.kind = Kind::alias;
                    event.other = other.number;
                }
        next.used = true;
    }
    NEXT(vkCmdPipelineBarrier)(list, from, to, flags, memories, memory, buffers, buffer, count, image);
}
VK void CALL vkCmdDispatch(VkCommandBuffer list, uint32_t x, uint32_t y, uint32_t z) {
    useSet(0);
    auto& event = add(Kind::dispatch);
    event.x = x; event.y = y; event.z = z;
    NEXT(vkCmdDispatch)(list, x, y, z);
}
VK void CALL vkCmdDispatchIndirect(VkCommandBuffer list, VkBuffer arguments, VkDeviceSize offset) {
    useSet(0);
    use(number(key(arguments)), Word::indirect);
    add(Kind::dispatchIndirect, number(key(arguments))).bytes = offset;
    NEXT(vkCmdDispatchIndirect)(list, arguments, offset);
}
VK void CALL vkCmdBeginRenderPass(VkCommandBuffer list, const VkRenderPassBeginInfo* info, VkSubpassContents contents) {
    auto& event = add(Kind::begin, images[targets.at(info->framebuffer)].number);
    event.before = event.after = Word::color;
    event.x = passes.at(info->renderPass).load;
    event.y = passes.at(info->renderPass).store;
    NEXT(vkCmdBeginRenderPass)(list, info, contents);
}
VK void CALL vkCmdEndRenderPass(VkCommandBuffer list) {
    add(Kind::end);
    NEXT(vkCmdEndRenderPass)(list);
}
VK void CALL vkCmdBindVertexBuffers(VkCommandBuffer list, uint32_t first, uint32_t count, const VkBuffer* buffers, const VkDeviceSize* offsets) {
    vertices = number(key(buffers[0]));
    NEXT(vkCmdBindVertexBuffers)(list, first, count, buffers, offsets);
}
VK void CALL vkCmdBindIndexBuffer(VkCommandBuffer list, VkBuffer buffer, VkDeviceSize offset, VkIndexType type) {
    indices = number(key(buffer));
    NEXT(vkCmdBindIndexBuffer)(list, buffer, offset, type);
}
VK void CALL vkCmdDraw(VkCommandBuffer list, uint32_t count, uint32_t instances, uint32_t first, uint32_t from) {
    vertices = indices = 0;
    useSet(1);
    auto& event = add(Kind::draw);
    event.x = count; event.y = instances;
    NEXT(vkCmdDraw)(list, count, instances, first, from);
}
VK void CALL vkCmdDrawIndexed(VkCommandBuffer list, uint32_t count, uint32_t instances, uint32_t first, int32_t base, uint32_t from) {
    useGeometry();
    auto& event = add(Kind::draw);
    event.x = count; event.y = instances;
    NEXT(vkCmdDrawIndexed)(list, count, instances, first, base, from);
}
VK void CALL vkCmdDrawIndexedIndirect(VkCommandBuffer list, VkBuffer arguments, VkDeviceSize offset, uint32_t count, uint32_t stride) {
    useGeometry();
    use(number(key(arguments)), Word::indirect);
    add(Kind::drawIndirect, number(key(arguments))).bytes = offset;
    NEXT(vkCmdDrawIndexedIndirect)(list, arguments, offset, count, stride);
}
VK void CALL vkCmdCopyBuffer(VkCommandBuffer list, VkBuffer from, VkBuffer to, uint32_t count, const VkBufferCopy* regions) {
    use(number(key(from)), Word::copySource);
    use(number(key(to)), Word::copyTarget);
    auto& event = add(Kind::copy, number(key(to)));
    event.other = number(key(from));
    event.bytes = regions->size;
    NEXT(vkCmdCopyBuffer)(list, from, to, count, regions);
}
VK void CALL vkCmdCopyImageToBuffer(VkCommandBuffer list, VkImage from, VkImageLayout layout, VkBuffer to, uint32_t count, const VkBufferImageCopy* regions) {
    use(images[from].number, Word::copySource);
    use(number(key(to)), Word::copyTarget);
    add(Kind::copy, number(key(to))).other = images[from].number;
    NEXT(vkCmdCopyImageToBuffer)(list, from, layout, to, count, regions);
}
VK void CALL vkCmdWriteTimestamp(VkCommandBuffer list, VkPipelineStageFlagBits stage, VkQueryPool pool, uint32_t index) {
    add(Kind::stamp).x = index;
    NEXT(vkCmdWriteTimestamp)(list, stage, pool, index);
}
VK void CALL vkCmdCopyQueryPoolResults(VkCommandBuffer list, VkQueryPool pool, uint32_t first, uint32_t count, VkBuffer to,
    VkDeviceSize offset, VkDeviceSize stride, VkQueryResultFlags flags) {
    add(Kind::resolve, number(key(to))).x = count;
    NEXT(vkCmdCopyQueryPoolResults)(list, pool, first, count, to, offset, stride, flags);
}
VK VkResult CALL vkQueueSubmit(VkQueue queue, uint32_t count, const VkSubmitInfo* infos, VkFence fence) {
    latest = queues.at(queue);
    if (lost == latest) return VK_ERROR_DEVICE_LOST;
    add(Kind::submit).x = count;
    if (!holding) return NEXT(vkQueueSubmit)(queue, count, infos, fence);
    auto& gate = gates.at(latest);
    std::vector<VkSemaphore> waits(infos->pWaitSemaphores, infos->pWaitSemaphores + infos->waitSemaphoreCount);
    std::vector<VkPipelineStageFlags> stages(infos->pWaitDstStageMask, infos->pWaitDstStageMask + infos->waitSemaphoreCount);
    waits.push_back(gate.semaphore);
    stages.push_back(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    std::vector<std::uint64_t> values(waits.size()), signals(infos->signalSemaphoreCount);
    values.back() = ++gate.last;
    VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, infos->pNext};
    timeline.waitSemaphoreValueCount = std::uint32_t(values.size());
    timeline.pWaitSemaphoreValues = values.data();
    timeline.signalSemaphoreValueCount = std::uint32_t(signals.size());
    timeline.pSignalSemaphoreValues = signals.data();
    auto held = *infos;
    held.pNext = &timeline;
    held.waitSemaphoreCount = std::uint32_t(waits.size());
    held.pWaitSemaphores = waits.data();
    held.pWaitDstStageMask = stages.data();
    return NEXT(vkQueueSubmit)(queue, 1, &held, fence);
}
VK VkResult CALL vkGetFenceStatus(VkDevice device, VkFence fence) {
    return device == lost ? VK_ERROR_DEVICE_LOST : NEXT(vkGetFenceStatus)(device, fence);
}
VK VkResult CALL vkWaitForFences(VkDevice device, uint32_t count, const VkFence* fences, VkBool32 all, uint64_t timeout) {
    if (device != lost) return NEXT(vkWaitForFences)(device, count, fences, all, timeout);
    // The device below is healthy. Let its work finish, so that the caller may tear it down after the loss.
    openGate(device, gates.at(device), gates.at(device).last);
    NEXT(vkWaitForFences)(device, count, fences, all, UINT64_MAX);
    return VK_ERROR_DEVICE_LOST;
}
VK VkResult CALL vkAcquireNextImageKHR(VkDevice device, VkSwapchainKHR chain, uint64_t timeout, VkSemaphore semaphore, VkFence fence, uint32_t* index) {
    const auto result = NEXT(vkAcquireNextImageKHR)(device, chain, timeout, semaphore, fence, index);
    add(Kind::acquire).x = std::uint32_t(result);
    return result;
}
VK VkResult CALL vkGetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR chain, uint32_t* count, VkImage* out) {
    const auto result = NEXT(vkGetSwapchainImagesKHR)(device, chain, count, out);
    for (uint32_t i = 0; out && i < *count; ++i) images[out[i]] = {assign(out[i])};
    return result;
}
VK VkResult CALL vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* info) {
    const auto result = NEXT(vkQueuePresentKHR)(queue, info);
    add(Kind::present).x = std::uint32_t(result);
    return result;
}
