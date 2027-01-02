// SPDX-License-Identifier: MIT
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef VK_USE_PLATFORM_WIN32_KHR
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#endif

#include "context.hpp"
#include "pipeline-cache.hpp"
#include "surface.hpp"
#include "surface-transform.hpp"
#include "../device.hpp"
#include "../passes/output.hpp"
#include "../lost-device.hpp"
#include "../../render/console.hpp"
#if defined(_WIN32) && __has_include(<dxgi1_6.h>) && __has_include(<wrl/client.h>)
#define RAYSYNAPSE_VK_DISPLAY_PROBE
#include <dxgi1_6.h>
#include <wrl/client.h>
#endif
#include <algorithm>
#include <bit>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace raysynapse::gpu::vk {
[[noreturn]] void fail(VkResult result, const char* action, const char* adapter,
                       const Diagnostics* diagnostics) {
    if (result == VK_ERROR_DEVICE_LOST) {
        LostDevice lost;
        if (adapter)
            lost.adapter = adapter;
        lost.reason = "VK_ERROR_DEVICE_LOST";
        lost.meaning = "the Vulkan device stopped responding";
        lost.message = std::string(action) + " failed. Create a new device to continue";
        if (diagnostics)
            diagnostics->describe(lost);
        throw DeviceLost(std::move(lost));
    }
    const char* reason = "check the Vulkan driver and the requested features";
    switch (result) {
    case VK_ERROR_INCOMPATIBLE_DRIVER: reason = "install a Vulkan 1.1 driver"; break;
    case VK_ERROR_LAYER_NOT_PRESENT: reason = "install VK_LAYER_KHRONOS_validation or disable debug and debugShaders"; break;
    case VK_ERROR_EXTENSION_NOT_PRESENT: reason = "check the required Vulkan window and device extensions"; break;
    case VK_ERROR_SURFACE_LOST_KHR: reason = "the window surface was lost. Recreate the device on a live window"; break;
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: reason = "out of device memory"; break;
    case VK_ERROR_OUT_OF_HOST_MEMORY: reason = "out of host memory"; break;
    default: break;
    }
    auto message = std::string(action) + " failed (VkResult " + std::to_string(result) + "): " + reason;
    if (result == VK_ERROR_SURFACE_LOST_KHR)
        throw VulkanSurfaceLost(message);
    if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY)
        throw OutOfMemory(message);
    throw std::runtime_error(message);
}

namespace {
// The list can grow between Vulkan's count and fill calls.
template<class T, class Query>
std::vector<T> enumerate(const char* action, Query query) {
    for (unsigned attempt = 0;; ++attempt) {
        std::uint32_t count = 0;
        check(query(&count, static_cast<T*>(nullptr)), action);
        if (!count)
            return {};
        std::vector<T> items(count);
        const auto result = query(&count, items.data());
        if (result == VK_INCOMPLETE && attempt < 2)
            continue;
        check(result, action);
        items.resize(count);
        return items;
    }
}

bool hasExtension(VkPhysicalDevice physical, std::string_view name) {
    const auto extensions = enumerate<VkExtensionProperties>("vkEnumerateDeviceExtensionProperties",
        [&](auto count, auto data) { return vkEnumerateDeviceExtensionProperties(physical, nullptr, count, data); });
    return std::ranges::any_of(extensions, [name](const auto& entry) {
        return std::string_view(entry.extensionName) == name;
    });
}

// The source already holds display values. Blitting into an sRGB format would apply the transfer function twice.
constexpr auto linear = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr auto extended = VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT;
VkFormat surfaceFormat(VkPhysicalDevice physical, VkSurfaceKHR surface, bool scRgb = false) {
    VkFormatProperties format{};
    vkGetPhysicalDeviceFormatProperties(physical, scRgb ? linear : VK_FORMAT_R8G8B8A8_UNORM, &format);
    if (!(format.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT))
        return VK_FORMAT_UNDEFINED;
    const auto formats = enumerate<VkSurfaceFormatKHR>("vkGetPhysicalDeviceSurfaceFormatsKHR",
        [&](auto count, auto data) { return vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, count, data); });
    if (scRgb) {
        if (format.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT)
            for (const auto& offered : formats)
                if (offered.format == linear && offered.colorSpace == extended)
                    return linear;
        return VK_FORMAT_UNDEFINED;
    }
    for (const auto wanted : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM}) {
        vkGetPhysicalDeviceFormatProperties(physical, wanted, &format);
        if (!(format.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT))
            continue;
        for (const auto& offered : formats)
            if ((offered.format == wanted || offered.format == VK_FORMAT_UNDEFINED) &&
                offered.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
                return wanted;
    }
    return VK_FORMAT_UNDEFINED;
}

int preference(VkPhysicalDeviceType type, const Config& config) {
    if (config.softwareAdapter)
        return type == VK_PHYSICAL_DEVICE_TYPE_CPU ? 1 : 0;
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return config.preferLowPower ? 2 : 3;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return config.preferLowPower ? 3 : 2;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 1;
    default: return 0;
    }
}
} // namespace

// Vulkan surface formats say what the compositor accepts, not whether the
// display is in HDR mode. Only a native HWND identifies a monitor here.
// Keep DXGI optional, including at link time. Never retain a host callback's user pointer.
struct Context::Monitor {
    SurfaceTransform transform;
    static constexpr detail::DisplayProbe unknown{.reason = "The host surface does not report an active HDR display"};
#ifdef RAYSYNAPSE_VK_DISPLAY_PROBE
    HWND window{};
    HMODULE library{};
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    Microsoft::WRL::ComPtr<IDXGIOutput6> output;
    HMONITOR last{};

    ~Monitor() {
        output.Reset();
        factory.Reset();
        if (library)
            FreeLibrary(library);
    }
    detail::DisplayProbe read() noexcept {
        static constexpr detail::DisplayProbe unlisted{.reason = "Windows could not list the displays", .failed = true};
        const auto target = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        if (!factory || !factory->IsCurrent()) {
            output.Reset();
            factory.Reset();
            if (!library)
                library = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!library)
                return unlisted;
            const auto create = std::bit_cast<decltype(&CreateDXGIFactory1)>(
                GetProcAddress(library, "CreateDXGIFactory1"));
            if (!create || FAILED(create(IID_PPV_ARGS(&factory))))
                return unlisted;
        }
        if (!output || last != target) {
            output.Reset();
            for (UINT a = 0; !output; ++a) {
                Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
                if (FAILED(factory->EnumAdapters1(a, &adapter)))
                    return {.reason = "No display output was found", .failed = true};
                for (UINT i = 0;; ++i) {
                    Microsoft::WRL::ComPtr<IDXGIOutput> current;
                    if (FAILED(adapter->EnumOutputs(i, &current)))
                        break;
                    DXGI_OUTPUT_DESC desc{};
                    if (SUCCEEDED(current->GetDesc(&desc)) && desc.Monitor == target &&
                        SUCCEEDED(current.As(&output))) {
                        last = target;
                        break;
                    }
                }
            }
        }
        DXGI_OUTPUT_DESC1 desc{};
        if (FAILED(output->GetDesc1(&desc)) || !desc.AttachedToDesktop || desc.Monitor != target) {
            last = {}; // Look for the output again at the next check.
            return {.reason = "Windows could not describe the display", .failed = true};
        }
        const auto peak = desc.MaxLuminance > 0 && desc.MaxLuminance <= 10000 ? desc.MaxLuminance : 0.f;
        if (desc.ColorSpace != DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020)
            return {.peak = peak, .reason = "The display is not in HDR mode. Turn on Use HDR in Windows display settings"};
        return {.hdr = true, .peak = peak};
    }
#else
    detail::DisplayProbe read() noexcept { return unknown; }
#endif
};

void Context::createInstance(const Config& config) {
    std::vector<const char*> names;
    if (config.vulkanSurface || config.window)
        names.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
    if (config.vulkanSurface) {
        if (!config.vulkanSurface->create)
            throw std::invalid_argument("Config::vulkanSurface needs a create callback");
        for (const char* name : config.vulkanSurface->extensions) {
            if (!name || !*name)
                throw std::invalid_argument("Config::vulkanSurface contains an empty extension name");
            if (std::ranges::find(names, std::string_view(name)) == names.end())
                names.push_back(name);
        }
    } else if (config.window) {
#ifdef _WIN32
        names.push_back(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#else
        throw std::invalid_argument("Supply Config::vulkanSurface for a native window, or leave window null for offscreen rendering");
#endif
    }

    if (!names.empty()) {
        constexpr auto extra = VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME;
        colorSpaces = std::ranges::find(names, std::string_view(extra)) != names.end();
        if (!colorSpaces) {
            const auto extensions = enumerate<VkExtensionProperties>("vkEnumerateInstanceExtensionProperties",
                [](auto count, auto data) { return vkEnumerateInstanceExtensionProperties(nullptr, count, data); });
            for (const auto& entry : extensions)
                if (std::string_view(entry.extensionName) == extra) {
                    names.push_back(extra);
                    colorSpaces = true;
                    break;
                }
        }
    }

    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pEngineName = "RaySynapse";
    app.apiVersion = rays.version();
    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    if (config.debug || config.debugShaders || config.markPasses) {
        diagnostics = std::make_unique<Diagnostics>();
        const auto offered = [](const char* layer) {
            return enumerate<VkExtensionProperties>("vkEnumerateInstanceExtensionProperties",
                [layer](auto count, auto data) { return vkEnumerateInstanceExtensionProperties(layer, count, data); });
        };
        auto extensions = offered(nullptr);
        if (config.debug || config.debugShaders) {
            const auto more = offered(Diagnostics::validation);
            extensions.insert(extensions.end(), more.begin(), more.end());
        }
        diagnostics->configure(config.debug, config.debugShaders, extensions, names, info);
    }
    info.enabledExtensionCount = static_cast<std::uint32_t>(names.size());
    info.ppEnabledExtensionNames = names.data();
    // On failure Vulkan can leave its output parameter undefined. Only publish
    // successful creations to release(), including during constructor unwinding.
    VkInstance made{};
    check(vkCreateInstance(&info, nullptr, &made), "vkCreateInstance");
    instance = made;
    if (diagnostics)
        diagnostics->open(instance);
    if (config.vulkanSurface) {
        destroySurface = config.vulkanSurface->destroy;
        surface = config.vulkanSurface->create(instance, config.vulkanSurface->user);
        if (!surface)
            throw std::runtime_error("Config::vulkanSurface could not create the window surface");
#ifdef __ANDROID__
        // Android platform headers are optional for callback-based hosts.
        if (std::ranges::find(names, std::string_view{"VK_KHR_android_surface"}) != names.end())
            monitor = std::make_unique<Monitor>();
#endif
    }
#ifdef _WIN32
    else if (config.window) {
        VkWin32SurfaceCreateInfoKHR window{};
        window.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
        window.hwnd = static_cast<HWND>(config.window);
        window.hinstance = GetModuleHandleW(nullptr);
        VkSurfaceKHR native{};
        check(vkCreateWin32SurfaceKHR(instance, &window, nullptr, &native), "vkCreateWin32SurfaceKHR");
        surface = native;
#ifdef RAYSYNAPSE_VK_DISPLAY_PROBE
        monitor = std::make_unique<Monitor>();
        monitor->window = window.hwnd;
#endif
    }
#endif
}

void Context::createDevice(const Config& config) {
    const auto candidates = enumerate<VkPhysicalDevice>("vkEnumeratePhysicalDevices",
        [&](auto count, auto data) { return vkEnumeratePhysicalDevices(instance, count, data); });
    int best = 0;
    for (const auto candidate : candidates) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(candidate, &props);
        const int score = preference(props.deviceType, config);
        if (score <= best || props.apiVersion < VK_API_VERSION_1_1 || (surface && !hasExtension(candidate, VK_KHR_SWAPCHAIN_EXTENSION_NAME)))
            continue;
        std::uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, families.data());
        for (std::uint32_t index = 0; index < count; ++index) {
            if (!(families[index].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !(families[index].queueFlags & VK_QUEUE_COMPUTE_BIT))
                continue;
            if (surface) {
                VkBool32 supported = VK_FALSE;
                check(vkGetPhysicalDeviceSurfaceSupportKHR(candidate, index, surface, &supported),
                      "vkGetPhysicalDeviceSurfaceSupportKHR");
                if (!supported)
                    continue;
                VkSurfaceCapabilitiesKHR caps{};
                check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(candidate, surface, &caps),
                      "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
                if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) || surfaceFormat(candidate, surface) == VK_FORMAT_UNDEFINED)
                    break;
            }
            physical = candidate;
            properties = props;
            family = index;
            best = score;
            break;
        }
    }
    if (!physical) {
        const auto type = config.softwareAdapter ? "CPU adapter" : "GPU";
        throw std::runtime_error(std::string("No Vulkan 1.1 ") + type + " with a graphics and compute queue" +
            (surface ? " and support for presenting RGBA8/BGRA8 window blits" : ""));
    }

    VkPhysicalDeviceFeatures supported{};
    vkGetPhysicalDeviceFeatures(physical, &supported);
    features.independentBlend = supported.independentBlend;
    features.sampleRateShading = supported.sampleRateShading;
    features.shaderStorageImageExtendedFormats = supported.shaderStorageImageExtendedFormats;
    features.fragmentStoresAndAtomics = supported.fragmentStoresAndAtomics;
    if (config.debugShaders)
        features.vertexPipelineStoresAndAtomics = supported.vertexPipelineStoresAndAtomics;
    features.drawIndirectFirstInstance = supported.drawIndirectFirstInstance;
    features.multiDrawIndirect = supported.multiDrawIndirect;
    features.textureCompressionBC = supported.textureCompressionBC;
    features.textureCompressionASTC_LDR = supported.textureCompressionASTC_LDR;
    features.textureCompressionETC2 = supported.textureCompressionETC2;
    features.samplerAnisotropy = supported.samplerAnisotropy;
#ifdef VK_VERSION_1_2
    // On this software driver an anisotropic sampler fills holes in cutouts
    // during texture gathers. Its numeric driverVersion is just 1.
    constexpr std::uint32_t mesaVendor = 0x10005; // VK_VENDOR_ID_MESA is absent from early Vulkan 1.2 headers.
    if (features.samplerAnisotropy && properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU &&
        properties.apiVersion >= VK_API_VERSION_1_2 && properties.vendorID == mesaVendor &&
        std::string_view(properties.deviceName).starts_with("llvmpipe (")) {
        VkPhysicalDeviceDriverProperties driver{};
        driver.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
        VkPhysicalDeviceProperties2 details{};
        details.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        details.pNext = &driver;
        vkGetPhysicalDeviceProperties2(physical, &details);
        const std::string_view version(driver.driverInfo);
        if (std::string_view(driver.driverName) == "llvmpipe" &&
            (version == "Mesa 22.2.5" || version.starts_with("Mesa 22.2.5 ("))) {
            features.samplerAnisotropy = VK_FALSE;
            render::writeLog(render::LogLevel::warning, "Vulkan",
                             "Disabled anisotropic filtering on llvmpipe Mesa 22.2.5 to preserve cutout holes");
        }
    }
#endif
    if (features.samplerAnisotropy)
        anisotropy = std::min(16.f, properties.limits.maxSamplerAnisotropy);

    const float priority = 1;
    VkDeviceQueueCreateInfo queues{};
    queues.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queues.queueFamilyIndex = family;
    queues.queueCount = 1;
    queues.pQueuePriorities = &priority;
    const char* extensions[2]{};
    memoryBudget = hasExtension(physical, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    VkDeviceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queues;
    info.pEnabledFeatures = &features;
    if (surface)
        extensions[info.enabledExtensionCount++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    if (memoryBudget)
        extensions[info.enabledExtensionCount++] = VK_EXT_MEMORY_BUDGET_EXTENSION_NAME;
    info.ppEnabledExtensionNames = extensions;
    RayRequest query;
    auto requestedDevice = info;
    bool enabled = query.enable(rays, physical, requestedDevice);
#ifdef VK_EXT_extended_dynamic_state
    VkPhysicalDeviceExtendedDynamicStateFeaturesEXT dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_FEATURES_EXT;
    if (hasExtension(physical, VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 all{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &dynamic};
        vkGetPhysicalDeviceFeatures2(physical, &all);
    }
#endif
    VkDevice made{};
    const auto unsupported = [](VkResult result) {
        return result == VK_ERROR_FEATURE_NOT_PRESENT || result == VK_ERROR_EXTENSION_NOT_PRESENT;
    };
    const auto create = [&](const VkDeviceCreateInfo& request) {
#ifdef VK_EXT_extended_dynamic_state
        if (dynamic.extendedDynamicState) {
            // Prepend to either feature chain. Retry the same request without
            // dynamic stride before giving up any optional ray features.
            auto next = request;
            std::vector<const char*> names(request.ppEnabledExtensionNames,
                                           request.ppEnabledExtensionNames + request.enabledExtensionCount);
            names.push_back(VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME);
            next.ppEnabledExtensionNames = names.data();
            ++next.enabledExtensionCount;
            dynamic.pNext = const_cast<void*>(request.pNext);
            next.pNext = &dynamic;
            const auto result = vkCreateDevice(physical, &next, nullptr, &made);
            if (result == VK_SUCCESS) {
                bindVertices = reinterpret_cast<PFN_vkCmdBindVertexBuffers2EXT>(
                    vkGetDeviceProcAddr(made, "vkCmdBindVertexBuffers2EXT"));
                setDepthWrite = reinterpret_cast<PFN_vkCmdSetDepthWriteEnableEXT>(
                    vkGetDeviceProcAddr(made, "vkCmdSetDepthWriteEnableEXT"));
            }
            if (!unsupported(result))
                return result;
        }
#endif
        return vkCreateDevice(physical, &request, nullptr, &made);
    };
    auto result = create(requestedDevice);
    if (enabled && unsupported(result)) {
        enabled = false;
        result = create(info);
    }
    verify(result, "vkCreateDevice");
    device = made;
    rayQueries = enabled && rays.connect(device);
    vkGetDeviceQueue(device, family, 0, &queue);
}

bool Context::dynamicStride() const noexcept {
#ifdef VK_EXT_extended_dynamic_state
    return bindVertices != nullptr;
#else
    return false;
#endif
}

void Context::bindVertex(VkCommandBuffer cmd, uint32_t slot, VkBuffer buffer, VkDeviceSize offset,
                         VkDeviceSize stride) const {
#ifdef VK_EXT_extended_dynamic_state
    if (splitLamps && dynamicStride()) {
        bindVertices(cmd, slot, 1, &buffer, &offset, nullptr, &stride);
        return;
    }
#else
    (void)stride;
#endif
    vkCmdBindVertexBuffers(cmd, slot, 1, &buffer, &offset);
}

Context::Context(const Config& config, bool requestRays) : requested{config.width, config.height}, vsync(config.vsync) {
    reserved = std::uint64_t(config.reservedMiB) << 20;
    rays.requested = requestRays;
    try {
        if (config.trackMemory) memory.emplace();
        createInstance(config);
        createDevice(config);
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.queueFamilyIndex = family;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        VkFenceCreateInfo fence{};
        fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        VkSemaphoreCreateInfo semaphore{};
        semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        for (auto& flight : flights) {
            VkCommandPool made{};
            verify(vkCreateCommandPool(device, &poolInfo, nullptr, &made), "vkCreateCommandPool");
            flight.pool = made;
            VkCommandBufferAllocateInfo allocation{};
            allocation.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            allocation.commandPool = flight.pool;
            allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocation.commandBufferCount = 1;
            verify(vkAllocateCommandBuffers(device, &allocation, &flight.commands), "vkAllocateCommandBuffers");
            VkFence signal{};
            verify(vkCreateFence(device, &fence, nullptr, &signal), "vkCreateFence");
            flight.completed = signal;
            if (surface) {
                VkSemaphore acquire{};
                verify(vkCreateSemaphore(device, &semaphore, nullptr, &acquire), "vkCreateSemaphore (acquire)");
                flight.available = acquire;
            }
        }
        if (surface)
            rebuild();
        if (diagnostics)
            diagnostics->inspect();
        pipelines = PipelineCache::open(device, properties);
    } catch (...) {
        release();
        throw;
    }
}

Context::~Context() { release(); }

VkPipelineCache Context::pipelineCache() const noexcept {
    return pipelines ? pipelines->use() : VK_NULL_HANDLE;
}

void Context::releaseSwapchain() noexcept {
    for (auto signal : ready)
        vkDestroySemaphore(device, signal, nullptr);
    ready.clear();
    images.clear();
    if (swapchain)
        vkDestroySwapchainKHR(device, swapchain, nullptr);
    swapchain = VK_NULL_HANDLE;
}

void Context::release() noexcept {
    if (device) {
        const auto idle = vkDeviceWaitIdle(device);
        if (pipelines && idle == VK_SUCCESS)
            pipelines->save(properties);
        pipelines.reset();
        releaseSwapchain();
        for (auto& flight : flights) {
            vkDestroySemaphore(device, flight.available, nullptr);
            vkDestroyFence(device, flight.completed, nullptr);
            vkDestroyCommandPool(device, flight.pool, nullptr);
            flight = {};
        }
        vkDestroyDevice(device, nullptr);
    }
    if (surface) {
        if (destroySurface)
            destroySurface(instance, surface);
        else
            vkDestroySurfaceKHR(instance, surface, nullptr);
    }
    if (instance) {
        if (diagnostics)
            diagnostics->close(instance);
        vkDestroyInstance(instance, nullptr);
    }
}

void Context::resize(std::uint32_t width, std::uint32_t height) {
    if (!surface || (!dirty && requested.width == width && requested.height == height))
        return;
    if (acquired != UINT32_MAX)
        throw std::logic_error("Submit the acquired Vulkan image before resizing");
    requested = {width, height};
    outputCheck.rebuilt(rebuild());
}

bool OutputCheck::due(Hdr mode, bool window) noexcept {
    // Include a first renderTo after format loss. A rejected forced request
    // must leave the batch closed so the caller can still select SDR.
    return passes::output::checkDisplay(mode, window, checks, lost);
}

OutputState Context::evaluate(const Output& request, const OutputState& current) {
    if (acquired != UINT32_MAX)
        throw std::logic_error("Submit the acquired Vulkan image before changing output");
    detail::validateOutput(request);
    detail::DisplayProbe found{.reason = "An offscreen display has no monitor"};
    if (surface && request.hdr != Hdr::off)
        found = monitor ? monitor->read() : Monitor::unknown;
    const auto choose = [&](bool ready) {
        return passes::output::state(request, found, current, ready,
                                     {"R16G16B16A16_SFLOAT scRGB (linear Rec.709, 1 = 80 nits)", "Vulkan RGBA8 SDR"});
    };
    auto next = choose(true);
    if (surface && next.hdr && (!colorSpaces || surfaceFormat(physical, surface, true) != linear))
        next = choose(false);
    const auto previous = scRgb;
    try {
        scRgb = next.hdr;
        if (surface && (scRgb != previous || dirty) && !rebuild()) {
            next = choose(false);
            scRgb = next.hdr;
            rebuild();
        }
        return next;
    } catch (...) {
        scRgb = previous;
        dirty = true;
        throw;
    }
}

// False means the selected linear format was lost. Skip presentation until
// evaluate can coordinate the renderer and swapchain. Never blit scRGB to SDR.
bool Context::rebuild() {
    dirty = true;
    if (!requested.width || !requested.height)
        return true;
    VkSurfaceCapabilitiesKHR caps{};
    verify(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps), "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    // A minimized window can have no drawable extent. Keep the last swapchain until it returns.
    if (!caps.maxImageExtent.width || !caps.maxImageExtent.height)
        return true;
    auto size = caps.currentExtent;
    if (size.width == UINT32_MAX) {
        size.width = std::clamp(requested.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        size.height = std::clamp(requested.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (!size.width || !size.height)
        return true;
    const auto format = surfaceFormat(physical, surface, scRgb);
    if (scRgb && format == VK_FORMAT_UNDEFINED)
        return false;
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) || format == VK_FORMAT_UNDEFINED)
        throw std::runtime_error("The Vulkan surface cannot receive RGBA8 or BGRA8 window blits");

    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = surface;
    const std::uint32_t wanted =
        caps.minImageCount < UINT32_MAX ? caps.minImageCount + 1u : caps.minImageCount;
    info.minImageCount = std::max(wanted, 3u);
    if (caps.maxImageCount)
        info.minImageCount = std::min(info.minImageCount, caps.maxImageCount);
    info.imageExtent = size;
    info.imageFormat = format;
    info.imageColorSpace = scRgb ? extended : VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
        ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
    for (const auto alpha : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
                             VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR})
        if (caps.supportedCompositeAlpha & alpha) {
            info.compositeAlpha = alpha;
            break;
        }
    info.clipped = VK_TRUE;
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync) {
        const auto modes = enumerate<VkPresentModeKHR>("vkGetPhysicalDeviceSurfacePresentModesKHR",
            [&](auto count, auto data) { return vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, count, data); });
        if (std::ranges::find(modes, VK_PRESENT_MODE_IMMEDIATE_KHR) != modes.end())
            info.presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
        else if (std::ranges::find(modes, VK_PRESENT_MODE_MAILBOX_KHR) != modes.end())
            info.presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
    }

    const bool resetSemaphores =
        std::ranges::any_of(flights, [](const Flight& flight) { return flight.semaphoreDirty; });
    if (swapchain || resetSemaphores) {
        wait();
        verify(vkDeviceWaitIdle(device), "vkDeviceWaitIdle (resize)");
    }
    if (resetSemaphores) {
        VkSemaphoreCreateInfo semaphore{};
        semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        for (auto& flight : flights) {
            if (!flight.semaphoreDirty)
                continue;
            vkDestroySemaphore(device, flight.available, nullptr);
            flight.available = VK_NULL_HANDLE;
            VkSemaphore acquire = VK_NULL_HANDLE;
            verify(vkCreateSemaphore(device, &semaphore, nullptr, &acquire), "vkCreateSemaphore (acquire)");
            flight.available = acquire;
            flight.semaphoreDirty = false;
        }
    }
    info.oldSwapchain = swapchain;
    VkSwapchainKHR next = VK_NULL_HANDLE;
    const auto result = vkCreateSwapchainKHR(device, &info, nullptr, &next);
    // Vulkan retires the old swapchain even if creation fails.
    releaseSwapchain();
    if (result == VK_ERROR_OUT_OF_DATE_KHR)
        return true;
    if (scRgb && (result == VK_ERROR_FORMAT_NOT_SUPPORTED || result == VK_ERROR_INITIALIZATION_FAILED))
        return false;
    verify(result, "vkCreateSwapchainKHR");
    swapchain = next;
    drawable = size;
    images = enumerate<VkImage>("vkGetSwapchainImagesKHR",
        [&](auto count, auto data) { return vkGetSwapchainImagesKHR(device, swapchain, count, data); });
    ready.reserve(images.size());
    VkSemaphoreCreateInfo semaphore{};
    semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    for (std::size_t i = 0; i < images.size(); ++i) {
        VkSemaphore signal = VK_NULL_HANDLE;
        verify(vkCreateSemaphore(device, &semaphore, nullptr, &signal), "vkCreateSemaphore (present)");
        ready.push_back(signal);
    }
#ifdef __ANDROID__
    if (monitor)
        monitor->transform.created(caps.currentTransform, info.preTransform);
#endif
    dirty = false;
    return true;
}

bool Context::finished(std::uint64_t serial) const {
    if (!serial)
        return true;
    for (const auto& flight : flights) {
        if (!flight.pending || flight.serial > serial)
            continue;
        const auto status = vkGetFenceStatus(device, flight.completed);
        if (status == VK_NOT_READY)
            return false;
        verify(status, "vkGetFenceStatus");
    }
    if (diagnostics)
        diagnostics->inspect();
    return true;
}

bool Context::finished() const {
    return finished(UINT64_MAX);
}

bool Context::inFlight() const noexcept {
    for (const auto& flight : flights)
        if (flight.pending)
            return true;
    return false;
}

void Context::wait(std::uint64_t serial) {
    if (!serial)
        return;
    std::array<VkFence, maxFlights> fences{};
    std::uint32_t count = 0;
    for (const auto& flight : flights)
        if (flight.pending && flight.serial <= serial)
            fences[count++] = flight.completed;
    if (count) {
        verify(vkWaitForFences(device, count, fences.data(), VK_TRUE, UINT64_MAX), "vkWaitForFences");
        for (auto& flight : flights)
            if (flight.pending && flight.serial <= serial)
                flight.pending = false;
    }
    if (diagnostics)
        diagnostics->inspect();
}

void Context::wait() {
    wait(UINT64_MAX);
}

void Context::waitSlot(unsigned slot) {
    if (slot >= maxFlights)
        throw std::out_of_range("Invalid Vulkan flight slot");
    auto& flight = flights[slot];
    if (flight.pending) {
        verify(vkWaitForFences(device, 1, &flight.completed, VK_TRUE, UINT64_MAX), "vkWaitForFences");
        flight.pending = false;
    }
    if (diagnostics)
        diagnostics->inspect();
}

VkCommandBuffer Context::beginSlot(unsigned slot) {
    if (slot >= maxFlights)
        throw std::out_of_range("Invalid Vulkan flight slot");
    if (acquired != UINT32_MAX)
        throw std::logic_error("Submit the acquired Vulkan image before beginning a new frame");
    waitSlot(slot);
    if (diagnostics)
        diagnostics->begin();
    // Discard any recording abandoned before acquisition, for example on a rejected draw.
    recording = false;
    active = slot;
    inserted = VK_NULL_HANDLE;
    auto& flight = flights[active];
    verify(vkResetCommandPool(device, flight.pool, 0), "vkResetCommandPool");
    VkCommandBufferBeginInfo info{};
    info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    verify(vkBeginCommandBuffer(flight.commands, &info), "vkBeginCommandBuffer");
    recording = true;
    return flight.commands;
}

void Context::reserveSplit() {
    auto& flight = flights[active];
    if (flight.spare)
        return;
    const VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr,
                                                  flight.pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkCommandBuffer continuation{};
    verify(vkAllocateCommandBuffers(device, &allocation, &continuation), "Allocate Vulkan continuation");
    flight.spare = continuation;
}

VkCommandBuffer Context::split(VkCommandBuffer middle) {
    auto& flight = flights[active];
    if (!recording || inserted || !middle || !flight.spare || acquired != UINT32_MAX)
        throw std::logic_error("Invalid Vulkan command buffer split");
    verify(vkEndCommandBuffer(flight.commands), "Finish Vulkan commands before shadow pages");
    const VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                         VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
    verify(vkBeginCommandBuffer(flight.spare, &info), "Begin Vulkan commands after shadow pages");
    std::swap(flight.commands, flight.spare);
    inserted = middle;
    return flight.commands;
}

VkCommandBuffer Context::begin() {
    if (acquired != UINT32_MAX)
        throw std::logic_error("Submit the acquired Vulkan image before beginning a new frame");
    wait();
    return beginSlot(0);
}

void Context::present(VkImage src, VkExtent2D extent) {
    if (!surface)
        return;
    if (!recording || acquired != UINT32_MAX)
        throw std::logic_error("Present once between Vulkan begin and submit");
    if (!src || !extent.width || !extent.height)
        throw std::invalid_argument("Vulkan presentation needs a nonempty source image");

    if (diagnostics)
        diagnostics->inspect(); // Fail before acquiring a presentation image.
    if (!dirty && monitor && monitor->transform.recheck()) {
        VkSurfaceCapabilitiesKHR caps{};
        verify(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps),
               "Recheck Vulkan surface orientation");
        dirty = monitor->transform.changed(caps, drawable);
    }
    auto& flight = flights[active];
    // A surface may change while rendering. Retry acquisition once. A minimized or
    // rapidly changing window must not hold up the game loop indefinitely.
    for (unsigned attempt = 0;; ++attempt) {
        if (dirty)
            outputCheck.rebuilt(rebuild());
        if (dirty)
            return;
        std::uint32_t index = 0;
        const auto result =
            vkAcquireNextImageKHR(device, swapchain, 1'000'000'000, flight.available, VK_NULL_HANDLE, &index);
        if (result == VK_TIMEOUT || result == VK_NOT_READY)
            return;
        if (result == VK_ERROR_OUT_OF_DATE_KHR) {
            dirty = true;
            if (attempt)
                return;
            continue;
        }
        if (result == VK_SUBOPTIMAL_KHR)
            dirty = !monitor || monitor->transform.rebuild(result);
        else
            verify(result, "vkAcquireNextImageKHR");
        acquired = index;
        break;
    }

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = images[acquired];
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(flight.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkImageBlit blit{};
    blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[1] = {static_cast<std::int32_t>(extent.width), static_cast<std::int32_t>(extent.height), 1};
    blit.dstOffsets[1] = {static_cast<std::int32_t>(drawable.width), static_cast<std::int32_t>(drawable.height), 1};
    vkCmdBlitImage(flight.commands, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, images[acquired], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1, &blit, VK_FILTER_NEAREST);

    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = 0;
    vkCmdPipelineBarrier(flight.commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
}

void Context::submit() {
    if (!recording)
        throw std::logic_error("Begin Vulkan command recording before submit");
    recording = false;
    const auto index = std::exchange(acquired, UINT32_MAX);
    auto& flight = flights[active];
    struct AcquireGuard {
        Context& ctx;
        Flight& slot;
        bool armed;
        ~AcquireGuard() noexcept {
            if (!armed)
                return;
            ctx.dirty = true;
            slot.semaphoreDirty = true;
        }
    } guard{*this, flight, index != UINT32_MAX};
    verify(vkEndCommandBuffer(flight.commands), "vkEndCommandBuffer");
    if (diagnostics && index == UINT32_MAX)
        diagnostics->inspect();
    VkSubmitInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    // The slot pool is reset only after its fence. The page recorder follows
    // the same rule for its independent pool, including abandoned frames.
    const VkCommandBuffer batch[]{flight.spare, inserted, flight.commands};
    info.commandBufferCount = inserted ? 3 : 1;
    info.pCommandBuffers = inserted ? batch : &flight.commands;
    const VkPipelineStageFlags transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
    if (index != UINT32_MAX) {
        info.waitSemaphoreCount = 1;
        info.pWaitSemaphores = &flight.available;
        info.pWaitDstStageMask = &transfer;
        info.signalSemaphoreCount = 1;
        info.pSignalSemaphores = &ready[index];
    }
    verify(vkResetFences(device, 1, &flight.completed), "vkResetFences");
    if (diagnostics)
        diagnostics->submitted();
    verify(vkQueueSubmit(queue, 1, &info, flight.completed), "vkQueueSubmit");
    guard.armed = false;
    flight.serial = lastSerial = nextSerial++;
    flight.pending = true;
    if (index != UINT32_MAX) {
        VkPresentInfoKHR presentInfo{};
        presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        presentInfo.waitSemaphoreCount = 1;
        presentInfo.pWaitSemaphores = &ready[index];
        presentInfo.swapchainCount = 1;
        presentInfo.pSwapchains = &swapchain;
        presentInfo.pImageIndices = &index;
        const auto result = vkQueuePresentKHR(queue, &presentInfo);
        if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR)
            ++presented;
        if (result == VK_SUBOPTIMAL_KHR || result == VK_ERROR_OUT_OF_DATE_KHR)
            dirty = dirty || !monitor || monitor->transform.rebuild(result);
        else
            verify(result, "vkQueuePresentKHR");
    }
    if (diagnostics && diagnostics->faulted())
        wait(); // Do not unwind a transient upload while its buffers are in use.
}
std::optional<std::uint64_t> Context::headroom() const noexcept {
    const auto local = localMemory();
    return local ? std::optional(local->budget - std::min(local->budget, local->used)) : std::nullopt;
}
std::optional<Context::LocalMemory> Context::localMemory() const noexcept {
    if (!memoryBudget)
        return std::nullopt;
    VkPhysicalDeviceMemoryBudgetPropertiesEXT usage{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
    VkPhysicalDeviceMemoryProperties2 heaps{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2, &usage};
    vkGetPhysicalDeviceMemoryProperties2(physical, &heaps);
    // Heaps are not interchangeable. Use the largest local heap, including
    // shared device-local memory on unified-memory systems.
    std::optional<LocalMemory> local;
    VkDeviceSize largest = 0;
    for (unsigned i = 0; i < heaps.memoryProperties.memoryHeapCount; ++i) {
        const auto& heap = heaps.memoryProperties.memoryHeaps[i];
        if ((heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) && heap.size > largest && usage.heapBudget[i]) {
            largest = heap.size;
            local = {usage.heapBudget[i], usage.heapUsage[i] + reserved};
        }
    }
    return local;
}
} // namespace raysynapse::gpu::vk
