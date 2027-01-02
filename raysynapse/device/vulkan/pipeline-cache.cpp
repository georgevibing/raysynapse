// SPDX-License-Identifier: MIT
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "cache.hpp"
#include "context.hpp"
#include "pipeline-cache.hpp"
#include <cstdlib>

namespace raysynapse::gpu::vk {
namespace {
namespace disk = pipeline_storage;
using Count = std::atomic<std::uint64_t>;
struct {
    Count created{}, loaded{}, pipelines{}, stores{}, rejected{}, skipped{}, evicted{}, failures{};
} totals;

std::filesystem::path configured() {
#ifdef _WIN32
    constexpr auto name = L"RAYSYNAPSE_PSO_CACHE";
    const auto size = GetEnvironmentVariableW(name, nullptr, 0);
    if (size <= 1)
        return {};
    std::wstring value(size, L'\0');
    const auto written = GetEnvironmentVariableW(name, value.data(), size);
    if (!written || written >= size) {
        ++totals.failures;
        return {};
    }
    value.resize(written);
    return value;
#else
    const auto value = std::getenv("RAYSYNAPSE_PSO_CACHE");
    return value ? value : "";
#endif
}

// Version-one cache headers use little-endian fields even on big-endian
// machines. Do not rely on alignment, native struct packing or a driver
// silently discarding an incompatible blob.
constexpr std::size_t headerBytes = 16 + VK_UUID_SIZE;
bool compatible(std::span<const std::byte> data, const VkPhysicalDeviceProperties& adapter) {
    if (data.size() <= headerBytes)
        return false;
    auto word = [&](unsigned offset) {
        std::uint32_t value = 0;
        for (unsigned i = 0; i < 4; ++i)
            value |= std::to_integer<std::uint32_t>(data[offset + i]) << (8 * i);
        return value;
    };
    return word(0) == headerBytes && word(4) == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
           word(8) == adapter.vendorID && word(12) == adapter.deviceID &&
           std::ranges::equal(data.subspan(16, VK_UUID_SIZE),
                              std::as_bytes(std::span(adapter.pipelineCacheUUID)));
}
} // namespace

cache::Stats cache::stats() noexcept {
    return {totals.created,  totals.loaded,  totals.pipelines, totals.stores,
            totals.rejected, totals.skipped, totals.evicted,   totals.failures};
}

PipelineCache::PipelineCache(VkDevice owner, Driver api, std::filesystem::path folder,
                             const VkPhysicalDeviceProperties& adapter)
    : device(owner), driver(api), directory(std::move(folder)),
      key(disk::Hasher{}
              .text("RaySynapse Vulkan 1")
              .add(sizeof(void*))
              .add(std::endian::native)
              .add(adapter.vendorID)
              .add(adapter.deviceID)
              .add(adapter.driverVersion)
              .add(adapter.apiVersion)
              .sized(adapter.pipelineCacheUUID, VK_UUID_SIZE)
              .finish()) {}

std::unique_ptr<PipelineCache> PipelineCache::open(VkDevice owner, const VkPhysicalDeviceProperties& adapter,
                                                   Driver api) {
    std::unique_ptr<PipelineCache> result;
    disk::Loaded entry;
    disk::Digest checksum{};
    try {
        auto folder = configured();
        if (folder.empty())
            return {};
        if (!folder.is_absolute()) {
            ++totals.failures;
            return {};
        }
        result.reset(new PipelineCache(owner, api, folder / "vulkan", adapter));
        entry = disk::loadChecked(result->directory, result->key, {}, &checksum);
        if (entry.status == disk::Load::failed) {
            ++totals.failures;
            return {};
        }
        if (entry.status == disk::Load::corrupt ||
            (entry.status == disk::Load::hit && !compatible(entry.blob, adapter))) {
            ++totals.rejected;
            entry.blob.clear();
        }
    } catch (...) {
        ++totals.failures;
        return {};
    }

    auto create = [&](std::span<const std::byte> data) {
        VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
        info.initialDataSize = data.size();
        info.pInitialData = data.empty() ? nullptr : data.data();
        VkPipelineCache made{};
        const auto status = api.create(owner, &info, nullptr, &made);
        if (status == VK_ERROR_DEVICE_LOST)
            fail(status, "vkCreatePipelineCache", adapter.deviceName);
        if (status == VK_SUCCESS)
            result->handle = made;
        return status == VK_SUCCESS;
    };
    if (!entry.blob.empty()) {
        if (create(entry.blob)) {
            ++totals.loaded;
            result->previous = checksum;
        } else {
            ++totals.rejected;
        }
    }
    if (!result->handle && !create({})) {
        ++totals.failures;
        return {};
    }
    ++totals.created;
    return result;
}

VkPipelineCache PipelineCache::use() noexcept {
    used.store(true, std::memory_order_relaxed);
    ++totals.pipelines;
    return handle;
}

void PipelineCache::save(const VkPhysicalDeviceProperties& adapter) noexcept {
    if (!used.load(std::memory_order_relaxed))
        return;
    try {
        std::size_t size = 0;
        if (driver.read(device, handle, &size, nullptr) != VK_SUCCESS) {
            ++totals.failures;
            return;
        }
        if (size <= headerBytes || size > disk::Limits{}.entryBytes) {
            ++totals.skipped;
            return;
        }
        std::vector<std::byte> blob(size);
        if (driver.read(device, handle, &size, blob.data()) != VK_SUCCESS || size > blob.size()) {
            ++totals.failures;
            return;
        }
        blob.resize(size);
        if (!compatible(blob, adapter)) {
            ++totals.failures;
            return;
        }
        if (previous && *previous == disk::digest(blob))
            return;
        const auto write = disk::store(directory, key, blob);
        if (write.status == disk::Store::written)
            ++totals.stores;
        totals.evicted += write.trimmed.evicted;
        if (write.status == disk::Store::failed || !write.trimmed.complete)
            ++totals.failures;
    } catch (...) {
        ++totals.failures;
    }
}

PipelineCache::~PipelineCache() {
    if (handle)
        driver.destroy(device, handle, nullptr);
}
} // namespace raysynapse::gpu::vk
