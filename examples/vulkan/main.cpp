// SPDX-License-Identifier: MIT
// The forward smoke test and an optional raster viewer share window and asset handling.
#include "../model-viewer/orrery.hpp"
#include <raysynapse/device/device.hpp>
#include <raysynapse/render/renderer.hpp>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string_view>

#ifndef VULKAN_OFFSCREEN
#include <raysynapse/device/vulkan/surface.hpp>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_vulkan.h>
#include "lifecycle.hpp"
#endif
#ifdef VULKAN_PHYSICAL
#include "physical.hpp"
#endif
#ifdef __ANDROID__
#include <fstream>
#include <unordered_set>
#endif

namespace {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace fs = std::filesystem;

#ifndef VULKAN_OFFSCREEN
VkSurfaceKHR create(VkInstance instance, void* window) {
    VkSurfaceKHR surface{};
    if (!SDL_Vulkan_CreateSurface(static_cast<SDL_Window*>(window), instance, nullptr, &surface))
        throw std::runtime_error(SDL_GetError());
    return surface;
}
void destroy(VkInstance instance, VkSurfaceKHR surface) noexcept {
    SDL_Vulkan_DestroySurface(instance, surface, nullptr);
}

fs::path shaderDirectory() {
#ifdef __ANDROID__
    // SDL can open APK assets. The device reads regular files, so refresh its
    // private copy on every launch, in a folder distinct from the asset paths.
    const auto* files = SDL_GetAndroidInternalStoragePath();
    if (!files)
        throw std::runtime_error(SDL_GetError());
    const auto root = fs::path(files) / "vulkan-frame";
    fs::create_directories(root);
    using File = std::unique_ptr<void, decltype(&SDL_free)>;
    size_t size = 0;
    const File manifest(SDL_LoadFile("shaders.list", &size), SDL_free);
    if (!manifest || !size)
        throw std::runtime_error(std::string("Cannot open shaders.list. ") + SDL_GetError());
    const auto valid = [](std::string_view name) {
        constexpr auto safe = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-";
        return !name.empty() && name.front() != '.' && name.front() != '-' &&
               name.find_first_not_of(safe) == std::string_view::npos;
    };
    std::string_view lines(static_cast<const char*>(manifest.get()), size);
    std::unordered_set<std::string> active;
    while (!lines.empty()) {
        const auto end = lines.find('\n');
        const std::string name(lines.substr(0, end));
        lines.remove_prefix(end == std::string_view::npos ? lines.size() : end + 1);
        if (!valid(name) || !active.insert(name).second)
            throw std::runtime_error("Invalid shader name in shaders.list");
    }

    // Only overwrite or retire regular files named by our last successful
    // extraction. An unrelated marker could change material selection, so
    // leave an unrecognized cache alone and use a separate directory.
    for (unsigned slot = 0; slot < 32; ++slot) {
        const auto directory = root / ("shaders-" + std::to_string(slot));
        if (!fs::exists(fs::symlink_status(directory)))
            fs::create_directory(directory);
        if (!fs::is_directory(fs::symlink_status(directory)))
            continue;
        const auto index = directory / ".staged";
        std::unordered_set<std::string> previous;
        if (fs::exists(fs::symlink_status(index))) {
            if (!fs::is_regular_file(fs::symlink_status(index)))
                continue;
            std::ifstream input(index);
            std::string name;
            while (std::getline(input, name) && valid(name))
                previous.insert(name);
            if (!input.eof() || previous.empty())
                continue;
        }
        bool owned = true;
        for (const auto& entry : fs::directory_iterator(directory))
            if (!fs::is_regular_file(entry.symlink_status()) ||
                (entry.path() != index && !previous.contains(entry.path().filename().string())))
                owned = false;
        if (!owned)
            continue;
        for (const auto& name : active) {
            size_t bytes = 0;
            const auto asset = "shaders/" + name;
            const File data(SDL_LoadFile(asset.c_str(), &bytes), SDL_free);
            if (!data || !SDL_SaveFile((directory / name).string().c_str(), data.get(), bytes))
                throw std::runtime_error(asset + " could not be staged. " + SDL_GetError());
        }
        for (const auto& name : previous)
            if (!active.contains(name) && fs::is_regular_file(fs::symlink_status(directory / name)))
                fs::remove(directory / name);
        if (!SDL_SaveFile(index.string().c_str(), manifest.get(), size))
            throw std::runtime_error(SDL_GetError());
        return directory;
    }
    throw std::runtime_error("No isolated directory for the Android shader cache");
#else
    const auto* base = SDL_GetBasePath();
    if (!base)
        throw std::runtime_error(SDL_GetError());
    return fs::path(reinterpret_cast<const char8_t*>(base)) / "shaders";
#endif
}
#endif

void run(int argc, char** argv) {
    gpu::Config config{.width = 1280, .height = 720};
    int argument = 1;
#ifdef VULKAN_OFFSCREEN
    // Software Vulkan is an explicit offscreen diagnostic only.
    if (argument < argc && std::string_view(argv[argument]) == "--software") {
        config.softwareAdapter = true;
        ++argument;
    }
#endif
#ifdef VULKAN_PHYSICAL
    const bool low = argument < argc && std::string_view(argv[argument]) == "--low";
    if (low)
        ++argument;
#endif
#if defined(VULKAN_PHYSICAL) && !defined(VULKAN_OFFSCREEN)
    unsigned frames = 0; // Interactive until closed unless a draw count was supplied.
#else
    unsigned frames = 120;
#endif
    if (argument < argc) {
        const std::string_view text(argv[argument++]);
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, frames);
        if (argc - argument > 1 || parsed.ec != std::errc{} || parsed.ptr != end || !frames || frames > 3600)
            throw std::invalid_argument("Use vulkan-frame [frames from 1 to 3600] [capture.png]");
    }
#ifdef VULKAN_OFFSCREEN
    config.shaderDirectory = fs::absolute(argv[0]).parent_path() / "shaders";
#else
    if (!SDL_Init(SDL_INIT_VIDEO))
        throw std::runtime_error(SDL_GetError());
    struct Quit {
        ~Quit() { SDL_Quit(); }
    } quit;
    cosmos::Lifecycle lifecycle;
    if (!SDL_AddEventWatch(cosmos::Lifecycle::watch, &lifecycle))
        throw std::runtime_error(SDL_GetError());
    struct Watch {
        cosmos::Lifecycle* state;
        ~Watch() { SDL_RemoveEventWatch(cosmos::Lifecycle::watch, state); }
    } watch{&lifecycle};
    const std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window(
        SDL_CreateWindow("Pocket Cosmos", int(config.width), int(config.height),
                         SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE),
        SDL_DestroyWindow);
    if (!window)
        throw std::runtime_error(SDL_GetError());
    Uint32 count = 0;
    const auto names = SDL_Vulkan_GetInstanceExtensions(&count);
    if (!names)
        throw std::runtime_error(SDL_GetError());
    const gpu::VulkanSurface surface{{names, count}, window.get(), create, destroy};
    config.vulkanSurface = &surface;
    config.shaderDirectory = shaderDirectory();
#endif

    auto scene = model_viewer::orrery();
#ifdef VULKAN_PHYSICAL
    cosmos::Physical viewer(scene, low);
    std::unique_ptr<gpu::Pipeline> device;
#else
    render::Renderer<> renderer(scene);
    std::unique_ptr<gpu::Device> device; // Destroyed before the SDL window.
#endif
    const auto submit = [&](unsigned width, unsigned height) {
        if (config.width != width || config.height != height) {
            config.width = width;
            config.height = height;
            if (device)
                device->resize(config.width, config.height);
        }
        if (!device) {
#ifdef VULKAN_PHYSICAL
            device = std::make_unique<gpu::Pipeline>(scene, config, viewer.quality());
#else
            device = std::make_unique<gpu::Device>(scene, config);
#endif
#ifdef VULKAN_OFFSCREEN
            std::printf("Vulkan %s %s\n", config.softwareAdapter ? "software diagnostic" : "adapter",
                        device->adapter().c_str());
#else
            SDL_Log("Vulkan adapter %s on %s", device->adapter().c_str(), SDL_GetCurrentVideoDriver());
#endif
#ifdef VULKAN_PHYSICAL
            const auto profile = device->rasterProfile();
#ifdef VULKAN_OFFSCREEN
            std::printf("Photometric raster, %u sample, %u shadow side\n", profile.sceneSamples,
                        profile.shadowResolution);
#else
            SDL_Log("Photometric raster, %u sample, %u shadow side", profile.sceneSamples,
                    profile.shadowResolution);
#endif
#endif
        }
#ifndef VULKAN_OFFSCREEN
        // A pause may also have arrived while creating or resizing the device.
        if (!lifecycle.current())
            return false;
#endif
#ifdef VULKAN_PHYSICAL
        viewer.draw(*device, config);
#else
        const float aspect = float(config.width) / float(config.height);
        const auto& packet =
            renderer.prepare({.camera = {{0, 0, 6}, {0, 0, -1}, glm::radians(60.f), aspect, .1f, 100.f},
                              .width = config.width,
                              .height = config.height});
        device->render(packet);
#endif
        return true;
    };
#ifdef VULKAN_OFFSCREEN
    for (unsigned drawn = 0; drawn < frames; ++drawn)
        submit(config.width, config.height);
#else
    const auto release = [&] {
        device.reset();
#ifdef VULKAN_PHYSICAL
        viewer.clearInput();
#endif
    };
    for (unsigned drawn = 0; !frames || drawn < frames;) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
                return;
#ifdef VULKAN_PHYSICAL
            if (event.type == SDL_EVENT_KEY_DOWN && event.key.scancode == SDL_SCANCODE_ESCAPE)
                return;
            viewer.input(event, float(config.width) / float(config.height));
#endif
        }
        const auto change = lifecycle.take();
        if (change.stop)
            return;
        if (change.release)
            release();
        int width = 0, height = 0;
        if (!change.pause && !SDL_GetWindowSizeInPixels(window.get(), &width, &height))
            throw std::runtime_error(SDL_GetError());
        if (width <= 0 || height <= 0 || (SDL_GetWindowFlags(window.get()) & SDL_WINDOW_MINIMIZED)) {
            SDL_Delay(20);
            continue;
        }
        try {
            if (lifecycle.current() && submit(unsigned(width), unsigned(height))) {
                lifecycle.submitted();
                ++drawn;
            }
        } catch (const gpu::VulkanSurfaceLost& error) {
            if (!lifecycle.retrySurface())
                throw;
            SDL_Log("Recreating Vulkan surface. %s", error.what());
            release();
        }
    }
#endif
    if (argument < argc)
        device->capture(argv[argument]);
}
} // namespace

int main(int argc, char** argv) try {
    run(argc, argv);
    return 0;
} catch (const std::exception& error) {
#ifdef VULKAN_OFFSCREEN
    std::fprintf(stderr, "Vulkan frame failed. %s\n", error.what());
#else
    SDL_Log("Vulkan frame failed. %s", error.what());
#endif
    return 1;
}
