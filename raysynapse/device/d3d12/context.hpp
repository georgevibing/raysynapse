#pragma once

#include "../../render/memory.hpp"
#include "../lost-device.hpp"
#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace raysynapse::gpu { struct VendorUpscaling; }
namespace raysynapse::gpu::d3d12::upscale::vendor { class TransportOwner; }
namespace raysynapse::gpu::d3d12 {

using Microsoft::WRL::ComPtr;
using Resource = ComPtr<ID3D12Resource>;
using List = ID3D12GraphicsCommandList4;
using GpuAddress = D3D12_GPU_VIRTUAL_ADDRESS;
// Scene bindings that another program replaced on the list, for SceneBindings. A graphics root signature invalidates all
// of them, and a descriptor heap invalidates the tables.
struct Taken {
    bool roots = true, tables = true;
};
constexpr UINT FRAME_COUNT = 3;
constexpr DXGI_FORMAT OUTPUT_FORMAT = DXGI_FORMAT_R8G8B8A8_UNORM;
// Padding behind constant data, in bytes. A root CBV has an address but no size. WARP can read up to register 4095 when a
// shader indexes a constant array dynamically, and a read past the allocation removes the device. Context::buffer adds
// the padding to every upload buffer, on the software adapter only.
constexpr UINT64 CONSTANT_REACH = 4096 * 16;
constexpr DXGI_FORMAT HDR_FORMAT = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr DXGI_FORMAT VELOCITY_FORMAT = DXGI_FORMAT_R16G16_FLOAT;
constexpr DXGI_FORMAT DEPTH_FORMAT = DXGI_FORMAT_D32_FLOAT;

// Throws std::runtime_error when a call fails, and DeviceLost when the device was removed.
void check(HRESULT result, std::string_view action);

// Breadcrumbs: the GPU writes the begin and the end of each pass into memory that outlives a removed device.
class PassMarks {
  public:
    static constexpr UINT SLOTS = 8, PASSES = 256;

    void create(ID3D12Device5& device); // Has no effect without WriteBufferImmediate or existing heaps.
    [[nodiscard]] bool ready() const { return buffer != nullptr; }
    // The passes of one submission.
    void open();
    void close() { recording = false; }
    // PASSES when this pass is not marked.
    UINT begin(List& list, const char* name);
    void end(List& list, UINT pass);
    void tell(gpu::LostDevice& about) const;

  private:
    struct Release {
        void operator()(void* pointer) const noexcept { VirtualFree(pointer, 0, MEM_RELEASE); }
    };
    struct Slot {
        std::vector<const char*> names; // String literals.
        UINT ticket = 0;
    };
    void write(List& list, UINT place, D3D12_WRITEBUFFERIMMEDIATE_MODE mode) const;

    std::unique_ptr<void, Release> memory; // Declared first, so it is released last.
    ComPtr<ID3D12Heap> heap;
    Resource buffer;
    std::array<Slot, SLOTS> slots;
    UINT ticket = 0;
    bool recording = false;
};

class Descriptors {
  public:
    // Use of a CBV_SRV_UAV heap. A shader-visible one cannot be the source of a descriptor copy.
    enum class Use : std::uint8_t { shaders, copies };
    void create(ID3D12Device& device, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count, Use use = Use::shaders);
    [[nodiscard]] ID3D12DescriptorHeap* get() const { return heap.Get(); }
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE cpu(UINT index) const { return {first.ptr + SIZE_T(within(index)) * stride}; }
    // For shader-visible heaps only. The handle is cached because every material change reads it.
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE gpu(UINT index) const { return {shown.ptr + UINT64(within(index)) * stride}; }
    [[nodiscard]] UINT count() const { return size; }

  private:
    [[nodiscard]] UINT within(UINT index) const {
        if (index >= size)
            throw std::out_of_range("Descriptor index");
        return index;
    }
    ComPtr<ID3D12DescriptorHeap> heap;
    D3D12_CPU_DESCRIPTOR_HANDLE first{}; // Cached start of the heap.
    D3D12_GPU_DESCRIPTOR_HANDLE shown{};
    UINT stride = 0, size = 0;
};

// Contents of a new resource before its first write.
enum class NewMemory : std::uint8_t {
    zeroed, // Zeros, written when the resource is created.
    // Undefined. Clear the whole image on the GPU before any other use. Zeros without support for
    // D3D12_HEAP_FLAG_CREATE_NOT_ZEROED.
    unknown,
};

// Only Pipeline supplies a session. Device and standalone D3D12 users can
// link the context and display without pulling in the vendor adapters.
struct VendorSession {
    virtual ~VendorSession() = default;
    virtual void bind(ID3D12Device& device) = 0;
    virtual void attach(IDXGISwapChain3*& chain) = 0;
    virtual void presented() = 0;
    virtual void stop() noexcept = 0;
    virtual upscale::vendor::TransportOwner& transport() = 0;
    virtual void memory(render::MemoryReport& report) const = 0;
};

class Context {
    // First member is destroyed last, after native interfaces and proxies.
    std::unique_ptr<VendorSession> vendorOwner;
  public:
    struct Choice {
        bool validate = false, validateShaders = false, mark = false, software = false, follow = false;
        DXGI_GPU_PREFERENCE preference = DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE;
        unsigned reservedMiB = 0; // Counts as used in localMemory().
        const gpu::VendorUpscaling* vendorUpscaling = nullptr;
        bool prepareVendors = false;
        std::unique_ptr<VendorSession> (*startVendors)(const gpu::VendorUpscaling&, bool prepare, bool started) = nullptr;
    };
    explicit Context(const Choice& choice);
    ~Context();
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;
    ComPtr<IDXGIFactory6> factory;
    ComPtr<IDXGIAdapter3> adapter;
    ComPtr<ID3D12Device5> gpu;
    ComPtr<ID3D12CommandQueue> queue;
    std::string name;
    UINT64 frequency = 0;
    bool raytracing = false;
    bool tearing = false;
    bool notZeroed = false; // The adapter supports D3D12_HEAP_FLAG_CREATE_NOT_ZEROED.
    bool software = false;  // WARP software adapter.
    UINT anisotropy = D3D12_REQ_MAXANISOTROPY; // Of every sampler with rhi::Filter::anisotropic.
    UINT64 reserved = 0;    // Choice::reservedMiB in bytes.
    // Size in bytes that a buffer can have on this adapter: a quarter of its dedicated memory, within 128 MiB and 2 GiB
    // (D3D12_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM to C_TERM).
    UINT64 largestBuffer = UINT64(D3D12_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM) << 20;
    PassMarks marks;

    // Submissions own all referenced resources until their fence completes.
    [[nodiscard]] UINT64 submit(List& list);

    // Command list for copies that run before the list of the next submission. Small scene edits then need no submission
    // of their own. Created on first use and recycled after completion. Buffers start in COMMON and must be returned to
    // COMMON, because they do not decay between two lists of one ExecuteCommandLists call. Throws DeviceLost when the
    // device was removed.
    [[nodiscard]] List& ahead();
    struct Staged {
        ID3D12Resource* buffer = nullptr;
        UINT64 offset = 0;
        std::byte* data = nullptr; // Write only.
    };
    // Upload memory for these copies. Reused once their submission has completed.
    [[nodiscard]] Staged stage(UINT64 bytes);
    // Call after each change of `bytes`. Pending copies are submitted when they exceed a fixed count or size, without
    // waiting.
    void changed(UINT64 bytes);
    // Submits pending copies without waiting. Returns latest().
    UINT64 flush();
    // Discards pending copies after a change that failed partway.
    void forget() noexcept;
    void wait(UINT64 serial);
    // The latest submission, and whether one has completed on the GPU. Neither waits. On a removed device none counts as
    // complete, because the software adapter continues to read the resources.
    [[nodiscard]] UINT64 latest() const { return submitted; }
    [[nodiscard]] bool finished(UINT64 serial) const { return done() >= serial; }
    void drain();
    // Call before releasing resources that commands use. Waits like drain(). A removed device has no usable fence, so the
    // queue is released instead, which waits for the remaining work of the software adapter. Throws like drain(), as does
    // every later submission. With a Display, call Display::end instead.
    void end();
    void diagnostics();
    // Empty while the device works.
    [[nodiscard]] std::optional<gpu::LostDevice> lost() const;
    // Whether the loss has already been reported. Does not query the device.
    [[nodiscard]] bool stopped() const noexcept { return heardLost; }
    // The loss of any live context.
    [[nodiscard]] static std::optional<gpu::LostDevice> anyLost();
    [[nodiscard]] static bool any(); // Whether one exists now.
    [[nodiscard]] UINT64 allocated() const;
    struct LocalMemory {
        UINT64 budget = 0, used = 0;
        [[nodiscard]] UINT64 free() const { return budget - (std::min)(budget, used); }
    };
    // Video memory in bytes: the budget of this process, and its usage with the reserved part. Empty if the driver reports
    // no budget.
    [[nodiscard]] std::optional<LocalMemory> localMemory() const noexcept;
    // Bytes left for an optional resource. A Pipeline sets `spare`, because it knows the optional parts of all views. Without
    // it everything that is free.
    std::function<std::optional<UINT64>()> spare;
    [[nodiscard]] std::optional<UINT64> optionalRoom() const {
        if (spare)
            return spare();
        const auto local = localMemory();
        return local ? std::optional(local->free()) : std::nullopt;
    }
    // Adds the object to the memory report until it is destroyed. Has no effect without Choice::follow.
    void follow(ID3D12Object& object, std::string label, render::MemoryKind kind, UINT64 bytes,
                render::MemoryHeap heap = render::MemoryHeap::device) const;
    [[nodiscard]] render::MemoryReport memory() const;
    [[nodiscard]] VendorSession* presentation() const { return vendorOwner.get(); }
    [[nodiscard]] upscale::vendor::TransportOwner* vendors() const { return vendorOwner ? &vendorOwner->transport() : nullptr; }
    // Called while the swap chain still exists. Repeated calls have no effect.
    void stopVendors() noexcept;
    [[nodiscard]] Resource create(const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state,
                                  D3D12_HEAP_TYPE heap, std::wstring_view label,
                                  const D3D12_CLEAR_VALUE* clear = nullptr, NewMemory holds = NewMemory::zeroed) const;
    // Padding that buffer() adds. See CONSTANT_REACH.
    [[nodiscard]] UINT64 reach(D3D12_HEAP_TYPE heap) const { return software && heap == D3D12_HEAP_TYPE_UPLOAD ? CONSTANT_REACH : 0; }
    // The buffer can be larger than `bytes`. Use the requested size for copies, not the size in its description.
    [[nodiscard]] Resource buffer(UINT64 bytes, D3D12_RESOURCE_STATES state, D3D12_HEAP_TYPE heap,
                                  std::wstring_view label,
                                  D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) const;
    // Like create(), but returns null when video memory is exhausted. Throws on any other error.
    [[nodiscard]] Resource tryCreate(const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state, D3D12_HEAP_TYPE heap,
                                     std::wstring_view label, const D3D12_CLEAR_VALUE* clear = nullptr,
                                     NewMemory holds = NewMemory::zeroed) const;
    [[nodiscard]] Resource tryBuffer(UINT64 bytes, D3D12_RESOURCE_STATES state, D3D12_HEAP_TYPE heap,
                                     std::wstring_view label, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) const;
    [[nodiscard]] ComPtr<ID3D12CommandAllocator> allocator() const;
    [[nodiscard]] ComPtr<List> commandList(ID3D12CommandAllocator& owner) const;

  private:
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12InfoQueue> info;
    struct CloseEvent {
        void operator()(HANDLE value) const noexcept { CloseHandle(value); }
    };
    std::unique_ptr<void, CloseEvent> event;
    UINT64 submitted = 0;
    // The latest completed submission. A removed device reports UINT64_MAX.
    [[nodiscard]] UINT64 done() const {
        const auto value = fence->GetCompletedValue();
        return value == UINT64_MAX ? 0 : value;
    }
    struct Ahead;
    std::unique_ptr<Ahead> copies;
    UINT64 send(List* list);
    std::shared_ptr<struct FollowedMemory> followed;
    mutable std::atomic_bool heardLost{};
    std::map<std::string, unsigned> heard; // Debug layer messages and their counts.
    bool vendorsStopped = false;
    // Forwards the stored messages to the log and returns the first error.
    std::string messages();
};

D3D12_RESOURCE_DESC bufferDesc(UINT64 bytes, D3D12_RESOURCE_FLAGS flags);
D3D12_RESOURCE_DESC imageDesc(UINT width, UINT height, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags,
                              UINT16 levels = 1, UINT16 layers = 1);
void transition(List& list, ID3D12Resource& resource, D3D12_RESOURCE_STATES before,
                D3D12_RESOURCE_STATES after);

class Mapping {
  public:
    explicit Mapping(ID3D12Resource& buffer, D3D12_RANGE read = {});
    ~Mapping();
    Mapping(const Mapping&) = delete;
    Mapping& operator=(const Mapping&) = delete;
    [[nodiscard]] std::byte* data() const { return static_cast<std::byte*>(address); }

  private:
    ID3D12Resource& owner;
    void* address = nullptr;
    bool readOnly;
};

class Capture {
  public:
    void record(Context& device, List& list, ID3D12Resource& surface);
    // An FP16 scRGB surface writes linear values to a .pfm path, or an SDR PNG in
    // which paperWhite nits are display white and brighter light clips.
    void save(const std::filesystem::path& path, float paperWhite = 0) const;

  private:
    Resource staging;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
};

} // namespace raysynapse::gpu::d3d12
