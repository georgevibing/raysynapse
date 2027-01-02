// SPDX-License-Identifier: MIT
// Local CPU benchmark and allocation evidence helper for D3D12 PSO cache and sparse MeshStream.
// From the repo root, with GLM on INCLUDE and out/ already present:
// cl /std:c++latest /O2 /EHsc /I. /Iraysynapse /Foout/stream-costs.obj /Feout/stream-costs.exe tools/staging/stream-costs.cpp
// out/stream-costs.exe out/new-cache-directory

#include "raysynapse/device/d3d12/cache.hpp"
#include "raysynapse/render/stream.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <limits>
#include <new>
#include <span>
#include <stdexcept>
#include <vector>

#ifdef _MSC_VER
#include <malloc.h>
#endif

namespace {

constexpr std::size_t kLargeAllocBytes = 2ull * 1024ull * 1024ull;

std::atomic<std::uint64_t> gAllocs{0};
std::atomic<std::uint64_t> gAllocBytes{0};
std::atomic<std::uint64_t> gLargeAllocs{0};
std::atomic<std::uint64_t> gLargeBytes{0};

void recordAlloc(std::size_t size) noexcept {
    gAllocs.fetch_add(1, std::memory_order_relaxed);
    gAllocBytes.fetch_add(static_cast<std::uint64_t>(size), std::memory_order_relaxed);
    if (size >= kLargeAllocBytes) {
        gLargeAllocs.fetch_add(1, std::memory_order_relaxed);
        gLargeBytes.fetch_add(static_cast<std::uint64_t>(size), std::memory_order_relaxed);
    }
}

void* allocUnaligned(std::size_t size, bool nothrow) {
    recordAlloc(size);
    void* ptr = std::malloc(size ? size : 1);
    if (!ptr && !nothrow)
        throw std::bad_alloc{};
    return ptr;
}

void* allocAligned(std::size_t size, std::size_t alignment, bool nothrow) {
    recordAlloc(size);
    const std::size_t bytes = size ? size : 1;
#ifdef _MSC_VER
    void* ptr = _aligned_malloc(bytes, alignment);
#else
    if (bytes > (std::numeric_limits<std::size_t>::max)() - (alignment - 1)) {
        if (nothrow)
            return nullptr;
        throw std::bad_alloc{};
    }
    const std::size_t rounded = ((bytes + alignment - 1) / alignment) * alignment;
    void* ptr = std::aligned_alloc(alignment, rounded);
#endif
    if (!ptr && !nothrow)
        throw std::bad_alloc{};
    return ptr;
}

void freeAligned(void* ptr) noexcept {
#ifdef _MSC_VER
    _aligned_free(ptr);
#else
    std::free(ptr);
#endif
}

struct AllocCounts {
    std::uint64_t allocs = 0;
    std::uint64_t bytes = 0;
    std::uint64_t largeAllocs = 0;
    std::uint64_t largeBytes = 0;
};

AllocCounts snapshotAllocs() noexcept {
    return {
        gAllocs.load(std::memory_order_relaxed),
        gAllocBytes.load(std::memory_order_relaxed),
        gLargeAllocs.load(std::memory_order_relaxed),
        gLargeBytes.load(std::memory_order_relaxed),
    };
}

AllocCounts diffAllocs(const AllocCounts& before, const AllocCounts& after) noexcept {
    return {
        after.allocs - before.allocs,
        after.bytes - before.bytes,
        after.largeAllocs - before.largeAllocs,
        after.largeBytes - before.largeBytes,
    };
}

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

using Clock = std::chrono::steady_clock;

double elapsedMicros(Clock::time_point start, Clock::time_point end) noexcept {
    return std::chrono::duration<double, std::micro>(end - start).count();
}

void runPsoBench(const std::filesystem::path& directory) {
    namespace cache = raysynapse::gpu::d3d12::cache;

    std::vector<std::byte> payload(kLargeAllocBytes);
    for (std::size_t i = 0; i < payload.size(); ++i)
        payload[i] = static_cast<std::byte>((i * 131u + (i >> 8) * 17u + 0x5Au) & 0xFFu);

    const auto key = cache::Hasher{}.text("bench-pso-2mib-v1").add(payload.size()).finish();

    const auto storeBefore = snapshotAllocs();
    const auto storeStart = Clock::now();
    const auto stored = cache::store(directory, key, payload);
    const auto storeEnd = Clock::now();
    const auto storeDiff = diffAllocs(storeBefore, snapshotAllocs());

    require(stored.status == cache::Store::written, "PSO store did not write a fresh entry");

    const auto loadBefore = snapshotAllocs();
    const auto loadStart = Clock::now();
    const auto loaded = cache::load(directory, key);
    const auto loadEnd = Clock::now();
    const auto loadDiff = diffAllocs(loadBefore, snapshotAllocs());

    require(loaded.status == cache::Load::hit, "PSO load did not hit");
    require(loaded.blob.size() == payload.size(), "PSO load payload size mismatch");
    require(std::memcmp(loaded.blob.data(), payload.data(), payload.size()) == 0,
            "PSO load payload contents mismatch");

    const double storeUs = elapsedMicros(storeStart, storeEnd);
    const double loadUs = elapsedMicros(loadStart, loadEnd);

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "bench=pso_store"
              << " ops=1"
              << " payload_bytes=" << payload.size()
              << " elapsed_us=" << storeUs
              << " us_per_op=" << storeUs
              << " allocs=" << storeDiff.allocs
              << " alloc_bytes=" << storeDiff.bytes
              << " allocs_ge_2mib=" << storeDiff.largeAllocs
              << " bytes_ge_2mib=" << storeDiff.largeBytes
              << '\n';

    std::cout << "bench=pso_load_hit"
              << " ops=1"
              << " payload_bytes=" << payload.size()
              << " elapsed_us=" << loadUs
              << " us_per_op=" << loadUs
              << " allocs=" << loadDiff.allocs
              << " alloc_bytes=" << loadDiff.bytes
              << " allocs_ge_2mib=" << loadDiff.largeAllocs
              << " bytes_ge_2mib=" << loadDiff.largeBytes
              << '\n';
}

struct MockMap {
    unsigned material = 0;
    unsigned channel = 0;
    const raysynapse::render::Texture* texture = nullptr;
};

struct MockDevice {
    std::size_t calls = 0;
    std::size_t lastCount = 0;
    std::size_t totalBindings = 0;

    void setMaterialMaps(std::span<const MockMap> maps) noexcept {
        ++calls;
        lastCount = maps.size();
        totalBindings += maps.size();
    }
};

raysynapse::render::Geometry makeQuad(float z) {
    using raysynapse::render::Vertex;
    const glm::vec3 n{0.f, 1.f, 0.f};
    const glm::vec4 t{1.f, 0.f, 0.f, 1.f};
    const glm::vec4 c{1.f, 1.f, 1.f, 1.f};
    raysynapse::render::Geometry g;
    g.vertices = {
        Vertex{{0.f, 0.f, z}, n, {0.f, 0.f}, t, c},
        Vertex{{1.f, 0.f, z}, n, {1.f, 0.f}, t, c},
        Vertex{{1.f, 1.f, z}, n, {1.f, 1.f}, t, c},
        Vertex{{0.f, 0.f, z}, n, {0.f, 0.f}, t, c},
        Vertex{{1.f, 1.f, z}, n, {1.f, 1.f}, t, c},
        Vertex{{0.f, 1.f, z}, n, {0.f, 1.f}, t, c},
    };
    return g;
}

raysynapse::render::Texture makeAlbedo(std::uint8_t tag) {
    raysynapse::render::Texture tex{};
    tex.name = "albedo";
    tex.width = 1;
    tex.height = 1;
    tex.levels = 1;
    tex.format = raysynapse::render::Format::srgb8;
    tex.bytes = {tag, static_cast<std::uint8_t>(tag ^ 0x55u), 200u, 255u};
    return tex;
}

void runMeshStreamBench() {
    using namespace raysynapse::render;

    constexpr unsigned kSlots = 4096;
    constexpr unsigned kTriangles = 4;
    constexpr unsigned kMappedSlots = 8;
    constexpr unsigned kMappedStride = kSlots / kMappedSlots;
    constexpr std::size_t kFlushBudget = 64ull * 1024ull;
    constexpr unsigned kGeomIters = 4000;
    constexpr unsigned kMappedIters = 2000;

    Scene scene;
    MeshStream::Limits limits{};
    limits.capacity = kSlots;
    limits.triangles = kTriangles;
    limits.textureBytes = 4096;

    MeshStream stream(scene, limits);
    MockDevice device;

    const Geometry meshA = makeQuad(0.0f);
    const Geometry meshB = makeQuad(0.25f);
    const Material material{};

    std::vector<MeshStream::Handle> handles;
    handles.reserve(kSlots);
    std::vector<std::uint8_t> parity(kSlots, 0);

    for (unsigned i = 0; i < kSlots; ++i)
        handles.push_back(stream.add(meshA, material));

    while (stream.pending() > 0)
        (void)stream.flush(kFlushBudget, device);

    require(stream.live() == kSlots, "MeshStream live count mismatch after setup");
    require(stream.ready(handles.front()) && stream.ready(handles.back()),
            "MeshStream slots not ready after setup");

    std::vector<unsigned> mappedIndices;
    mappedIndices.reserve(kMappedSlots);
    for (unsigned m = 0; m < kMappedSlots; ++m) {
        const unsigned slotIndex = m * kMappedStride;
        mappedIndices.push_back(slotIndex);
        MeshStream::Maps maps{};
        maps.albedo = makeAlbedo(static_cast<std::uint8_t>(32u + m * 16u));
        stream.maps(handles[slotIndex], maps);
    }

    while (stream.pending() > 0)
        (void)stream.flush(kFlushBudget, device);

    require(device.calls >= 1 && device.lastCount == kMappedSlots,
            "MeshStream mapped setup did not bind expected textures");

    std::vector<unsigned> unmappedIndices;
    unmappedIndices.reserve(kSlots - kMappedSlots);
    for (unsigned i = 0; i < kSlots; ++i) {
        if ((i % kMappedStride) != 0)
            unmappedIndices.push_back(i);
    }

    // Warmup both sparse paths so steady-state pools and caches are settled.
    for (unsigned w = 0; w < 8; ++w) {
        const unsigned u = unmappedIndices[(w * 257u) % unmappedIndices.size()];
        parity[u] ^= 1u;
        stream.replace(handles[u], parity[u] ? meshB : meshA);
        const auto s1 = stream.flush(kFlushBudget, device);
        require(s1.published == 1 && s1.pending == 0, "MeshStream warmup unmapped flush failed");

        const unsigned m = mappedIndices[w % mappedIndices.size()];
        parity[m] ^= 1u;
        stream.replace(handles[m], parity[m] ? meshB : meshA);
        const auto s2 = stream.flush(kFlushBudget, device);
        require(s2.published == 1 && s2.pending == 0, "MeshStream warmup mapped flush failed");
    }

    // Steady sparse geometry replacement loop (1 dirty unmapped slot out of 4096 per flush).
    const auto geomBefore = snapshotAllocs();
    const auto geomStart = Clock::now();
    for (unsigned iter = 0; iter < kGeomIters; ++iter) {
        const unsigned slotIndex = unmappedIndices[(iter * 257u) % unmappedIndices.size()];
        const auto handle = handles[slotIndex];
        const unsigned prevDraw = stream.draw(handle);
        parity[slotIndex] ^= 1u;
        const bool useB = parity[slotIndex] != 0;
        stream.replace(handle, useB ? meshB : meshA);
        const auto stats = stream.flush(kFlushBudget, device);
        const unsigned nextDraw = stream.draw(handle);
        const float expectedZ = useB ? 0.25f : 0.0f;
        require(stats.published == 1 && stats.pending == 0 && nextDraw != prevDraw &&
                    scene.draws[nextDraw].maximum.z == expectedZ,
                "MeshStream sparse geometry replacement validation failed");
    }
    const auto geomEnd = Clock::now();
    const auto geomDiff = diffAllocs(geomBefore, snapshotAllocs());

    // Steady sparse mapped replacement loop (1 dirty mapped slot out of 4096 per flush).
    const auto mappedBefore = snapshotAllocs();
    const auto mappedStart = Clock::now();
    for (unsigned iter = 0; iter < kMappedIters; ++iter) {
        const unsigned slotIndex = mappedIndices[iter % mappedIndices.size()];
        const auto handle = handles[slotIndex];
        const unsigned prevDraw = stream.draw(handle);
        const std::size_t prevCalls = device.calls;
        parity[slotIndex] ^= 1u;
        const bool useB = parity[slotIndex] != 0;
        stream.replace(handle, useB ? meshB : meshA);
        const auto stats = stream.flush(kFlushBudget, device);
        const unsigned nextDraw = stream.draw(handle);
        const float expectedZ = useB ? 0.25f : 0.0f;
        require(stats.published == 1 && stats.pending == 0 && nextDraw != prevDraw &&
                    scene.draws[nextDraw].maximum.z == expectedZ &&
                    device.calls == prevCalls + 1 && device.lastCount == kMappedSlots,
                "MeshStream sparse mapped replacement validation failed");
    }
    const auto mappedEnd = Clock::now();
    const auto mappedDiff = diffAllocs(mappedBefore, snapshotAllocs());

    const double geomUs = elapsedMicros(geomStart, geomEnd);
    const double mappedUs = elapsedMicros(mappedStart, mappedEnd);

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "bench=mesh_sparse_geom"
              << " ops=" << kGeomIters
              << " slots=" << kSlots
              << " mapped=" << kMappedSlots
              << " elapsed_us=" << geomUs
              << " us_per_op=" << (geomUs / static_cast<double>(kGeomIters))
              << " allocs=" << geomDiff.allocs
              << " alloc_bytes=" << geomDiff.bytes
              << " allocs_ge_2mib=" << geomDiff.largeAllocs
              << " bytes_ge_2mib=" << geomDiff.largeBytes
              << '\n';

    std::cout << "bench=mesh_sparse_mapped"
              << " ops=" << kMappedIters
              << " slots=" << kSlots
              << " mapped=" << kMappedSlots
              << " elapsed_us=" << mappedUs
              << " us_per_op=" << (mappedUs / static_cast<double>(kMappedIters))
              << " allocs=" << mappedDiff.allocs
              << " alloc_bytes=" << mappedDiff.bytes
              << " allocs_ge_2mib=" << mappedDiff.largeAllocs
              << " bytes_ge_2mib=" << mappedDiff.largeBytes
              << '\n';
}

} // namespace

void* operator new(std::size_t size) { return allocUnaligned(size, false); }
void* operator new[](std::size_t size) { return allocUnaligned(size, false); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return allocUnaligned(size, true); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return allocUnaligned(size, true); }
void* operator new(std::size_t size, std::align_val_t align) {
    return allocAligned(size, static_cast<std::size_t>(align), false);
}
void* operator new[](std::size_t size, std::align_val_t align) {
    return allocAligned(size, static_cast<std::size_t>(align), false);
}
void* operator new(std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
    return allocAligned(size, static_cast<std::size_t>(align), true);
}
void* operator new[](std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
    return allocAligned(size, static_cast<std::size_t>(align), true);
}

void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete[](void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { std::free(ptr); }
void operator delete(void* ptr, const std::nothrow_t&) noexcept { std::free(ptr); }
void operator delete[](void* ptr, const std::nothrow_t&) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::align_val_t) noexcept { freeAligned(ptr); }
void operator delete[](void* ptr, std::align_val_t) noexcept { freeAligned(ptr); }
void operator delete(void* ptr, std::size_t, std::align_val_t) noexcept { freeAligned(ptr); }
void operator delete[](void* ptr, std::size_t, std::align_val_t) noexcept { freeAligned(ptr); }
void operator delete(void* ptr, std::align_val_t, const std::nothrow_t&) noexcept { freeAligned(ptr); }
void operator delete[](void* ptr, std::align_val_t, const std::nothrow_t&) noexcept { freeAligned(ptr); }

int main(int argc, char** argv) {
    try {
        if (argc < 2 || !argv[1] || !argv[1][0]) {
            std::cerr << "usage: stream-costs <new-cache-directory>\n";
            return 2;
        }
        const auto directory = std::filesystem::path(argv[1]);
        require(std::filesystem::create_directory(directory), "Use a new directory for the cache probe");
        runPsoBench(directory);
        runMeshStreamBench();
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << '\n';
        return 1;
    }
}
