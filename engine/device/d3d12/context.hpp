#pragma once

#include "../../render/memory.hpp"
#include "../lost-device.hpp"
#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace engine::gpu { struct VendorUpscaling; }
namespace engine::gpu::d3d12::upscale::vendor { class TransportOwner; }
namespace engine::gpu::d3d12 {

using Microsoft::WRL::ComPtr;
using Resource = ComPtr<ID3D12Resource>;
using List = ID3D12GraphicsCommandList4;
using GpuAddress = D3D12_GPU_VIRTUAL_ADDRESS;
// What a list has lost of the bindings of the scene, for SceneBindings. A program with a root signature of its own for draws
// takes all of them, and one with a heap of its own the tables.
struct Taken {
    bool roots = true, tables = true;
};
constexpr UINT FRAME_COUNT = 3;
constexpr DXGI_FORMAT OUTPUT_FORMAT = DXGI_FORMAT_R8G8B8A8_UNORM;
// Bytes to leave behind the last block of constants in a buffer. A root view tells where a block begins, not where it
// ends. Where a program reads an array of constants at an index that it works out, WARP has been seen to read register
// 4095 too, whatever the index. Without memory there the device is lost. Context::buffer leaves them behind every
// buffer that the processor writes, on the software adapter alone.
constexpr UINT64 CONSTANT_REACH = 4096 * 16;
constexpr DXGI_FORMAT HDR_FORMAT = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr DXGI_FORMAT VELOCITY_FORMAT = DXGI_FORMAT_R16G16_FLOAT;
constexpr DXGI_FORMAT DEPTH_FORMAT = DXGI_FORMAT_D32_FLOAT;

// Throws when a call has failed, and DeviceLost when the graphics card has stopped.
void check(HRESULT result, std::string_view action);

// Writes on the graphics card which pass has begun and which has ended, into memory that stays when the
// device is gone.
class PassMarks {
  public:
    static constexpr UINT SLOTS = 8, PASSES = 256;

    void create(ID3D12Device5& device); // Where the card cannot do it, nothing is marked.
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
        std::vector<const char*> names; // Literals.
        UINT ticket = 0;
    };
    void write(List& list, UINT place, D3D12_WRITEBUFFERIMMEDIATE_MODE mode) const;

    std::unique_ptr<void, Release> memory; // Goes last.
    ComPtr<ID3D12Heap> heap;
    Resource buffer;
    std::array<Slot, SLOTS> slots;
    UINT ticket = 0;
    bool recording = false;
};

class Descriptors {
  public:
    // Who reads a heap of image views. One that shaders see cannot be the source of a copy.
    enum class Use : std::uint8_t { shaders, copies };
    void create(ID3D12Device& device, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count, Use use = Use::shaders);
    [[nodiscard]] ID3D12DescriptorHeap* get() const { return heap.Get(); }
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE cpu(UINT index) const { return {first.ptr + SIZE_T(within(index)) * stride}; }
    // Only of a heap that shaders see. Every change of material asks for it.
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE gpu(UINT index) const { return {shown.ptr + UINT64(within(index)) * stride}; }
    [[nodiscard]] UINT count() const { return size; }

  private:
    [[nodiscard]] UINT within(UINT index) const {
        if (index >= size)
            throw std::out_of_range("Descriptor index");
        return index;
    }
    ComPtr<ID3D12DescriptorHeap> heap;
    D3D12_CPU_DESCRIPTOR_HANDLE first{}; // Where the heap starts. It never moves.
    D3D12_GPU_DESCRIPTOR_HANDLE shown{};
    UINT stride = 0, size = 0;
};

// What a new image or buffer holds before its first write.
enum class NewMemory : std::uint8_t {
    zeroed, // Zeros. Windows clears the memory before it gives it out.
    // Anything. Clear the full image on the graphics card before any other use of it. Zeros where Windows does not offer this.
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
    bool notZeroed = false; // New memory can come without being cleared, which is quicker.
    bool software = false;  // The processor draws (WARP).
    PassMarks marks;

    // Submissions own all referenced resources until their fence completes.
    [[nodiscard]] UINT64 submit(List& list);

    // Copies that the next submission runs before its own list, whoever makes it. A small change of the
    // scene then needs no submission of its own, and what has run serves the next one. Nothing is made
    // before the first use. A buffer is in COMMON when these commands begin and has to be in COMMON when
    // they end, because it does not fall back to that between two lists of one submission.
    // Throws DeviceLost when the graphics card has stopped.
    [[nodiscard]] List& ahead();
    struct Staged {
        ID3D12Resource* buffer = nullptr;
        UINT64 offset = 0;
        std::byte* data = nullptr; // Write only.
    };
    // Memory that those copies read. It serves again once the submission that runs them has finished.
    [[nodiscard]] Staged stage(UINT64 bytes);
    // After each change of `bytes`. Many changes without a frame between them do not pile up: from time to
    // time they are sent by themselves. This does not wait.
    void changed(UINT64 bytes);
    // Send what waits now, without waiting for it. Returns latest().
    UINT64 flush();
    // Drop what waits, for a change that was refused halfway.
    void forget() noexcept;
    void wait(UINT64 serial);
    // The latest submission, and whether one has finished on the GPU. Neither waits. On a lost device none has, because the
    // software adapter goes on with its work and still reads what the commands use.
    [[nodiscard]] UINT64 latest() const { return submitted; }
    [[nodiscard]] bool finished(UINT64 serial) const { return done() >= serial; }
    void drain();
    // Call this before what the commands use goes for good. It waits as drain() does. On a device that was removed there is
    // no fence to wait for, and the software adapter still has work, so the queue itself goes, which waits for that work.
    // Throws as drain() does, and so does each submission after it. Whoever has a Display calls Display::end instead.
    void end();
    void diagnostics();
    // Nothing while the device works.
    [[nodiscard]] std::optional<gpu::LostDevice> lost() const;
    // Whether somebody has heard that already. This does not ask the device.
    [[nodiscard]] bool stopped() const noexcept { return heardLost; }
    // Of any context that has stopped.
    [[nodiscard]] static std::optional<gpu::LostDevice> anyLost();
    [[nodiscard]] static bool any(); // Whether one exists now.
    [[nodiscard]] UINT64 allocated() const;
    // Keeps the object in the list of what lies in memory until it is gone. Does nothing unless Choice::follow.
    void follow(ID3D12Object& object, std::string label, render::MemoryKind kind, UINT64 bytes,
                render::MemoryHeap heap = render::MemoryHeap::device) const;
    [[nodiscard]] render::MemoryReport memory() const;
    [[nodiscard]] VendorSession* presentation() const { return vendorOwner.get(); }
    [[nodiscard]] upscale::vendor::TransportOwner* vendors() const { return vendorOwner ? &vendorOwner->transport() : nullptr; }
    // Called while the presentation chain still exists, then again harmlessly at Context teardown.
    void stopVendors() noexcept;
    [[nodiscard]] Resource create(const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state,
                                  D3D12_HEAP_TYPE heap, std::wstring_view label,
                                  const D3D12_CLEAR_VALUE* clear = nullptr, NewMemory holds = NewMemory::zeroed) const;
    // What buffer() adds to the size that it is asked for. See CONSTANT_REACH.
    [[nodiscard]] UINT64 reach(D3D12_HEAP_TYPE heap) const { return software && heap == D3D12_HEAP_TYPE_UPLOAD ? CONSTANT_REACH : 0; }
    // The buffer can be larger than `bytes`. Copy the size that you asked for, not the one of its description.
    [[nodiscard]] Resource buffer(UINT64 bytes, D3D12_RESOURCE_STATES state, D3D12_HEAP_TYPE heap,
                                  std::wstring_view label,
                                  D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) const;
    // The same, or nothing without memory for it. Anything else that goes wrong throws. For what a frame can do without.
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
    // The latest submission that has finished. A fence of a lost device names the largest number of all.
    [[nodiscard]] UINT64 done() const {
        const auto value = fence->GetCompletedValue();
        return value == UINT64_MAX ? 0 : value;
    }
    struct Ahead;
    std::unique_ptr<Ahead> copies;
    UINT64 send(List* list);
    std::shared_ptr<struct FollowedMemory> followed;
    mutable std::atomic_bool heardLost{};
    std::map<std::string, unsigned> heard; // Messages of the debug layer, and how often each came.
    bool vendorsStopped = false;
    // Passes the stored messages on and returns the first error.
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

} // namespace engine::gpu::d3d12
