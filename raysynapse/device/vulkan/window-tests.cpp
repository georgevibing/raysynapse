// SPDX-License-Identifier: MIT
// Hidden Win32 WSI test. The PNGs are the source of each blit. Count accepted
// presents separately so an offscreen-only renderer cannot pass this check.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef VK_USE_PLATFORM_WIN32_KHR
#define VK_USE_PLATFORM_WIN32_KHR
#endif

#include "capture.hpp"
#include "effects.hpp"
#include "../passes/hud.hpp"
#include "surface.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <type_traits>

namespace {
namespace gpu = raysynapse::gpu;
namespace vk = gpu::vk;
namespace fs = std::filesystem;
constexpr VkExtent2D original{384, 256}, changed{301, 221};

void reshape(HWND window, VkExtent2D size) {
    if (!SetWindowPos(window, nullptr, 0, 0, int(size.width), int(size.height), SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOZORDER))
        throw std::runtime_error("Cannot resize the hidden HWND");
    MSG message{};
    while (PeekMessageW(&message, window, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    RECT rect{};
    if (IsWindowVisible(window) || !GetClientRect(window, &rect) || rect.right != LONG(size.width) || rect.bottom != LONG(size.height))
        throw std::runtime_error("The hidden HWND has the wrong drawable extent");
}

// Exercise the same callback a Linux or Android host would supply, with a real
// window owned by this test. The device owns the surface and destroys it first.
struct Host {
    HWND window;
    unsigned calls = 0;
    static inline unsigned destroyed = 0;
    static void destroy(VkInstance instance, VkSurfaceKHR surface) noexcept {
        ++destroyed;
        vkDestroySurfaceKHR(instance, surface, nullptr);
    }
    static VkSurfaceKHR create(VkInstance instance, void* user) {
        auto& self = *static_cast<Host*>(user);
        ++self.calls;
        VkWin32SurfaceCreateInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
        info.hinstance = GetModuleHandleW(nullptr);
        info.hwnd = self.window;
        VkSurfaceKHR surface{};
        vk::check(vkCreateWin32SurfaceKHR(instance, &info, nullptr, &surface), "test host surface");
        return surface;
    }
};

void same(const fs::path& a, const fs::path& b) {
    std::ifstream left(a, std::ios::binary), right(b, std::ios::binary);
    using Byte = std::istreambuf_iterator<char>;
    if (!left || !right || fs::file_size(a) == 0 || !std::equal(Byte(left), Byte(), Byte(right), Byte()))
        throw std::runtime_error("Vulkan source images differ after restoring the window");
}

void exercise(HWND window, const fs::path& shaders, const fs::path& output, bool callback) {
    reshape(window, original);
    Host host{window};
    const char* names[]{VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    const gpu::VulkanSurface surface{names, &host, Host::create, Host::destroy};
    gpu::Config config{.width = original.width, .height = original.height, .shaderDirectory = shaders};
    if (callback) {
        config.vulkanSurface = &surface;
        config.vsync = false;
    } else {
        config.window = window;
    }

    vk::Context context(config);
    if (context.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU)
        throw std::runtime_error("The window test must run on hardware");
    const auto pass = vk::overlayPass(context.device, vk::output, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_SAMPLE_COUNT_1_BIT, true);
    vk::EffectContext effects(context, shaders);
    gpu::passes::output::HudPass<vk::EffectContext> overlay;
    overlay.create(effects, 1);
    const auto prepare = [&](const gpu::Hud& quads, VkExtent2D extent) {
        effects.begin(0);
        overlay.prepare(effects, 0, quads, {extent.width, extent.height}, false, 0, std::span<const raysynapse::render::Format>(),
                        [](std::uint32_t) -> vk::EffectContext::Source { throw std::invalid_argument("No such picture"); });
    };
    gpu::Hud hud;
    hud.rect({8, 8, 72, 32}, {1, .2f, .05f, 1}).rect({20, 24, 72, 32}, {.1f, 1, .8f, .6f});
    // A bad feed must fail before acquisition. Correct it on the same device.
    bool rejected = false;
    try {
        prepare(gpu::Hud{}.target(0, {0, 0, 8, 8}), original);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    if (!rejected || context.presented)
        throw std::runtime_error("The missing HUD feed was not rejected cleanly");

    const auto draw = [&](VkExtent2D extent, const char* name, bool pause) {
        reshape(window, extent);
        context.resize(extent.width, extent.height);
        const vk::Image color(context, extent, vk::output, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
        const auto frame = vk::framebuffer(context.device, pass, extent, std::array{color.view});
        const auto render = [&] {
            prepare(hud, extent);
            const auto cmd = context.begin();
            effects.open();
            vk::EffectContext::Recorder recorder(cmd);
            constexpr glm::vec4 background{.04f, .08f, .16f, 1};
            overlay.record(effects, recorder, {.pass = pass, .frame = frame, .background = &background});
            context.present(color.image, extent);
            context.submit();
            effects.submitted(context.submittedSerial()), overlay.submitted();
            context.wait();
        };

        // More than one full swapchain of frames, with two bounded retries for a
        // transient resize. Give each size its own minimum successful count.
        const auto first = context.presented;
        unsigned attempts = 0;
        while (context.presented < first + 6 && attempts < 8) {
            ++attempts;
            render();
        }
        if (context.presented != first + 6)
            throw std::runtime_error("The window did not accept six presentations at " + std::to_string(extent.width));
        vk::capture(context, color, output / name);
        if (pause) {
            const auto before = context.presented;
            context.resize(0, 0);
            render();
            if (context.presented != before)
                throw std::runtime_error("A zero-extent window presented an image");
        }
        std::printf("%ux%u presented 6 frames in %u attempts\n", extent.width, extent.height, attempts);
    };
    draw(original, "window.png", true);
    draw(changed, "resized.png", false);
    draw(original, "restored.png", false);
    same(output / "window.png", output / "restored.png");
    if (host.calls != unsigned(callback))
        throw std::runtime_error("The renderer did not retain the same surface across resizes");
    std::printf("Vulkan %s on %s accepted %llu presentations\n", callback ? "host callback" : "HWND",
                context.properties.deviceName, static_cast<unsigned long long>(context.presented));
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 3)
        throw std::invalid_argument("Supply the staged shader directory and an output directory");
    const std::unique_ptr<std::remove_pointer_t<HWND>, decltype(&DestroyWindow)> window(
        CreateWindowExW(0, L"STATIC", L"Vulkan presentation check", WS_POPUP, 0, 0, int(original.width), int(original.height),
                        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr),
        &DestroyWindow);
    if (!window)
        throw std::runtime_error("Cannot create the hidden test window");
    const fs::path output = argv[2];
    exercise(window.get(), argv[1], output / "hwnd", false);
    exercise(window.get(), argv[1], output / "callback", true);
    if (Host::destroyed != 1)
        throw std::runtime_error("Expected one host surface destruction before closing the window");
    same(output / "hwnd/window.png", output / "callback/window.png");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Vulkan window check failed. %s\n", error.what());
    return 1;
}
