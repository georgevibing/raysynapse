// SPDX-License-Identifier: MIT
// No Vulkan instance or real capture session is created.
#include "context.hpp"
#include "depth-profile.hpp"
#include "device-watch.hpp"
#include "graphics.hpp"
#include "page-order.hpp"
#include "pass-timing.hpp"
#include "raster-switch.hpp"
#include "surface.hpp"
#include "surface-transform.hpp"
#ifdef ENGINE_STUDIO_BENCHMARK
#include "studio-timer.hpp"
#endif
#include "../capture-tool.hpp"
#include "../lost-device.hpp"
#include "../output.hpp"
#include "../particles.hpp"
#include "../passes/visibility.hpp"
#include "../rhi/imports.hpp"
#include "geometry-memory.hpp"
#include "instance-upload.hpp"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
namespace gpu = engine::gpu;
using gpu::vk::Diagnostics;

void require(bool ok, const char* text) {
    if (!ok)
        throw std::runtime_error(text);
}

// Every staged program goes through this reader. A folder that lacks one is refused by name before any call of the device.
void missingPrograms() {
    const auto file = std::filesystem::temp_directory_path() / "engine-absent-ps.spv";
    const auto refused = [&](std::string_view reason) {
        try {
            (void)gpu::vk::shader(VK_NULL_HANDLE, file);
        } catch (const std::runtime_error& error) {
            const std::string_view text = error.what();
            return text.starts_with(reason) && text.contains("engine-absent-ps.spv");
        }
        return false;
    };
    std::filesystem::remove(file);
    require(refused("Missing or invalid Vulkan shader"), "A program that was not staged was not refused by name");
    std::ofstream(file, std::ios::binary) << "";
    require(refused("Missing or invalid Vulkan shader"), "An empty program was not refused by name");
    std::ofstream(file, std::ios::binary) << "Not SPIR-V, 24 bytes ...";
    require(refused("Could not read SPIR-V"), "A program of another format was not refused by name");
    std::filesystem::remove(file);
}

void submissionOwnership() {
    using namespace gpu::rhi;
    struct Queue {
        std::uint64_t serial = 41;
        std::uint64_t submittedSerial() const { return serial; }
    };
    enum Failure { none, ordinary, lost };
    struct SubmitError {};
    const auto check = [](bool queued, Failure failure) {
        constexpr Domain owner{1, 1};
        Queue queue;
        Lease<1> lease;
        lease.begin(owner);
        lease.retain(Import<Buffer>{{{owner, 0, 1}}, 77});
        lease.seal();
        lease.submitting();

        const auto submit = [&] {
            if (queued)
                ++queue.serial;
            if (failure == lost)
                throw gpu::DeviceLost(gpu::LostDevice{.reason = "Submission interrupted"});
            if (failure == ordinary)
                throw SubmitError{};
        };
        unsigned tick = 4;
        bool sorted = false, pending = true;
        const auto update = engine::device::particles::batchUpdate(8, tick, 2);
        const auto accept = [&](std::uint64_t serial, bool returned) {
            update.accepted(tick, pending, sorted);
            require(queued && returned == (failure == none), "Incorrect acceptance after submission");
            require(lease.submitted({owner, serial}), "Duplicate or invalid ticket");
        };
        const auto reject = [&] {
            require(!queued && failure == ordinary && lease.rejected(), "Unsafe release after submission");
        };
        Failure caught = none;
        try {
            gpu::vk::trackSubmission(queue, submit, accept, reject);
        } catch (const gpu::DeviceLost&) {
            caught = lost;
        } catch (const SubmitError&) {
            caught = ordinary;
        }
        require(tick == (queued ? 6u : 4u) && pending != queued && sorted == queued,
                "Particle clock disagreed with the accepted submission");
        require(caught == failure, "Changed or swallowed submission failure");
        if (queued) {
            require(lease.ticket().serial == 42 && !lease.rejected() && !lease.complete({owner, 41}) &&
                        lease.complete({owner, 42}),
                    "Queued resources must wait for the accepted ticket");
        } else if (failure == lost) {
            require(lease.state() == QueueState::uncertain && !lease.abandon() && lease.size() == 1,
                    "Device loss without a ticket must quarantine resources");
            lease.queueDestroyed(owner);
        }
        require(lease.state() == QueueState::idle && lease.size() == 0, "Submission prevented safe reuse");
    };
    check(true, none);
    for (auto failure : {ordinary, lost}) {
        check(false, failure);
        check(true, failure);
    }
}

void instanceUploads() {
    using Uploads = gpu::vk::InstanceUploads;
    Uploads pool;
    std::vector<std::byte> source(1u << 20, std::byte{1}), first(source.size()), second(source.size());
    {
        Uploads::Copy tiny(pool, first, std::span(source).first(256));
        Uploads::Copy shortRange(pool, std::span(first).first(256), source);
        Uploads::Copy needsFlush(pool, {}, source);
        require(!tiny.started() && !shortRange.started() && !needsFlush.started(), "Serial instance paths");
    }
    struct RecordingFailure {};
    try {
        Uploads::Copy abandoned(pool, first, source);
        require(abandoned.started(), "Start coherent instance upload");
        throw RecordingFailure{};
    } catch (const RecordingFailure&) {
        require(first == source, "Join instance upload after recording failure");
    }
    std::fill(source.begin(), source.end(), std::byte{2});
    Uploads::Copy retry(pool, second, source);
    retry.finish();
    retry.finish();
    require(second == source && first != source, "Reuse writer for another flight");
}

void geometryMemory() {
    constexpr auto coherent = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkPhysicalDeviceMemoryProperties memory{};
    memory.memoryHeapCount = 2;
    memory.memoryHeaps[0].size = 8192;
    memory.memoryHeaps[1].size = 4096;
    memory.memoryTypeCount = 3;
    memory.memoryTypes[0] = {coherent | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, 0};
    memory.memoryTypes[1] = {VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 1};
    memory.memoryTypes[2] = {coherent | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 1};
    const auto choose = [&](VkBufferUsageFlags usage, uint32_t mask = 7, VkDeviceSize size = 4096) {
        return gpu::vk::mappedGeometryType(memory, {size, 16, mask}, usage, 0);
    };
    constexpr auto vertex = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    require(choose(vertex) == 2 && choose(VK_BUFFER_USAGE_INDEX_BUFFER_BIT) == 2 &&
                choose(VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) == 2,
            "GPU inputs missed a coherent device heap");
    require(choose(VK_BUFFER_USAGE_TRANSFER_DST_BIT) == 0 &&
                choose(VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT) == 0,
            "Changed the readback heap");
    // What the processor writes for each frame: object boxes, their numbers, commands. A copy may read it.
    constexpr VkBufferUsageFlags written = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    require(choose(written) == 2 && choose(written | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT) == 2,
            "The graphics card fetches what the processor wrote from the memory of the computer");
    constexpr VkBufferUsageFlags block = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                         VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    constexpr auto cached = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    require((gpu::vk::mappedPreference(VK_BUFFER_USAGE_TRANSFER_DST_BIT) & cached) &&
                !(gpu::vk::mappedPreference(block) & cached) && !(gpu::vk::mappedPreference(vertex) & cached) &&
                !(gpu::vk::mappedPreference(written) & cached),
            "Only what comes back to the processor belongs in cached memory");
    require(choose(vertex, 3) == 0 && choose(vertex, 7, 4097) == 0, "Ignored memory mask or capacity");
    memory.memoryTypes[2].propertyFlags |= VK_MEMORY_PROPERTY_PROTECTED_BIT;
    require(choose(vertex) == 0, "Mapped protected memory");
    memory.memoryTypes[2].propertyFlags =
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    require(choose(vertex) == 0, "Changed the noncoherent fallback");
}

void surfaceOutput() {
    using gpu::Hdr;
    using gpu::vk::OutputCheck;
    OutputCheck check;
    for (unsigned frame = 1; frame < 30; ++frame) {
        check.rebuilt(true); // Out of date, minimized or rebuilt without losing the format.
        require(!check.due(Hdr::available, false) && !check.due(Hdr::available, true),
                "A target or a transient swapchain retry advanced the display check");
    }
    require(check.due(Hdr::available, true), "The regular display check missed frame 30");
    check.applied();
    for (bool window : {false, true}) {
        check.rebuilt(false); // The active FP16 format disappeared without a resize.
        require(check.due(Hdr::available, window), "Automatic SDR fallback waited for the timer");
        check.applied();
        require(!check.due(Hdr::available, true), "The format change was not acknowledged");
        check.rebuilt(false);
        require(check.due(Hdr::always, window), "A forced output could skip presentation indefinitely");
        require(check.due(Hdr::always, window), "Asking twice swallowed the outstanding format change");
        check.applied(); // The host chose SDR or the display recovered.
        require(!check.due(Hdr::off, window) && !check.due(Hdr::always, window),
                "Stable SDR or forced HDR repeatedly probed the display");
    }
}

void surfaceTransforms() {
    using gpu::vk::SurfaceTransform;
    constexpr auto identity = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    constexpr auto rotated = VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;
    constexpr auto suboptimal = VK_SUBOPTIMAL_KHR;
    constexpr VkExtent2D drawable{1280, 720};
    VkSurfaceCapabilitiesKHR caps{};
    caps.currentTransform = rotated;
    caps.currentExtent = drawable;
    caps.supportedTransforms = identity | rotated;
    caps.supportedUsageFlags = VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    SurfaceTransform transform;
    require(transform.rebuild(suboptimal), "Desktop suboptimal no longer recreates the swapchain");
    transform.created(identity, identity);
    require(transform.rebuild(suboptimal), "Unrotated surface skipped a rebuild");
    transform.created(rotated, rotated);
    require(transform.rebuild(suboptimal), "Pre-rotated surface skipped a rebuild");
    transform.created(rotated, identity);
    for (auto present : {VK_SUCCESS, suboptimal}) {
        require(!transform.rebuild(suboptimal) && !transform.rebuild(present) && transform.recheck(),
                "Acquire notice lost before the next frame");
        require(!transform.changed(caps, drawable) && !transform.recheck(),
                "Unchanged compositor rotation caused a rebuild loop");
    }
    require(!transform.rebuild(suboptimal) && transform.rebuild(VK_ERROR_OUT_OF_DATE_KHR) &&
                !transform.recheck(),
            "SUBOPTIMAL masked an out-of-date swapchain");
    require(!transform.rebuild(suboptimal) && transform.changed(caps, {720, 1280}),
            "Rotation masked an extent change");
    caps.currentTransform = VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
    require(!transform.rebuild(suboptimal) && transform.changed(caps, drawable),
            "A new transform with the same extent was ignored");
    transform.created(caps.currentTransform, identity);
    require(!transform.recheck() && !transform.rebuild(suboptimal) && !transform.changed(caps, drawable),
            "Rebuilt swapchain did not remember its new orientation");
    caps.supportedUsageFlags = 0;
    require(!transform.rebuild(suboptimal) && transform.changed(caps, drawable),
            "Surface lost blit support during rotation");
}

void depthProfiles() {
    using namespace gpu::vk;
    constexpr VkFormatFeatureFlags both =
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    constexpr auto one = VK_SAMPLE_COUNT_1_BIT, four = VK_SAMPLE_COUNT_4_BIT;
    const auto probe = [&](VkFormat format, VkImageUsageFlags usage) -> DepthSupport {
        if (usage == VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)
            return {VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT, one | four};
        if (format == VK_FORMAT_D32_SFLOAT)
            return {both, one};
        return {both, one | four};
    };
    require(chooseDepth({.samples = four}, probe) == VK_FORMAT_D32_SFLOAT,
            "An attachment-only camera unnecessarily required sampling");
    require(chooseDepth({sampledDepthUsage, one}, probe) == VK_FORMAT_D32_SFLOAT,
            "Did not prefer available D32 depth");
    require(chooseDepth({sampledDepthUsage, four}, probe) == VK_FORMAT_X8_D24_UNORM_PACK32,
            "Ignored exact sampled depth sample count or skipped D24");
    require(chooseDepth({sampledDepthUsage, four, true}, probe) == VK_FORMAT_UNDEFINED,
            "Silently reduced required D32 precision");
    const auto limited = [&](VkFormat format, VkImageUsageFlags) -> DepthSupport {
        if (format == VK_FORMAT_D32_SFLOAT)
            return {VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT, four};
        if (format == VK_FORMAT_X8_D24_UNORM_PACK32)
            return {}; // Unsupported combined usage.
        return {both, four};
    };
    require(chooseDepth({sampledDepthUsage, four}, limited) == VK_FORMAT_D16_UNORM,
            "Sampled depth ignored missing optimal-tiling features");
    constexpr auto copies = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    constexpr DepthProfile pages{sampledDepthUsage | copies, one, true};
    require(!pages.accepts({both | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT, one}) &&
                !pages.accepts({both | VK_FORMAT_FEATURE_TRANSFER_DST_BIT, one}) &&
                pages.accepts(
                    {both | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT, one}),
            "Shadow pages need both copy directions but no ordinary linear sampler");
}

VkExtensionProperties extension(const char* name) {
    VkExtensionProperties result{};
    std::snprintf(result.extensionName, sizeof(result.extensionName), "%s", name);
    return result;
}

void messages() {
    engine::render::Log log;
    log.pass([](const auto&) {});
    log.start();
    Diagnostics routes;
    std::vector<const char*> names{VK_EXT_DEBUG_UTILS_EXTENSION_NAME};
    const std::array offered{extension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME)};
    VkInstanceCreateInfo info{};
    routes.configure(true, false, offered, names, info);
    require(names.size() == 1 && info.enabledLayerCount == 1 &&
                std::string_view(*info.ppEnabledLayerNames) == Diagnostics::validation,
            "Missing layer or repeated debug extension");
    const auto* hook = static_cast<const VkDebugUtilsMessengerCreateInfoEXT*>(info.pNext);
    require(hook && hook->pfnUserCallback && hook->pUserData, "Validation has no callback");
    const auto send = [&](auto severity, const char* message,
                          VkDebugUtilsMessageTypeFlagsEXT type = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT) {
        VkDebugUtilsMessengerCallbackDataEXT event{};
        event.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CALLBACK_DATA_EXT;
        event.pMessage = message;
        require(hook->pfnUserCallback(severity, type, &event, hook->pUserData) == VK_FALSE,
                "Validation callback tried to abort a Vulkan call");
    };
    send(VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT, "a warning");
    send(VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT, "a layer of another product is gone",
         VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT);
    routes.inspect();
    send(VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT, "first fault");
    send(VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT, "second fault");
    const auto lines = log.last();
    require(lines.size() == 4 && lines[0].level == engine::render::LogLevel::warning &&
                lines[1].level == engine::render::LogLevel::warning && lines[2].level == engine::render::LogLevel::error &&
                lines[2].topic == "Vulkan" && lines[3].text == "second fault",
            "Validation messages did not reach render::Log");
    bool raised = false;
    try {
        routes.inspect();
    } catch (const std::runtime_error& e) {
        raised = std::string_view(e.what()).find("first fault") != std::string_view::npos;
    }
    require(raised, "First validation error did not reach the caller");
    routes.inspect();
}

void features() {
    std::vector<const char*> names;
    VkInstanceCreateInfo info{};
    const auto debug = extension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    bool refused = false;
    try {
        Diagnostics without;
        without.configure(false, true, {&debug, 1}, names, info);
    } catch (const std::runtime_error&) {
        refused = true;
    }
    require(refused, "Silently disabled requested shader instrumentation");
#ifdef VK_EXT_validation_features
    Diagnostics with;
    const std::array all{debug, extension(VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME)};
    with.configure(false, true, all, names, info);
    const auto* settings = static_cast<const VkValidationFeaturesEXT*>(info.pNext);
    require(names.size() == 2 && info.enabledLayerCount == 1 && settings && settings->pNext &&
                settings->sType == VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT &&
                settings->enabledValidationFeatureCount == 2 &&
                settings->pEnabledValidationFeatures[0] == VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_EXT &&
                settings->pEnabledValidationFeatures[1] ==
                    VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_RESERVE_BINDING_SLOT_EXT,
            "Shader validation options or debug routing are missing");
#endif
}

std::string_view lastMarker;
VKAPI_ATTR void VKAPI_CALL recordLabel(VkCommandBuffer, const VkDebugUtilsLabelEXT* info) {
    if (info->sType == VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT)
        lastMarker = info->pLabelName;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL lookup(VkInstance, const char* name) {
    return std::string_view(name) == "vkCmdInsertDebugUtilsLabelEXT"
               ? std::bit_cast<PFN_vkVoidFunction>(&recordLabel)
               : nullptr;
}

void markers() {
    Diagnostics routes;
    std::vector<const char*> names;
    const auto debug = extension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    VkInstanceCreateInfo info{};
    routes.configure(false, false, {&debug, 1}, names, info);
    require(!info.enabledLayerCount && !info.pNext && names.size() == 1, "Labels enabled validation");
    routes.open(VK_NULL_HANDLE, lookup);
    routes.begin();
    routes.pass(VK_NULL_HANDLE, "abandoned");
    routes.begin();
    routes.pass(VK_NULL_HANDLE, "Depth");
    routes.pass(VK_NULL_HANDLE, "Resolve");
    require(lastMarker == "Resolve", "Missing Vulkan debug label");
    routes.submitted();
    routes.begin();
    routes.submitted(); // An upload or readback.
    gpu::LostDevice loss;
    routes.describe(loss);
    require(!loss.located && loss.waiting == std::vector<std::string>{"Depth", "Resolve"},
            "Unsubmitted passes or false GPU progress in the device loss report");
    routes.begin();
    for (unsigned i = 0; i < 300; ++i)
        routes.pass(VK_NULL_HANDLE, "Opaque");
    routes.submitted();
    routes.describe(loss);
    require(loss.waiting.size() == 256 && loss.waiting.front() == "Opaque", "Unbounded pass list");
    routes.close(VK_NULL_HANDLE);
}

// No Vulkan instance or graphics queue is needed. Inject real Vulkan
// status codes where a resize, capture or readback first sees the loss.
void deviceLoss() {
    struct Device {
        VkPhysicalDeviceProperties properties{};
        Diagnostics diagnostics;
        void describe(gpu::LostDevice& report) const { diagnostics.describe(report); }
    } device;
    std::snprintf(device.properties.deviceName, sizeof(device.properties.deviceName), "diagnostic GPU");
    for (const char* action : {"vkDeviceWaitIdle (resize)", "vkMapMemory (capture)", "vkGetFenceStatus"}) {
        gpu::vk::DeviceWatch watch(device);
        require(!watch.stopped() && !watch.report(), "Device loss escaped its pipeline");
        try {
            watch.run([&] { gpu::vk::check(VK_ERROR_OUT_OF_DEVICE_MEMORY, action); });
            throw std::logic_error("Allocation failure was swallowed");
        } catch (const gpu::vk::OutOfMemory&) {
        }
        try {
            watch.run([&] { gpu::vk::check(VK_ERROR_SURFACE_LOST_KHR, action); });
            throw std::logic_error("Surface failure was swallowed");
        } catch (const gpu::VulkanSurfaceLost&) {
        }
        require(!watch.stopped() && !watch.report(), "Non-device failure poisoned the pipeline");
        device.diagnostics.begin();
        device.diagnostics.pass(VK_NULL_HANDLE, "First frame");
        device.diagnostics.submitted();
        std::string first;
        try {
            watch.run([&] { gpu::vk::check(VK_ERROR_DEVICE_LOST, action); });
            throw std::logic_error("Missing failure outside draw");
        } catch (const gpu::DeviceLost& e) {
            const auto& lost = e.report();
            require(lost.adapter == device.properties.deviceName && lost.reason == "VK_ERROR_DEVICE_LOST" &&
                        lost.message.find(action) != std::string::npos && !lost.located &&
                        lost.waiting == std::vector<std::string>{"First frame"},
                    "The first non-draw failure lost the device or submitted passes");
            first = lost.json();
        }
        device.diagnostics.begin();
        device.diagnostics.pass(VK_NULL_HANDLE, "Later operation");
        device.diagnostics.submitted();
        watch.simulate();
        bool touched = false;
        try {
            watch.run([&] { touched = true; });
            throw std::logic_error("A later call reached the stopped device");
        } catch (const gpu::DeviceLost& e) {
            require(!touched && e.report().json() == first, "A later call changed the first loss");
        }
        try {
            watch.stop(gpu::DeviceLost(gpu::LostDevice{.reason = "another failure"}));
        } catch (const gpu::DeviceLost& e) {
            const auto saved = watch.report();
            require(saved && saved->json() == first && e.report().json() == first,
                    "Unwinding replaced the original failure");
        }
    }
    // A report from Context::verify already has the right device and
    // markers. Diagnostics for another call must not change its contents.
    gpu::vk::DeviceWatch identified(device);
    gpu::LostDevice original;
    original.adapter = "GPU from vkGetFenceStatus";
    original.reason = "VK_ERROR_DEVICE_LOST";
    original.waiting = {"Original frame"};
    try {
        identified.run([&] { throw gpu::DeviceLost(original); });
        throw std::logic_error("Lost an existing complete report");
    } catch (const gpu::DeviceLost& e) {
        const auto saved = identified.report();
        require(saved && saved->json() == original.json() && e.report().json() == original.json(),
                "The full report at the failure site must be preserved");
    }
    gpu::vk::DeviceWatch simulated(device);
    simulated.simulate();
    const auto saved = simulated.report();
    require(saved && saved->meaning.find("simulated") != std::string::npos,
            "The public loss simulation must also be persistent");
}

#ifdef ENGINE_STUDIO_BENCHMARK
void studioTimestamps() {
    using Timer = gpu::vk::StudioTimer;
    // The sequence crosses a short counter period. Optional timestamps
    // are interleaved with the four timing boundaries in submission order.
    const Timer::Order order{0, 1, 4, 7, 8, 2, 3, 5, 6};
    const Timer::Ticks ticks{250, 252, 253, 255, 0, 1, 3, 6, 8};
    const auto sample = Timer::measure(order, ticks, 255, 1e6, 18e6);
    require(sample.lightMs == 2 && sample.sceneMs == 8 && sample.resolveMs == 2 &&
                sample.gpuMs == 14 && sample.shadeMs == 4,
            "Vulkan studio timestamps lost the wrap, pre-light work or shadow passes");
    const auto absent = unsigned(Timer::count);
    const Timer::Order plain{0, 1, 2, 3, 4, absent, absent, absent, absent};
    const auto stock = Timer::measure(plain, ticks, 255, 1e6, 18e6);
    require(stock.gpuMs == 6 && stock.shadeMs == 0, "Absent studio passes accrued time");
    for (double window : {4e6, 256e6}) {
        try {
            (void)Timer::measure(order, ticks, 255, 1e6, window);
            throw std::logic_error("Accepted an impossible Vulkan studio counter interval");
        } catch (const std::runtime_error&) {
        }
    }
    auto broken = ticks;
    broken[3] = 252;
    try {
        (void)Timer::measure(order, broken, 255, 1e6, 18e6);
        throw std::logic_error("Accepted reversed Vulkan studio timestamps");
    } catch (const std::runtime_error&) {
    }
}
#endif

void surfaceLoss() {
    for (const char* call : {"vkAcquireNextImageKHR", "vkQueuePresentKHR"}) {
        try {
            gpu::vk::check(VK_ERROR_SURFACE_LOST_KHR, call);
            throw std::logic_error("Ignored Vulkan surface loss");
        } catch (const gpu::VulkanSurfaceLost& e) {
            require(std::string_view(e.what()).find(call) != std::string_view::npos,
                    "Surface loss must name the failed call");
        }
    }
    try {
        gpu::vk::check(VK_ERROR_DEVICE_LOST, "vkQueueSubmit");
        throw std::logic_error("Ignored a device loss");
    } catch (const gpu::DeviceLost&) {
    }
}

void capture() {
    for (unsigned count : {0u, 101u}) {
        try {
            (void)gpu::captureFrames("invalid", count);
            throw std::runtime_error("Accepted invalid frame count");
        } catch (const std::invalid_argument&) {
        }
    }
    const auto tool = gpu::prepareCapture();
    require(tool == gpu::captureTool() && tool != gpu::CaptureTool::pix, "Wrong Vulkan capture tool");
    if (tool == gpu::CaptureTool::none)
        for (const auto& result : {gpu::captureFrames({}), gpu::beginCapture({}), gpu::endCapture()})
            require(!result && result.file.empty() && result.text.find("RenderDoc") != std::string::npos,
                    "No Vulkan capture session needs actionable guidance");
}

// Only a refused allocation may count as missing memory.
void cullingMemory() {
    gpu::passes::visibility::MemoryWait wait;
    const auto attempt = [&](VkResult code) {
        wait.retry();
        return wait.reserve<gpu::vk::OutOfMemory>([&] { gpu::vk::fail(code, "Grow object lists", nullptr); });
    };
    for (const auto code : {VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_ERROR_OUT_OF_HOST_MEMORY})
        require(!attempt(code) && wait.next(), "Refused object lists must rest");
    for (const auto code : {VK_ERROR_DEVICE_LOST, VK_ERROR_VALIDATION_FAILED_EXT}) {
        bool lost = false, other = false;
        try {
            (void)attempt(code);
        } catch (const gpu::DeviceLost&) {
            lost = true;
        } catch (const std::runtime_error&) {
            other = true;
        }
        require(lost == (code == VK_ERROR_DEVICE_LOST) && other != lost && !wait.next(),
                "The object test hid an error other than missing memory");
    }
}

// When another try is due is tested in tests/passes/upscale-policy-tests.cpp.
void rasterSwitch() {
    using Reason = gpu::UpscaleReason;
    gpu::passes::temporal::SampleSwitch memory;
    gpu::upscaling::View view;
    unsigned tries = 0;
    const auto attempt = [&](auto&& failure) {
        ++view.edits;
        memory.ask({{384, 256}, view.edits});
        return gpu::vk::replaceRaster(memory, &view, [&] {
            ++tries;
            failure();
        });
    };
    const auto refused = [&](Reason reason, std::string_view detail) {
        const auto before = tries;
        const bool drew = gpu::vk::replaceRaster(memory, &view, [&] { ++tries; });
        return !drew && tries == before && view.state.reason == reason && view.state.detail == detail && !view.state.preparing;
    };
    require(!attempt([] { throw gpu::vk::OutOfMemory("test allocation"); }) && refused(Reason::memoryRefused, "test allocation"),
            "Accepted or repeated a profile without memory on the graphics card");
    require(!attempt([] { throw std::bad_alloc(); }) &&
                refused(Reason::memoryRefused, "Unable to allocate the requested Vulkan raster profile"),
            "Accepted or repeated a profile without memory");
    require(!attempt([] { throw std::runtime_error("program"); }) && refused(Reason::evaluationFailed, "program"),
            "Accepted or repeated a profile without its program");
    require(attempt([] {}) && tries == 4 && !memory.rests(), "The next request did not replace the profile");
    for (const auto code : {VK_ERROR_DEVICE_LOST, VK_ERROR_SURFACE_LOST_KHR}) {
        bool propagated = false;
        try {
            (void)attempt([&] { gpu::vk::fail(code, "switch", nullptr); });
        } catch (const gpu::DeviceLost&) {
            propagated = code == VK_ERROR_DEVICE_LOST;
        } catch (const gpu::VulkanSurfaceLost&) {
            propagated = code == VK_ERROR_SURFACE_LOST_KHR;
        }
        require(propagated, "An optional raster switch suppressed device or surface loss");
    }
    try {
        (void)gpu::vk::replaceRaster(memory, nullptr, [] { throw gpu::vk::OutOfMemory("required"); });
        throw std::logic_error("Required switches must report allocation failures");
    } catch (const gpu::vk::OutOfMemory&) {
    }
}

template <class Handle> Handle fakeHandle(std::uintptr_t value) noexcept {
    if constexpr (std::is_pointer_v<Handle>)
        return reinterpret_cast<Handle>(value);
    else
        return static_cast<Handle>(value);
}

void casterGroups() {
    gpu::vk::PageOrder order;
    engine::render::Scene scene;
    scene.materials.resize(4);
    scene.materials[0].doubleSided = true;
    scene.materials[1].shader = 1;
    scene.materials[3].shader = 1;
    std::vector<unsigned> source;
    for (unsigned i = 0; i < 80; ++i) {
        scene.draws.push_back({0, i % 4, i * 3, 3, {}, {}});
        if (i % 5)
            source.push_back(i);
    }
    const auto ids = std::span<const unsigned>(source);
    const auto result = order.group(ids, scene.draws, scene.materials, false);
    std::vector<unsigned> expected;
    for (unsigned material : {2u, 0u, 1u, 3u})
        for (auto id : ids)
            if (scene.draws[id].material == material)
                expected.push_back(id);
    require(std::ranges::equal(result, expected), "Shadow grouping lost a caster or changed a material run");
    require(order.group(ids.first(12), scene.draws, scene.materials, false).data() == ids.data(),
            "Small shadow pages must keep their input order");
    scene.draws[source.front()].material = 4;
    require(order.group(ids, scene.draws, scene.materials, false).data() == ids.data(),
            "Bad material must reach the checked encoder");
    source.back() = 80;
    scene.draws[source.front()].material = 0;
    require(order.group(ids, scene.draws, scene.materials, false).data() == ids.data(),
            "Bad draw must reach the checked encoder");
}

void drawBindings() {
    const auto p1 = fakeHandle<VkPipeline>(1);
    const auto p2 = fakeHandle<VkPipeline>(2);
    const auto lScene = fakeHandle<VkPipelineLayout>(10);
    const auto lLobe = fakeHandle<VkPipelineLayout>(20);
    const auto s0a = fakeHandle<VkDescriptorSet>(100);
    const auto s0b = fakeHandle<VkDescriptorSet>(101);
    const auto s1a = fakeHandle<VkDescriptorSet>(200);
    const auto s1b = fakeHandle<VkDescriptorSet>(201);
    const auto s2a = fakeHandle<VkDescriptorSet>(300);
    const auto b1 = fakeHandle<VkBuffer>(400);
    const auto b2 = fakeHandle<VkBuffer>(401);

    gpu::vk::DrawBindings pass;
    require(!pass.needPipeline(VK_NULL_HANDLE), "Null pipeline must never bind");
    require(pass.needPipeline(p1), "First pipeline in pass must bind");
    require(!pass.needPipeline(p1), "Consecutive identical pipeline must skip");
    require(!pass.needPipeline(VK_NULL_HANDLE), "Null pipeline must not clear cached state");
    require(!pass.needPipeline(p1), "Previous pipeline must stay cached after null");
    require(pass.needPipeline(p2), "Pipeline change (e.g. doubleSided or host shader) must rebind");
    require(pass.needPipeline(p1), "Returning to earlier pipeline must rebind");

    require(!pass.needSet0(VK_NULL_HANDLE, s0a), "Null layout must never bind set 0");
    require(!pass.needSet0(lScene, VK_NULL_HANDLE), "Null descriptor set must never bind set 0");
    require(pass.needSet0(lScene, s0a), "First set 0 must bind");
    require(!pass.needSet0(lScene, s0a), "Identical set 0 must skip");
    require(pass.needSet0(lScene, s0b), "Changed set 0 must rebind");

    require(pass.needSet2(lLobe, s2a), "First set 2 under lobe layout must bind");
    require(!pass.needSet2(lLobe, s2a), "Identical set 2 under same layout must skip");
    require(pass.needSet1(lScene, s1a), "Set 1 under scene layout must bind");
    require(!pass.needSet0(lScene, s0b), "Set 1 under matching layout must keep set 0");
    require(pass.needSet2(lLobe, s2a), "Set 1 under another layout must invalidate set 2");
    require(pass.needSet1(lLobe, s1a), "Set 1 under another layout must rebind");
    require(pass.needSet0(lScene, s0b), "Set 1 under another layout must invalidate set 0");
    require(pass.needSet1(lScene, s1b), "Set 0 under another layout must invalidate set 1");
    require(pass.needSet2(lScene, s2a), "Set 0 under another layout must invalidate set 2");
    require(!pass.needSet2(lScene, s2a), "Consecutive identical set 2 under scene layout must skip");

    require(!pass.needVertex1(VK_NULL_HANDLE, 0, 4), "Null vertex buffer must never bind");
    require(pass.needVertex1(b1, 0, 4), "First vertex slot 1 buffer must bind");
    require(!pass.needVertex1(b1, 0, 4), "Identical vertex slot 1 buffer, offset and stride must skip");
    require(pass.needVertex1(b1, 16, 4), "Changed vertex slot 1 offset must rebind");
    require(pass.needVertex1(b1, 16, 8), "Changed vertex slot 1 stride must rebind");
    require(!pass.needVertex1(b1, 16, 8), "Matching updated vertex slot 1 stride must skip");
    require(pass.needVertex1(b2, 16, 8), "Changed vertex slot 1 buffer must rebind");

    pass.reset();
    require(pass.needPipeline(p1), "Reset must clear cached pipeline");
    require(pass.needSet0(lScene, s0b), "Reset must clear cached set 0");
    require(pass.needSet1(lScene, s1b), "Reset must clear cached set 1");
    require(pass.needSet2(lScene, s2a), "Reset must clear cached set 2");
    require(pass.needVertex1(b2, 16, 8), "Reset must clear cached vertex slot 1");

    // Fresh pass scope must never inherit state from an earlier pass or view.
    gpu::vk::DrawBindings nextPass;
    require(nextPass.needPipeline(p1), "Fresh pass must bind pipeline even if previous pass ended on it");
    require(nextPass.needSet2(lScene, s2a), "Fresh pass must bind set 2 without global state");
    require(nextPass.needVertex1(b1, 0, 4), "Fresh pass must bind vertex slot 1 without global state");

    require(!gpu::vk::depthOnlyNeedsMaps(true, -1), "Stock depth-only pass does not read set 1 maps");
    require(gpu::vk::depthOnlyNeedsMaps(true, 0), "Host shader in depth-only pass may still read set 1 maps");
    require(gpu::vk::depthOnlyNeedsMaps(false, -1), "Shaded stock pass must bind set 1 maps");
}
} // namespace

int main() try {
    missingPrograms();
    submissionOwnership();
    surfaceTransforms();
    geometryMemory();
    instanceUploads();
    surfaceOutput();
    depthProfiles();
    messages();
    features();
    markers();
    surfaceLoss();
#ifdef ENGINE_STUDIO_BENCHMARK
    studioTimestamps();
#endif
    deviceLoss();
    rasterSwitch();
    cullingMemory();
    capture();
    casterGroups();
    drawBindings();
    std::puts("Vulkan diagnostic controls passed without a graphics device");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Vulkan diagnostic controls failed. %s\n", e.what());
    return 1;
}
