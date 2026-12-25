#pragma once

#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace engine::gpu::d3d12 {

using Microsoft::WRL::ComPtr;
using Resource = ComPtr<ID3D12Resource>;
using List = ID3D12GraphicsCommandList4;
using GpuAddress = D3D12_GPU_VIRTUAL_ADDRESS;
constexpr UINT FRAME_COUNT = 3;
constexpr DXGI_FORMAT OUTPUT_FORMAT = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr DXGI_FORMAT HDR_FORMAT = DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr DXGI_FORMAT VELOCITY_FORMAT = DXGI_FORMAT_R16G16_FLOAT;
constexpr DXGI_FORMAT DEPTH_FORMAT = DXGI_FORMAT_D32_FLOAT;

void check(HRESULT result, std::string_view action);

class Descriptors {
  public:
    void create(ID3D12Device& device, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count);
    [[nodiscard]] ID3D12DescriptorHeap* get() const { return heap.Get(); }
    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE cpu(UINT index) const;
    [[nodiscard]] D3D12_GPU_DESCRIPTOR_HANDLE gpu(UINT index) const;
    [[nodiscard]] UINT count() const { return size; }

  private:
    ComPtr<ID3D12DescriptorHeap> heap;
    UINT stride = 0, size = 0;
};

class Context {
  public:
    explicit Context(bool validate, DXGI_GPU_PREFERENCE preference = DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE);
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

    // Submissions own all referenced resources until their fence completes.
    [[nodiscard]] UINT64 submit(List& list);
    void wait(UINT64 serial);
    // The latest submission, and whether one has finished on the GPU. Neither waits.
    [[nodiscard]] UINT64 latest() const { return submitted; }
    [[nodiscard]] bool finished(UINT64 serial) const { return fence->GetCompletedValue() >= serial; }
    void drain();
    void diagnostics();
    [[nodiscard]] UINT64 allocated() const;
    [[nodiscard]] Resource create(const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state,
                                  D3D12_HEAP_TYPE heap, std::wstring_view label,
                                  const D3D12_CLEAR_VALUE* clear = nullptr) const;
    [[nodiscard]] Resource buffer(UINT64 bytes, D3D12_RESOURCE_STATES state, D3D12_HEAP_TYPE heap,
                                  std::wstring_view label,
                                  D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) const;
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
