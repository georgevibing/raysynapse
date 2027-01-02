// SPDX-License-Identifier: MIT
// These definitions take the place of the entry points in the Vulkan import library. Each one notes its arguments and
// passes them on to the loader.
#ifndef VK_USE_PLATFORM_WIN32_KHR
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <vulkan/vulkan.h>
#include "calls.hpp"
#include <bit>
#include <condition_variable>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace raysynapse::gpu::test::calls {
namespace {
using Kind = Event::Kind;
std::recursive_mutex mutex;
std::vector<Event> events;
struct Refusal { Call call; unsigned skip; VkResult code; unsigned times; };
std::pair<bool, Refusal> wanted{};
bool happened = false;
unsigned counted = 0;

struct Queue { VkDevice device{}; VkFence latest{}; VkSemaphore gate{}; std::uint64_t value = 0; bool held = false; };
// Another thread can open the queue while this one submits. `mutex` guards these three, and no call of Vulkan that can
// wait for the queue is made under it.
std::map<VkQueue, Queue> queues;
VkQueue latest{}, held{};

std::mutex compilers;
std::condition_variable compile;
bool compilersWait = false;
unsigned compilersHeld = 0;
const auto mainThread = std::this_thread::get_id();

std::uint64_t key(auto handle) { return std::bit_cast<std::uint64_t>(handle); }
void add(Kind kind, std::uint64_t object = 0, std::uint64_t a = 0, std::uint64_t b = 0, std::uint64_t owner = 0) {
    const std::lock_guard lock(mutex);
    events.push_back({kind, owner, object, a, b});
}
VkResult fails(Call call) {
    const std::lock_guard lock(mutex);
    const bool common = call == Call::create || call == Call::map || call == Call::begin || call == Call::close;
    counted += common;
    auto& [armed, refusal] = wanted;
    if (!armed || (refusal.call != call && !(refusal.call == Call::any && common))) return VK_SUCCESS;
    if (refusal.skip) return --refusal.skip, VK_SUCCESS;
    armed = --refusal.times;
    happened = true;
    return refusal.code ? refusal.code : VK_ERROR_OUT_OF_HOST_MEMORY;
}
template<class Function> Function exported(const char* name) {
    static const auto loader = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto function = loader ? GetProcAddress(loader, name) : nullptr;
    if (!function) throw std::runtime_error(std::string("Missing ") + name);
    return reinterpret_cast<Function>(reinterpret_cast<void*>(function));
}
#define NEXT(name) (static_cast<PFN_##name>([] { static const auto real = exported<PFN_##name>(#name); return real; }()))
void wait() {
    if (std::this_thread::get_id() == mainThread) return;
    std::unique_lock lock(compilers);
    ++compilersHeld;
    compile.wait(lock, [] { return !compilersWait; });
    --compilersHeld;
}
} // namespace

void refuse(Call call, unsigned skip, long code, unsigned times) {
    const std::lock_guard lock(mutex);
    wanted = {true, {call, skip, VkResult(code), times}};
    happened = false;
}
bool refused() {
    const std::lock_guard lock(mutex);
    wanted.first = false;
    return std::exchange(happened, false);
}
unsigned fallible() {
    const std::lock_guard lock(mutex);
    return std::exchange(counted, 0);
}
void hold() {
    const std::lock_guard lock(mutex);
    held = latest;
    auto& queue = queues.at(held);
    ++queue.value;
    queue.held = true;
}
void release() {
    // The signal can wake a thread that destroys this device. It waits for the lock before it does.
    const std::lock_guard lock(mutex);
    const auto it = queues.find(held);
    if (it == queues.end() || !it->second.held) return;
    it->second.held = false;
    const Queue& open = it->second;
    VkSemaphoreSignalInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
    info.semaphore = open.gate;
    info.value = open.value;
    reinterpret_cast<PFN_vkSignalSemaphoreKHR>(vkGetDeviceProcAddr(open.device, "vkSignalSemaphoreKHR"))(open.device, &info);
}
void forget() {
    release();
    const std::lock_guard lock(mutex);
    held = VK_NULL_HANDLE;
}
bool pending() {
    const std::lock_guard lock(mutex);
    const auto it = queues.find(held);
    return it != queues.end() && it->second.latest && NEXT(vkGetFenceStatus)(it->second.device, it->second.latest) == VK_NOT_READY;
}
void holdCompilers() {
    const std::lock_guard lock(compilers);
    compilersWait = true;
}
void releaseCompilers() {
    {
        const std::lock_guard lock(compilers);
        compilersWait = false;
    }
    compile.notify_all();
}
unsigned heldCompilers() {
    const std::lock_guard lock(compilers);
    return compilersHeld;
}
void mark(unsigned value) { add(Kind::mark, 0, value); }
std::vector<Event> take() {
    const std::lock_guard lock(mutex);
    return std::exchange(events, {});
}
void part(unsigned) {}
std::uint64_t device() {
    const std::lock_guard lock(mutex);
    return key(queues.at(latest).device);
}
void disturb(void* commands) {
    const auto list = static_cast<VkCommandBuffer>(commands);
    const VkViewport view{1, 1, 2, 2, 0, 1};
    const VkRect2D cut{{1, 1}, {2, 2}};
    vkCmdSetViewport(list, 0, 1, &view);
    vkCmdSetScissor(list, 0, 1, &cut);
}
Messages messages() { throw std::logic_error("The Vulkan layer writes its own log"); }
} // namespace raysynapse::gpu::test::calls

using namespace raysynapse::gpu::test::calls;
#define VK extern "C" VKAPI_ATTR
#define CALL VKAPI_CALL

VK VkResult CALL vkCreateDevice(VkPhysicalDevice gpu, const VkDeviceCreateInfo* info, const VkAllocationCallbacks* a, VkDevice* out) {
    // A gate that the processor opens later needs a timeline semaphore. Nothing else about the device changes.
    std::vector<const char*> names(info->ppEnabledExtensionNames, info->ppEnabledExtensionNames + info->enabledExtensionCount);
    names.push_back(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
    timeline.pNext = const_cast<void*>(info->pNext);
    timeline.timelineSemaphore = VK_TRUE;
    auto changed = *info;
    changed.pNext = &timeline;
    changed.enabledExtensionCount = std::uint32_t(names.size());
    changed.ppEnabledExtensionNames = names.data();
    return NEXT(vkCreateDevice)(gpu, &changed, a, out);
}
VK void CALL vkGetDeviceQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue* out) {
    NEXT(vkGetDeviceQueue)(device, family, index, out);
    const std::lock_guard lock(mutex);
    auto& queue = queues[*out];
    if (queue.gate) return;
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    const VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};
    queue = {device};
    NEXT(vkCreateSemaphore)(device, &semaphore, nullptr, &queue.gate);
}
VK void CALL vkDestroyDevice(VkDevice device, const VkAllocationCallbacks* a) {
    {
        const std::lock_guard lock(mutex);
        std::erase_if(queues, [&](const auto& entry) {
            if (entry.second.device != device) return false;
            vkDestroySemaphore(device, entry.second.gate, nullptr);
            return true;
        });
    }
    NEXT(vkDestroyDevice)(device, a);
}

// ---- Resources.
VK VkResult CALL vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* a, VkDeviceMemory* out) {
    const auto code = fails(Call::create);
    return code ? code : NEXT(vkAllocateMemory)(device, info, a, out);
}
VK VkResult CALL vkMapMemory(VkDevice device, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize size, VkMemoryMapFlags flags, void** out) {
    const auto code = fails(Call::map);
    return code ? code : NEXT(vkMapMemory)(device, memory, offset, size, flags, out);
}
VK VkResult CALL vkCreateDescriptorPool(VkDevice device, const VkDescriptorPoolCreateInfo* info, const VkAllocationCallbacks* a, VkDescriptorPool* out) {
    const auto code = fails(Call::table);
    return code ? code : NEXT(vkCreateDescriptorPool)(device, info, a, out);
}
VK VkResult CALL vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo* info, const VkAllocationCallbacks* a, VkFramebuffer* out) {
    const auto code = fails(Call::table);
    return code ? code : NEXT(vkCreateFramebuffer)(device, info, a, out);
}
#define DESTROYS(name, Type) \
    VK void CALL name(VkDevice device, Type object, const VkAllocationCallbacks* a) { \
        if (object) add(Kind::destroy, key(object), 0, 0, key(device)); \
        NEXT(name)(device, object, a); \
    }
DESTROYS(vkDestroyBuffer, VkBuffer)
DESTROYS(vkDestroyImage, VkImage)
DESTROYS(vkDestroyImageView, VkImageView)
DESTROYS(vkFreeMemory, VkDeviceMemory)
DESTROYS(vkDestroyPipeline, VkPipeline)
DESTROYS(vkDestroyDescriptorPool, VkDescriptorPool)
DESTROYS(vkDestroyCommandPool, VkCommandPool)
DESTROYS(vkDestroyFramebuffer, VkFramebuffer)
VK void CALL vkUpdateDescriptorSets(VkDevice device, uint32_t count, const VkWriteDescriptorSet* writes, uint32_t copies, const VkCopyDescriptorSet* copy) {
    for (uint32_t i = 0; i < count; ++i) add(Kind::write, key(writes[i].dstSet), writes[i].dstBinding, 0, key(device));
    for (uint32_t i = 0; i < copies; ++i) add(Kind::write, key(copy[i].dstSet), copy[i].dstBinding, 0, key(device));
    NEXT(vkUpdateDescriptorSets)(device, count, writes, copies, copy);
}
VK VkResult CALL vkCreateGraphicsPipelines(VkDevice device, VkPipelineCache cache, uint32_t count, const VkGraphicsPipelineCreateInfo* infos, const VkAllocationCallbacks* a, VkPipeline* out) {
    wait();
    return NEXT(vkCreateGraphicsPipelines)(device, cache, count, infos, a, out);
}
VK VkResult CALL vkCreateComputePipelines(VkDevice device, VkPipelineCache cache, uint32_t count, const VkComputePipelineCreateInfo* infos, const VkAllocationCallbacks* a, VkPipeline* out) {
    wait();
    return NEXT(vkCreateComputePipelines)(device, cache, count, infos, a, out);
}

// ---- Commands.
VK VkResult CALL vkBeginCommandBuffer(VkCommandBuffer list, const VkCommandBufferBeginInfo* info) {
    const auto code = fails(Call::begin);
    return code ? code : NEXT(vkBeginCommandBuffer)(list, info);
}
VK VkResult CALL vkEndCommandBuffer(VkCommandBuffer list) {
    // The list ends either way, as with too little memory for its commands.
    const auto code = fails(Call::close), result = NEXT(vkEndCommandBuffer)(list);
    return code ? code : result;
}
VK void CALL vkCmdBindPipeline(VkCommandBuffer list, VkPipelineBindPoint point, VkPipeline pipeline) {
    if (point == VK_PIPELINE_BIND_POINT_GRAPHICS) add(Kind::state, 0, program);
    NEXT(vkCmdBindPipeline)(list, point, pipeline);
}
VK void CALL vkCmdSetViewport(VkCommandBuffer list, uint32_t first, uint32_t count, const VkViewport* views) {
    add(Kind::state, 0, viewport);
    NEXT(vkCmdSetViewport)(list, first, count, views);
}
VK void CALL vkCmdSetScissor(VkCommandBuffer list, uint32_t first, uint32_t count, const VkRect2D* cuts) {
    add(Kind::state, 0, scissor);
    NEXT(vkCmdSetScissor)(list, first, count, cuts);
}
VK void CALL vkCmdBindDescriptorSets(VkCommandBuffer list, VkPipelineBindPoint point, VkPipelineLayout pipelineLayout, uint32_t first, uint32_t count,
    const VkDescriptorSet* sets, uint32_t offsets, const uint32_t* offset) {
    if (point == VK_PIPELINE_BIND_POINT_GRAPHICS) add(Kind::state, 0, tables);
    for (uint32_t i = 0; i < count; ++i) add(Kind::bind, key(sets[i]));
    NEXT(vkCmdBindDescriptorSets)(list, point, pipelineLayout, first, count, sets, offsets, offset);
}
VK void CALL vkCmdBeginRenderPass(VkCommandBuffer list, const VkRenderPassBeginInfo* info, VkSubpassContents contents) {
    add(Kind::state, 0, target);
    NEXT(vkCmdBeginRenderPass)(list, info, contents);
}
VK void CALL vkCmdDraw(VkCommandBuffer list, uint32_t count, uint32_t instances, uint32_t first, uint32_t from) {
    add(Kind::draw, 0, count, instances);
    NEXT(vkCmdDraw)(list, count, instances, first, from);
}
VK void CALL vkCmdDrawIndexed(VkCommandBuffer list, uint32_t count, uint32_t instances, uint32_t first, int32_t base, uint32_t from) {
    add(Kind::draw, 0, count, instances);
    NEXT(vkCmdDrawIndexed)(list, count, instances, first, base, from);
}
VK void CALL vkCmdDispatch(VkCommandBuffer list, uint32_t x, uint32_t y, uint32_t z) {
    add(Kind::dispatch, 0, x, y);
    NEXT(vkCmdDispatch)(list, x, y, z);
}
VK void CALL vkCmdCopyBuffer(VkCommandBuffer list, VkBuffer from, VkBuffer to, uint32_t count, const VkBufferCopy* regions) {
    add(Kind::copy, key(to));
    NEXT(vkCmdCopyBuffer)(list, from, to, count, regions);
}
VK void CALL vkCmdCopyBufferToImage(VkCommandBuffer list, VkBuffer from, VkImage to, VkImageLayout use, uint32_t count, const VkBufferImageCopy* regions) {
    for (uint32_t i = 0; i < count; ++i) add(Kind::copy, key(to), std::uint64_t(regions[i].imageOffset.y), regions[i].imageExtent.height);
    NEXT(vkCmdCopyBufferToImage)(list, from, to, use, count, regions);
}

// ---- The queue.
VK VkResult CALL vkQueueSubmit(VkQueue handle, uint32_t count, const VkSubmitInfo* infos, VkFence fence) {
    Queue queue;
    {
        const std::lock_guard lock(mutex);
        latest = handle;
        queue = queues.at(handle);
    }
    if (const auto code = fails(Call::submit)) return code;
    auto info = count ? *infos : VkSubmitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    std::vector<VkSemaphore> waits(info.pWaitSemaphores, info.pWaitSemaphores + info.waitSemaphoreCount);
    std::vector<VkPipelineStageFlags> stages(info.pWaitDstStageMask, info.pWaitDstStageMask + info.waitSemaphoreCount);
    std::vector<std::uint64_t> values(waits.size()), signals(info.signalSemaphoreCount);
    VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO, info.pNext};
    if (queue.held) {
        waits.push_back(queue.gate);
        stages.push_back(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
        values.push_back(queue.value);
        timeline.waitSemaphoreValueCount = std::uint32_t(values.size());
        timeline.pWaitSemaphoreValues = values.data();
        timeline.signalSemaphoreValueCount = std::uint32_t(signals.size());
        timeline.pSignalSemaphoreValues = signals.data();
        info.pNext = &timeline;
        info.waitSemaphoreCount = std::uint32_t(waits.size());
        info.pWaitSemaphores = waits.data();
        info.pWaitDstStageMask = stages.data();
    }
    const auto result = NEXT(vkQueueSubmit)(handle, 1, &info, fence);
    if (result == VK_SUCCESS) {
        const std::lock_guard lock(mutex);
        queues.at(handle).latest = fence;
        add(Kind::submit, 0, info.commandBufferCount, 0, key(queue.device));
    }
    return result;
}
VK VkResult CALL vkAcquireNextImageKHR(VkDevice device, VkSwapchainKHR chain, uint64_t timeout, VkSemaphore semaphore, VkFence fence, uint32_t* index) {
    const auto code = fails(Call::acquire);
    return code ? code : NEXT(vkAcquireNextImageKHR)(device, chain, timeout, semaphore, fence, index);
}
VK VkResult CALL vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* info) {
    auto result = NEXT(vkQueuePresentKHR)(queue, info); // The image goes back either way.
    if (const auto code = fails(Call::present)) result = code;
    add(Kind::present, 0, std::uint64_t(std::uint32_t(result)));
    return result;
}
