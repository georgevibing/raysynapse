#include "context.hpp"
#include "../../render/profile.hpp"
#include <cstdio>
#include <format>
#include <limits>
#include <stdexcept>
#include <system_error>
#include <vector>

namespace engine::gpu::d3d12 {

void check(HRESULT result, std::string_view action) {
    if (FAILED(result))
        throw std::runtime_error(
            std::format("{} failed (HRESULT 0x{:08X})", action, static_cast<unsigned>(result)));
}

void Descriptors::create(ID3D12Device& device, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count) {
    D3D12_DESCRIPTOR_HEAP_DESC desc{};
    desc.Type = type;
    desc.NumDescriptors = count;
    if (type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV)
        desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    check(device.CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap)), "Create descriptor heap");
    stride = device.GetDescriptorHandleIncrementSize(type);
    size = count;
}

D3D12_CPU_DESCRIPTOR_HANDLE Descriptors::cpu(UINT index) const {
    if (index >= size)
        throw std::out_of_range("CPU descriptor index");
    return {heap->GetCPUDescriptorHandleForHeapStart().ptr + SIZE_T(index) * stride};
}

D3D12_GPU_DESCRIPTOR_HANDLE Descriptors::gpu(UINT index) const {
    if (index >= size)
        throw std::out_of_range("GPU descriptor index");
    return {heap->GetGPUDescriptorHandleForHeapStart().ptr + UINT64(index) * stride};
}

Context::Context(bool validate, DXGI_GPU_PREFERENCE preference) {
    if (validate) {
        ComPtr<ID3D12Debug> debug;
        check(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)), "Enable Graphics Tools validation");
        debug->EnableDebugLayer();
    }
    check(CreateDXGIFactory2(validate ? DXGI_CREATE_FACTORY_DEBUG : 0U, IID_PPV_ARGS(&factory)),
          "Create DXGI factory");
    for (UINT index = 0;; ++index) {
        ComPtr<IDXGIAdapter3> candidate;
        const HRESULT result =
            factory->EnumAdapterByGpuPreference(index, preference, IID_PPV_ARGS(&candidate));
        if (result == DXGI_ERROR_NOT_FOUND)
            break;
        check(result, "Enumerate DXGI adapters");
        DXGI_ADAPTER_DESC1 desc{};
        check(candidate->GetDesc1(&desc), "Query adapter");
        if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0)
            continue;
        char utf8[512]{};
        if (WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, utf8, sizeof(utf8), nullptr, nullptr) == 0)
            throw std::runtime_error("Invalid DXGI adapter name");
        const HRESULT made = D3D12CreateDevice(candidate.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&gpu));
        if (FAILED(made)) {
            // A busy card can refuse. Another one is slower and draws a slightly different picture.
            std::fprintf(stderr, "%s did not start Direct3D 12 (0x%08lX). Looking for another graphics card.\n", utf8,
                         static_cast<unsigned long>(made));
            continue;
        }
        D3D12_FEATURE_DATA_SHADER_MODEL shaders{D3D_SHADER_MODEL_6_5};
        if (FAILED(gpu->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaders, sizeof(shaders))) ||
            shaders.HighestShaderModel < D3D_SHADER_MODEL_6_5) {
            gpu.Reset();
            continue;
        }
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
        raytracing =
            SUCCEEDED(gpu->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options))) &&
            options.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1;
        D3D12_FEATURE_DATA_D3D12_OPTIONS7 newer{}; // Windows that knows them knows the flag.
        notZeroed = SUCCEEDED(gpu->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &newer, sizeof(newer)));
        adapter = std::move(candidate);
        name = utf8;
        break;
    }
    if (!adapter)
        throw std::runtime_error("A hardware Direct3D 12 adapter with Shader Model 6.5 is required");
    if (validate)
        check(gpu.As(&info), "Query D3D12 validation messages");
    BOOL canTear = FALSE;
    tearing = SUCCEEDED(factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &canTear,
                                                     sizeof(canTear))) &&
              canTear;
    D3D12_COMMAND_QUEUE_DESC desc{};
    desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    check(gpu->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "Create graphics queue");
    check(queue->GetTimestampFrequency(&frequency), "Query GPU timestamp frequency");
    check(gpu->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "Create fence");
    event.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!event)
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Fence event");
}

Context::~Context() {
    try {
        wait(submitted);
        diagnostics();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
    }
}

UINT64 Context::submit(List& list) {
    check(list.Close(), "Close command list");
    ID3D12CommandList* batch[] = {&list};
    queue->ExecuteCommandLists(1, batch);
    check(queue->Signal(fence.Get(), submitted + 1), "Signal graphics queue");
    return ++submitted;
}

void Context::wait(UINT64 serial) {
    if (fence->GetCompletedValue() < serial) {
        const render::Zone zone("Wait for the graphics card", render::ZoneKind::wait);
        check(fence->SetEventOnCompletion(serial, event.get()), "Set graphics queue event");
        const auto result = WaitForSingleObject(event.get(), INFINITE);
        if (result != WAIT_OBJECT_0)
            throw std::runtime_error("GPU fence wait failed");
    }
    if (fence->GetCompletedValue() == std::numeric_limits<UINT64>::max()) {
        diagnostics();
        check(gpu->GetDeviceRemovedReason(), "Graphics device lost");
    }
}

void Context::drain() {
    check(queue->Signal(fence.Get(), submitted + 1), "Flush graphics queue");
    wait(++submitted);
    diagnostics();
}

void Context::diagnostics() {
    if (!info)
        return;
    bool error = false;
    const auto count = info->GetNumStoredMessagesAllowedByRetrievalFilter();
    for (UINT64 i = 0; i < count; ++i) {
        SIZE_T size = 0;
        check(info->GetMessage(i, nullptr, &size), "Query validation length");
        std::vector<std::byte> bytes(size);
        auto* msg = reinterpret_cast<D3D12_MESSAGE*>(bytes.data());
        check(info->GetMessage(i, msg, &size), "Query validation");
        if (msg->Severity <= D3D12_MESSAGE_SEVERITY_WARNING)
            std::fprintf(stderr, "D3D12 [%u] %s\n", static_cast<unsigned>(msg->ID), msg->pDescription);
        error |= msg->Severity <= D3D12_MESSAGE_SEVERITY_ERROR;
    }
    info->ClearStoredMessages();
    if (error)
        throw std::runtime_error("D3D12 validation error");
}

UINT64 Context::allocated() const {
    DXGI_QUERY_VIDEO_MEMORY_INFO usage{};
    // Some adapters do not expose memory budgets. Profiling is optional.
    return SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &usage))
               ? usage.CurrentUsage
               : 0;
}

Resource Context::create(const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state, D3D12_HEAP_TYPE heap,
                         std::wstring_view label, const D3D12_CLEAR_VALUE* clear) const {
    Resource result;
    D3D12_HEAP_PROPERTIES props{};
    props.Type = heap;
    props.CreationNodeMask = props.VisibleNodeMask = 1;
    check(gpu->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc, state, clear,
                                       IID_PPV_ARGS(&result)),
          "Create GPU resource");
    check(result->SetName(std::wstring(label).c_str()), "Label GPU resource");
    return result;
}

D3D12_RESOURCE_DESC bufferDesc(UINT64 bytes, D3D12_RESOURCE_FLAGS flags) {
    if (bytes == 0)
        throw std::invalid_argument("Empty GPU buffer");
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = bytes;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = flags;
    return desc;
}

Resource Context::buffer(UINT64 bytes, D3D12_RESOURCE_STATES state, D3D12_HEAP_TYPE heap,
                         std::wstring_view label, D3D12_RESOURCE_FLAGS flags) const {
    return create(bufferDesc(bytes, flags), state, heap, label);
}

ComPtr<ID3D12CommandAllocator> Context::allocator() const {
    ComPtr<ID3D12CommandAllocator> result;
    check(gpu->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&result)),
          "Create command allocator");
    return result;
}

ComPtr<List> Context::commandList(ID3D12CommandAllocator& owner) const {
    ComPtr<List> result;
    check(gpu->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, &owner, nullptr, IID_PPV_ARGS(&result)),
          "Create graphics command list");
    return result;
}

D3D12_RESOURCE_DESC imageDesc(UINT width, UINT height, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags,
                              UINT16 levels, UINT16 layers) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Format = format;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = layers;
    desc.MipLevels = levels;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    return desc;
}

void transition(List& list, ID3D12Resource& resource, D3D12_RESOURCE_STATES before,
                D3D12_RESOURCE_STATES after) {
    if (before == after)
        return;
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {&resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    list.ResourceBarrier(1, &barrier);
}

Mapping::Mapping(ID3D12Resource& buffer, D3D12_RANGE read) : owner(buffer), readOnly(read.End > 0) {
    check(owner.Map(0, &read, &address), "Map graphics buffer");
}

Mapping::~Mapping() {
    constexpr D3D12_RANGE empty{};
    owner.Unmap(0, readOnly ? &empty : nullptr);
}

} // namespace engine::gpu::d3d12
