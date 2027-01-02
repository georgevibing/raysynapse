// SPDX-License-Identifier: MIT
// Fake only the three cache calls. Never hand synthetic data to a real driver.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "cache.hpp"
#include "pipeline-cache.hpp"
#include "../lost-device.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace {
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;
namespace disk = gpu::pipeline_storage;
using gpu::vk::PipelineCache;
using gpu::vk::cache::stats;

void require(bool ok, const char* text) {
    if (!ok)
        throw std::runtime_error(text);
}

void configure(const fs::path& path) {
#ifdef _WIN32
    require(SetEnvironmentVariableW(L"RAYSYNAPSE_PSO_CACHE", path.empty() ? nullptr : path.c_str()),
            "Set the cache directory");
#else
    require(setenv("RAYSYNAPSE_PSO_CACHE", path.c_str(), 1) == 0, "Set the cache directory");
#endif
}

struct {
    std::vector<std::byte> data, initial;
    VkResult seeded = VK_SUCCESS, empty = VK_SUCCESS, read = VK_SUCCESS;
    unsigned creates{}, reads{}, live{};
    std::size_t size{};
} state;

VKAPI_ATTR VkResult VKAPI_CALL create(VkDevice, const VkPipelineCacheCreateInfo* info,
                                      const VkAllocationCallbacks*, VkPipelineCache* handle) {
    ++state.creates;
    state.initial.resize(info->initialDataSize);
    if (!state.initial.empty())
        std::memcpy(state.initial.data(), info->pInitialData, state.initial.size());
    const auto status = state.initial.empty() ? state.empty : state.seeded;
    if (status == VK_SUCCESS) {
        ++state.live;
        *handle = (VkPipelineCache)(std::uintptr_t)1;
    }
    return status;
}
VKAPI_ATTR VkResult VKAPI_CALL readData(VkDevice, VkPipelineCache, std::size_t* size, void* data) {
    ++state.reads;
    if (!data) {
        *size = state.size ? state.size : state.data.size();
        return VK_SUCCESS;
    }
    if (*size < state.data.size())
        return VK_INCOMPLETE;
    *size = state.data.size();
    std::memcpy(data, state.data.data(), *size);
    return state.read;
}
VKAPI_ATTR void VKAPI_CALL destroy(VkDevice, VkPipelineCache, const VkAllocationCallbacks*) {
    --state.live;
}

void check() {
    VkPhysicalDeviceProperties adapter{};
    adapter.vendorID = 0x1234;
    adapter.deviceID = 0x5678;
    adapter.pipelineCacheUUID[15] = 45;
    auto open = [&] { return PipelineCache::open(VK_NULL_HANDLE, adapter, {create, readData, destroy}); };
    auto run = [&] {
        auto cache = open();
        require(cache && cache->use(), "Expected an active cache");
        cache->save(adapter);
    };

    configure({});
    require(!open() && stats() == gpu::vk::cache::Stats{}, "Disabled cache touched counters");
    configure("relative");
    require(!open() && stats().failures == 1 && state.creates == 0, "Accepted a relative directory");
    const auto root = fs::current_path() / ("vk-cache-test-" + std::to_string(std::random_device{}()));
    require(fs::create_directory(root), "Use a fresh cache test directory");
    configure(root);
    const auto folder = root / "vulkan";
    open()->save(adapter);
    require(!state.reads && !fs::exists(folder) && !state.live, "Saved a cache with no pipelines");

    state.data.resize(40);
    state.data[0] = std::byte{32};
    state.data[4] = std::byte{1};
    state.data[8] = std::byte{0x34};
    state.data[9] = std::byte{0x12};
    state.data[12] = std::byte{0x78};
    state.data[13] = std::byte{0x56};
    state.data[31] = std::byte{45};
    run();
    require(state.initial.empty() && stats().stores == 1, "Missing cold entry");
    const auto path = fs::directory_iterator(folder)->path();
    const auto size = fs::file_size(path);
    require(size == state.data.size() + disk::HEADER, "Unexpected on-disk size");
    run();
    require(state.initial == state.data && stats().loaded == 1 && stats().stores == 1 &&
                stats().pipelines == 2,
            "Warm data missing or rewritten");
    ++adapter.driverVersion;
    open();
    require(state.initial.empty(), "Reused an old driver entry");
    --adapter.driverVersion;

    disk::Digest key{};
    std::ifstream input(path, std::ios::binary);
    input.seekg(16);
    require(bool(input.read(reinterpret_cast<char*>(key.data()), key.size())), "Read cold key");
    input.close();
    for (unsigned index : {0, 4, 8, 12, 31}) {
        auto wrong = state.data;
        wrong[index] ^= std::byte{1};
        require(disk::store(folder, key, wrong).status == disk::Store::written, "Write bad inner header");
        const auto rejected = stats().rejected;
        run();
        require(state.initial.empty() && stats().rejected == rejected + 1, "Accepted a wrong driver header");
    }
    fs::resize_file(path, size - 1);
    run();
    require(state.initial.empty() && stats().rejected == 6, "Passed a truncated entry to the driver");
    state.seeded = VK_ERROR_INITIALIZATION_FAILED;
    const auto calls = state.creates;
    run();
    require(state.creates == calls + 2 && state.initial.empty() && stats().rejected == 7,
            "Missing clean retry after refusal");
    state.empty = VK_ERROR_OUT_OF_HOST_MEMORY;
    require(!open() && !state.live, "Unexpected ownership on failure");
    state.seeded = VK_ERROR_DEVICE_LOST;
    try {
        open();
        throw std::runtime_error("Ignored device loss");
    } catch (const gpu::DeviceLost&) {
    }
    state.empty = state.seeded = VK_SUCCESS;

    const auto previous = state.data;
    const auto reads = state.reads;
    state.size = 32;
    run();
    state.size = (16u << 20) + 1;
    run();
    require(state.reads == reads + 2 && stats().skipped == 2, "Read an empty or oversized cache");
    state.size = 0;
    state.data.back() = std::byte{19};
    state.read = VK_INCOMPLETE;
    run();
    state.read = VK_SUCCESS;
    state.data[4] = std::byte{};
    run();
    require(disk::load(folder, key).blob == previous, "Replaced a valid entry with bad output");
    state.data[4] = std::byte{1};
    run();
    require(disk::load(folder, key).blob == state.data && state.initial == previous,
            "Did not update a changed cache");
    require(!state.live, "Leaked a cache");
    configure({});
    fs::remove(path);
    fs::remove(folder);
    fs::remove(root);
}
} // namespace

int main() try {
    check();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Vulkan cache test failed. %s\n", e.what());
    return 1;
}
