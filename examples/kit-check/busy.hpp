// SPDX-License-Identifier: MIT
#pragma once
// Some milliseconds of copies between two frames that are timed, on a device of their own. A card with little to
// do lowers its clock, and the faster way to draw would then be timed on a slower card.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <algorithm>
#include <chrono>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <functional>
#include <stdexcept>
#include <wrl/client.h>

namespace costcheck {
class Busy {
    template <class T>
    using Ptr = Microsoft::WRL::ComPtr<T>;
    static void check(HRESULT result) {
        if (FAILED(result))
            throw std::runtime_error("The load between timed frames failed");
    }
    static constexpr UINT64 SIZE = 128u << 20;
    Ptr<ID3D12Device> gpu;
    Ptr<ID3D12CommandQueue> queue;
    Ptr<ID3D12CommandAllocator> memory;
    Ptr<ID3D12GraphicsCommandList> list;
    Ptr<ID3D12Resource> from, to;
    Ptr<ID3D12Fence> fence;
    UINT64 serial = 0;
    int rounds = 1;

  public:
    Busy() {
        Ptr<IDXGIFactory6> factory;
        Ptr<IDXGIAdapter1> adapter;
        check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)));
        check(factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)));
        check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&gpu)));
        const D3D12_COMMAND_QUEUE_DESC desc{.Type = D3D12_COMMAND_LIST_TYPE_DIRECT};
        check(gpu->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)));
        check(gpu->CreateCommandAllocator(desc.Type, IID_PPV_ARGS(&memory)));
        check(gpu->CreateCommandList(0, desc.Type, memory.Get(), nullptr, IID_PPV_ARGS(&list)));
        check(list->Close());
        check(gpu->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
        const D3D12_HEAP_PROPERTIES heap{.Type = D3D12_HEAP_TYPE_DEFAULT};
        const D3D12_RESOURCE_DESC buffer{.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER, .Width = SIZE, .Height = 1, .DepthOrArraySize = 1,
                                         .MipLevels = 1, .SampleDesc = {1, 0}, .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
        for (auto& one : {std::ref(from), std::ref(to)})
            check(gpu->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                               IID_PPV_ARGS(one.get().ReleaseAndGetAddressOf())));
    }
    // Returns when the card is done, after about 10 ms.
    void operator()() {
        check(memory->Reset());
        check(list->Reset(memory.Get(), nullptr));
        for (int i = 0; i < rounds; ++i)
            list->CopyBufferRegion(to.Get(), 0, from.Get(), 0, SIZE);
        check(list->Close());
        ID3D12CommandList* const lists[]{list.Get()};
        const auto start = std::chrono::steady_clock::now();
        queue->ExecuteCommandLists(1, lists);
        check(queue->Signal(fence.Get(), ++serial));
        check(fence->SetEventOnCompletion(serial, nullptr));
        const std::chrono::duration<double, std::milli> took = std::chrono::steady_clock::now() - start;
        rounds = std::clamp(int(rounds * std::min(2., 10 / took.count())), 1, 500);
    }
};
} // namespace costcheck
