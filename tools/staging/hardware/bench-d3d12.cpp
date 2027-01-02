// SPDX-License-Identifier: MIT
#include "bench.hpp"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>

namespace hardware {
namespace {
using Microsoft::WRL::ComPtr;
constexpr auto color = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr UINT stamps = 16;

void check(HRESULT result, const char* action) {
    if (SUCCEEDED(result)) return;
    char code[16]{};
    std::snprintf(code, sizeof(code), "%08lx", static_cast<unsigned long>(result));
    throw std::runtime_error(std::string(action) + " failed with 0x" + code);
}
D3D12_RESOURCE_STATES native(State state) {
    switch (state.access) {
    case Access::sample: return D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    case Access::storageRead:
    case Access::storageWrite:
    case Access::atomic: return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    case Access::color: return D3D12_RESOURCE_STATE_RENDER_TARGET;
    case Access::copySource: return D3D12_RESOURCE_STATE_COPY_SOURCE;
    case Access::copyTarget: return D3D12_RESOURCE_STATE_COPY_DEST;
    case Access::indirect: return D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
    case Access::present: return D3D12_RESOURCE_STATE_PRESENT;
    default: throw Unsupported("No Direct3D 12 state for this access");
    }
}
D3D12_RESOURCE_STATES native(std::span<const State> states) {
    const auto first = native(states.front());
    for (auto state : states)
        if (native(state) != first) throw std::logic_error("One barrier cannot name several Direct3D 12 states");
    return first;
}

template<class Base> struct Resource : Base {
    ComPtr<ID3D12Resource> resource;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
};
struct NativeWords final : Resource<Words> { Memory kind{}; };
struct NativePicture final : Resource<Picture> {
    std::shared_ptr<Block> block; // Released after the resource in it.
    D3D12_CPU_DESCRIPTOR_HANDLE target{};
    ~NativePicture() { resource.Reset(); }
};
struct NativeBlock final : Block { ComPtr<ID3D12Heap> heap; };
struct NativeKernel final : Kernel { ComPtr<ID3D12PipelineState> pipeline; };
struct NativeRaster final : Raster { ComPtr<ID3D12PipelineState> pipeline; };
struct NativeSurface final : Surface {
    HWND window{};
    ComPtr<IDXGISwapChain3> chain;
    std::shared_ptr<Picture> held;
    ~NativeSurface() {
        held.reset();
        chain.Reset();
        if (window) DestroyWindow(window);
    }
};

struct Machine {
    ComPtr<IDXGIFactory6> factory;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12DescriptorHeap> views, targets;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12CommandSignature> dispatch, draw;
    ComPtr<ID3D12QueryHeap> clock;
    std::string name;
    UINT viewStep = 0, targetStep = 0, viewCount = 0, targetCount = 0;
    std::uint64_t serial = 0;
};

// Direct3D 12 keeps no reference from a list to its resources. The caller holds them until the fence.
class NativeCommands final : public Commands {
  public:
    explicit NativeCommands(Machine& m) : gpu(m) {
        check(gpu.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "Create allocator");
        ComPtr<ID3D12GraphicsCommandList> first;
        check(gpu.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&first)), "Create list");
        check(first.As(&list), "Render pass commands");
        ID3D12DescriptorHeap* heaps[]{gpu.views.Get()};
        list->SetDescriptorHeaps(1, heaps);
    }
    void transition(Object& object, std::span<const State> before, std::span<const State> after) override {
        // Buffers start a list in COMMON and take the state of their first use without a command.
        if (auto* words = dynamic_cast<NativeWords*>(&object)) {
            if (words->kind != Memory::device) return;
            touched.push_back(words);
            // The last use took the buffer out of COMMON without a command.
            if (words->state == D3D12_RESOURCE_STATE_COMMON && !before.empty()) words->state = native(before);
            change(words->resource.Get(), words->state, native(after), words->state == D3D12_RESOURCE_STATE_COMMON);
            return;
        }
        auto& picture = dynamic_cast<NativePicture&>(object);
        if (!before.empty() && picture.state != native(before)) throw std::logic_error("The plan names another state than the picture has");
        change(picture.resource.Get(), picture.state, native(after), false);
    }
    void alias(Picture& prior, std::span<const State> before, Picture& next, std::span<const State> after) override {
        auto& a = dynamic_cast<NativePicture&>(prior);
        auto& b = dynamic_cast<NativePicture&>(next);
        if (a.state != native(before.back())) throw std::logic_error("The plan names another state than the prior picture has");
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
        barrier.Aliasing = {a.resource.Get(), b.resource.Get()};
        list->ResourceBarrier(1, &barrier);
        change(b.resource.Get(), b.state, native(after), false);
    }
    void dispatch(Kernel& kernel, std::span<const Bound> bound, rhi::Groups groups) override {
        set(kernel, bound);
        list->Dispatch(groups.x, groups.y, groups.z);
    }
    void dispatchIndirect(Kernel& kernel, std::span<const Bound> bound, Words& arguments, std::uint64_t offset) override {
        set(kernel, bound);
        list->ExecuteIndirect(gpu.dispatch.Get(), 1, dynamic_cast<NativeWords&>(arguments).resource.Get(), offset, nullptr, 0);
    }
    void begin(Picture& picture, Load load, Store store, std::span<const float, 4> clear, const Clock* clock) override {
        auto& target = dynamic_cast<NativePicture&>(picture);
        D3D12_RENDER_PASS_RENDER_TARGET_DESC desc{};
        desc.cpuDescriptor = target.target;
        desc.BeginningAccess.Type = load == Load::load ? D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_PRESERVE
            : load == Load::clear ? D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR : D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_DISCARD;
        desc.BeginningAccess.Clear.ClearValue.Format = color;
        std::copy(clear.begin(), clear.end(), desc.BeginningAccess.Clear.ClearValue.Color);
        desc.EndingAccess.Type = store == Store::store ? D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE
                                                       : D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_DISCARD;
        if (clock) list->EndQuery(gpu.clock.Get(), D3D12_QUERY_TYPE_TIMESTAMP, clock->first);
        running = clock ? *clock : Clock{UINT_MAX, UINT_MAX};
        list->BeginRenderPass(1, &desc, nullptr, D3D12_RENDER_PASS_FLAG_NONE);
        const D3D12_VIEWPORT view{0, 0, float(target.extent.width), float(target.extent.height), 0, 1};
        const D3D12_RECT rect{0, 0, LONG(target.extent.width), LONG(target.extent.height)};
        list->RSSetViewports(1, &view);
        list->RSSetScissorRects(1, &rect);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    }
    void end() override {
        list->EndRenderPass();
        if (running.last != UINT_MAX) list->EndQuery(gpu.clock.Get(), D3D12_QUERY_TYPE_TIMESTAMP, running.last);
    }
    void draw(Raster& raster, std::span<const Bound> bound) override {
        list->SetGraphicsRootSignature(gpu.root.Get());
        list->SetPipelineState(dynamic_cast<NativeRaster&>(raster).pipeline.Get());
        if (!bound.empty()) list->SetGraphicsRootDescriptorTable(0, table(bound));
        list->DrawInstanced(3, 1, 0, 0);
    }
    void bind(Raster& raster, Words& vertices, unsigned stride, Words& indices) override {
        list->SetGraphicsRootSignature(gpu.root.Get());
        list->SetPipelineState(dynamic_cast<NativeRaster&>(raster).pipeline.Get());
        const D3D12_VERTEX_BUFFER_VIEW v{address(vertices), UINT(vertices.bytes), stride};
        const D3D12_INDEX_BUFFER_VIEW i{address(indices), UINT(indices.bytes), DXGI_FORMAT_R16_UINT};
        list->IASetVertexBuffers(0, 1, &v);
        list->IASetIndexBuffer(&i);
    }
    void drawIndexed(unsigned count) override { list->DrawIndexedInstanced(count, 1, 0, 0, 0); }
    void drawIndirect(Words& arguments, std::uint64_t offset) override {
        list->ExecuteIndirect(gpu.draw.Get(), 1, dynamic_cast<NativeWords&>(arguments).resource.Get(), offset, nullptr, 0);
    }
    void copy(Words& from, Words& to, std::uint64_t bytes) override {
        list->CopyBufferRegion(dynamic_cast<NativeWords&>(to).resource.Get(), 0, dynamic_cast<NativeWords&>(from).resource.Get(), 0, bytes);
    }
    void copy(Picture& from, Words& to) override {
        const auto layout = Bench::footprint(from.extent);
        D3D12_TEXTURE_COPY_LOCATION source{}, target{};
        source.pResource = dynamic_cast<NativePicture&>(from).resource.Get();
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        target.pResource = dynamic_cast<NativeWords&>(to).resource.Get();
        target.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        target.PlacedFootprint.Footprint = {color, from.extent.width, from.extent.height, 1, layout.rowPitch};
        list->CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
    }
    void resolve(Clock clock, Words& to) override {
        list->ResolveQueryData(gpu.clock.Get(), D3D12_QUERY_TYPE_TIMESTAMP, clock.first, clock.last - clock.first + 1,
                               dynamic_cast<NativeWords&>(to).resource.Get(), 0);
    }

    void close() {
        check(list->Close(), "Close list");
        for (auto* words : touched) words->state = D3D12_RESOURCE_STATE_COMMON;
    }
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList4> list;

  private:
    void change(ID3D12Resource* resource, D3D12_RESOURCE_STATES& now, D3D12_RESOURCE_STATES next, bool promoted) {
        D3D12_RESOURCE_BARRIER barrier{};
        if (now == next) {
            if (next != D3D12_RESOURCE_STATE_UNORDERED_ACCESS) return;
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
            barrier.UAV.pResource = resource;
        } else {
            barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, now, next};
        }
        now = next;
        if (!promoted) list->ResourceBarrier(1, &barrier);
    }
    static D3D12_GPU_VIRTUAL_ADDRESS address(Words& words) {
        return dynamic_cast<NativeWords&>(words).resource->GetGPUVirtualAddress();
    }
    void set(Kernel& kernel, std::span<const Bound> bound) {
        list->SetComputeRootSignature(gpu.root.Get());
        list->SetPipelineState(dynamic_cast<NativeKernel&>(kernel).pipeline.Get());
        list->SetComputeRootDescriptorTable(0, table(bound));
    }
    D3D12_GPU_DESCRIPTOR_HANDLE table(std::span<const Bound> bound) {
        const auto first = gpu.viewCount;
        gpu.viewCount += slotCount;
        if (gpu.viewCount > gpu.views->GetDesc().NumDescriptors) throw std::length_error("Descriptor heap is full");
        for (const auto& b : bound) {
            auto at = gpu.views->GetCPUDescriptorHandleForHeapStart();
            at.ptr += SIZE_T(first + b.slot) * gpu.viewStep;
            if (b.slot >= firstWords) {
                auto& words = dynamic_cast<NativeWords&>(*b.object);
                D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
                view.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
                view.Buffer.NumElements = UINT(words.bytes / 4);
                view.Buffer.StructureByteStride = 4;
                gpu.device->CreateUnorderedAccessView(words.resource.Get(), nullptr, &view, at);
            } else if (b.slot >= firstStore) {
                gpu.device->CreateUnorderedAccessView(dynamic_cast<NativePicture&>(*b.object).resource.Get(), nullptr, nullptr, at);
            } else {
                gpu.device->CreateShaderResourceView(dynamic_cast<NativePicture&>(*b.object).resource.Get(), nullptr, at);
            }
        }
        auto result = gpu.views->GetGPUDescriptorHandleForHeapStart();
        result.ptr += UINT64(first) * gpu.viewStep;
        return result;
    }

    Machine& gpu;
    Clock running{};
    std::vector<NativeWords*> touched;
};

class NativeBench final : public Bench {
  public:
    explicit NativeBench(Options options) {
        check(CreateDXGIFactory2(0, IID_PPV_ARGS(&gpu.factory)), "Create factory");
        for (UINT i = 0; !gpu.device; ++i) {
            ComPtr<IDXGIAdapter1> adapter;
            check(gpu.factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)), "Find a hardware adapter");
            DXGI_ADAPTER_DESC1 desc{};
            check(adapter->GetDesc1(&desc), "Describe adapter");
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&gpu.device)))) continue;
            char text[256]{};
            WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, text, sizeof(text), nullptr, nullptr);
            gpu.name = text;
        }
        D3D12_COMMAND_QUEUE_DESC queue{};
        check(gpu.device->CreateCommandQueue(&queue, IID_PPV_ARGS(&gpu.queue)), "Create queue");
        check(gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gpu.fence)), "Create fence");
        const D3D12_DESCRIPTOR_HEAP_DESC views{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 4096, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        const D3D12_DESCRIPTOR_HEAP_DESC targets{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 512, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        check(gpu.device->CreateDescriptorHeap(&views, IID_PPV_ARGS(&gpu.views)), "Create view heap");
        check(gpu.device->CreateDescriptorHeap(&targets, IID_PPV_ARGS(&gpu.targets)), "Create target heap");
        gpu.viewStep = gpu.device->GetDescriptorHandleIncrementSize(views.Type);
        gpu.targetStep = gpu.device->GetDescriptorHandleIncrementSize(targets.Type);

        const D3D12_DESCRIPTOR_RANGE ranges[]{{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, firstStore, 0, 0, 0},
                                              {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, slotCount - firstStore, 0, 0, firstStore}};
        D3D12_ROOT_PARAMETER parameter{};
        parameter.DescriptorTable = {2, ranges};
        const D3D12_ROOT_SIGNATURE_DESC root{1, &parameter, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT};
        ComPtr<ID3DBlob> blob;
        check(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr), "Serialize layout");
        check(gpu.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&gpu.root)), "Create layout");
        const auto signature = [&](D3D12_INDIRECT_ARGUMENT_TYPE type, UINT stride, ComPtr<ID3D12CommandSignature>& out) {
            D3D12_INDIRECT_ARGUMENT_DESC argument{};
            argument.Type = type;
            const D3D12_COMMAND_SIGNATURE_DESC desc{stride, 1, &argument, 0};
            check(gpu.device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&out)), "Create command signature");
        };
        signature(D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH, sizeof(D3D12_DISPATCH_ARGUMENTS), gpu.dispatch);
        signature(D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED, sizeof(D3D12_DRAW_INDEXED_ARGUMENTS), gpu.draw);
        if (options.clock) {
            const D3D12_QUERY_HEAP_DESC queries{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, stamps, 0};
            check(gpu.device->CreateQueryHeap(&queries, IID_PPV_ARGS(&gpu.clock)), "Create query heap");
        }
    }
    ~NativeBench() { finish(); }

    std::string name() const override { return gpu.name; }
    bool shares() const override { return true; }
    double tick() const override {
        UINT64 frequency = 0;
        check(gpu.queue->GetTimestampFrequency(&frequency), "Timestamp frequency");
        return 1e9 / double(frequency);
    }
    bool supports(Format format, Access access) const override {
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format == Format::rgba8 ? color : DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, {}, {}};
        check(gpu.device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support)), "Ask for format support");
        const auto need = access == Access::storageWrite ? D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW
            : access == Access::color ? D3D12_FORMAT_SUPPORT1_RENDER_TARGET : D3D12_FORMAT_SUPPORT1_SHADER_LOAD;
        return (support.Support1 & need) != 0;
    }

    std::shared_ptr<Words> words(Memory kind, std::uint64_t bytes, std::span<const std::byte> initial) override {
        auto words = std::make_shared<NativeWords>();
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = bytes;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (kind == Memory::device) desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = kind == Memory::upload ? D3D12_HEAP_TYPE_UPLOAD : kind == Memory::device ? D3D12_HEAP_TYPE_DEFAULT : D3D12_HEAP_TYPE_READBACK;
        words->state = kind == Memory::upload ? D3D12_RESOURCE_STATE_GENERIC_READ
            : kind == Memory::device ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_COPY_DEST;
        check(gpu.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, words->state, nullptr, IID_PPV_ARGS(&words->resource)), "Create buffer");
        words->kind = kind;
        words->bytes = bytes;
        words->handle = words->memory = reinterpret_cast<std::uint64_t>(words->resource.Get());
        if (!initial.empty()) {
            void* mapped = nullptr;
            const D3D12_RANGE nothing{};
            check(words->resource->Map(0, &nothing, &mapped), "Map buffer");
            std::memcpy(mapped, initial.data(), initial.size());
            words->resource->Unmap(0, nullptr);
        }
        return words;
    }
    std::uint64_t need(rhi::Extent extent) const override {
        const auto desc = describe(extent, color, false);
        const auto info = gpu.device->GetResourceAllocationInfo(0, 1, &desc);
        return (info.SizeInBytes + 65535) / 65536 * 65536;
    }
    std::shared_ptr<Block> block(std::uint64_t bytes) override {
        auto block = std::make_shared<NativeBlock>();
        D3D12_HEAP_DESC desc{};
        desc.SizeInBytes = bytes;
        desc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
        desc.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
        check(gpu.device->CreateHeap(&desc, IID_PPV_ARGS(&block->heap)), "Create heap");
        block->bytes = bytes;
        block->handle = block->memory = reinterpret_cast<std::uint64_t>(block->heap.Get());
        return block;
    }
    std::shared_ptr<Picture> picture(rhi::Extent extent, Format format) override {
        if (!supports(format, Access::storageWrite)) throw Unsupported("This device cannot store to the picture format");
        auto picture = std::make_shared<NativePicture>();
        const auto desc = describe(extent, format == Format::rgba8 ? color : DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, true);
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        check(gpu.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&picture->resource)), "Create picture");
        picture->memory = reinterpret_cast<std::uint64_t>(picture->resource.Get());
        picture->bytes = gpu.device->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
        target(*picture);
        return finish(picture, extent);
    }
    std::shared_ptr<Picture> picture(rhi::Extent extent, std::shared_ptr<Block> block, std::uint64_t offset) override {
        auto picture = std::make_shared<NativePicture>();
        const auto desc = describe(extent, color, false);
        check(gpu.device->CreatePlacedResource(dynamic_cast<NativeBlock&>(*block).heap.Get(), offset, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&picture->resource)), "Place picture");
        picture->memory = block->handle;
        picture->bytes = need(extent);
        picture->block = std::move(block);
        return finish(picture, extent);
    }
    std::shared_ptr<Kernel> kernel(std::span<const std::byte> code, std::span<const rhi::BindingSlot>) override {
        auto kernel = std::make_shared<NativeKernel>();
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = gpu.root.Get();
        desc.CS = {code.data(), code.size()};
        check(gpu.device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&kernel->pipeline)), "Create kernel");
        kernel->handle = reinterpret_cast<std::uint64_t>(kernel->pipeline.Get());
        return kernel;
    }
    std::shared_ptr<Raster> raster(std::span<const std::byte> vertex, std::span<const std::byte> fragment,
                                   std::span<const rhi::BindingSlot>, bool vertices) override {
        auto raster = std::make_shared<NativeRaster>();
        const D3D12_INPUT_ELEMENT_DESC inputs[]{
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32_FLOAT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0}};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = gpu.root.Get();
        desc.VS = {vertex.data(), vertex.size()};
        desc.PS = {fragment.data(), fragment.size()};
        if (vertices) desc.InputLayout = {inputs, 2};
        desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable = TRUE;
        desc.SampleMask = UINT_MAX;
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets = 1;
        desc.RTVFormats[0] = color;
        desc.SampleDesc.Count = 1;
        check(gpu.device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&raster->pipeline)), "Create raster program");
        raster->handle = reinterpret_cast<std::uint64_t>(raster->pipeline.Get());
        return raster;
    }

    std::shared_ptr<Surface> surface(rhi::Extent extent) override {
        auto surface = std::make_shared<NativeSurface>();
        WNDCLASSW type{};
        type.lpfnWndProc = DefWindowProcW;
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = L"hardware-check";
        RegisterClassW(&type);
        surface->window = CreateWindowExW(0, type.lpszClassName, L"Hardware check", WS_POPUP, 0, 0, int(extent.width), int(extent.height), nullptr, nullptr, type.hInstance, nullptr);
        if (!surface->window) throw std::runtime_error("Cannot create a window");
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = extent.width;
        desc.Height = extent.height;
        desc.Format = color;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        ComPtr<IDXGISwapChain1> chain;
        check(gpu.factory->CreateSwapChainForHwnd(gpu.queue.Get(), surface->window, &desc, nullptr, nullptr, &chain), "Create swap chain");
        check(chain.As(&surface->chain), "Swap chain interface");
        surface->extent = extent;
        return surface;
    }
    void resize(Surface& surface, rhi::Extent extent) override {
        auto& s = dynamic_cast<NativeSurface&>(surface);
        s.held.reset();
        while (completed() < gpu.serial) Sleep(1); // No list may still name an old buffer.
        SetWindowPos(s.window, nullptr, 0, 0, int(extent.width), int(extent.height), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        RECT area{};
        GetClientRect(s.window, &area);
        s.extent = {std::uint32_t(area.right), std::uint32_t(area.bottom)};
        if (s.extent.width && s.extent.height)
            check(s.chain->ResizeBuffers(0, s.extent.width, s.extent.height, DXGI_FORMAT_UNKNOWN, 0), "Resize swap chain");
    }
    std::shared_ptr<Picture> acquire(Surface& surface) override {
        auto& s = dynamic_cast<NativeSurface&>(surface);
        if (!s.extent.width || !s.extent.height) return {};
        auto picture = std::make_shared<NativePicture>();
        check(s.chain->GetBuffer(s.chain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&picture->resource)), "Back buffer");
        target(*picture);
        s.held = picture;
        finish(picture, s.extent);
        return picture;
    }

    std::shared_ptr<Commands> record() override {
        return std::make_shared<NativeCommands>(gpu);
    }
    std::uint64_t submit(std::shared_ptr<Commands> commands, Surface*) override {
        auto& list = dynamic_cast<NativeCommands&>(*commands);
        list.close();
        ID3D12CommandList* lists[]{list.list.Get()};
        gpu.queue->ExecuteCommandLists(1, lists);
        check(gpu.queue->Signal(gpu.fence.Get(), ++gpu.serial), "Signal");
        return gpu.serial;
    }
    void present(Surface& surface) override {
        auto& s = dynamic_cast<NativeSurface&>(surface);
        check(s.chain->Present(0, 0), "Present");
        s.held.reset();
    }
    std::uint64_t completed() override {
        const auto value = gpu.fence->GetCompletedValue();
        if (value == UINT64_MAX) throw std::runtime_error("Direct3D 12 device lost");
        return value;
    }
    bool read(Words& words, std::span<std::byte> out) override {
        auto& source = dynamic_cast<NativeWords&>(words);
        void* mapped = nullptr;
        check(source.resource->Map(0, nullptr, &mapped), "Map readback");
        std::memcpy(out.data(), mapped, out.size());
        const D3D12_RANGE nothing{};
        source.resource->Unmap(0, &nothing);
        return true;
    }

    void finish() noexcept override {
        // A removed device has stopped.
        while (gpu.fence->GetCompletedValue() < gpu.serial && SUCCEEDED(gpu.device->GetDeviceRemovedReason())) Sleep(1);
    }

  private:
    static D3D12_RESOURCE_DESC describe(rhi::Extent extent, DXGI_FORMAT format, bool target) {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = extent.width;
        desc.Height = extent.height;
        desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (target) desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        return desc;
    }
    void target(NativePicture& picture) {
        if (gpu.targetCount == gpu.targets->GetDesc().NumDescriptors) throw std::length_error("Target heap is full");
        picture.target = gpu.targets->GetCPUDescriptorHandleForHeapStart();
        picture.target.ptr += SIZE_T(gpu.targetCount++) * gpu.targetStep;
        gpu.device->CreateRenderTargetView(picture.resource.Get(), nullptr, picture.target);
    }
    static std::shared_ptr<Picture> finish(const std::shared_ptr<NativePicture>& picture, rhi::Extent extent) {
        picture->extent = extent;
        picture->handle = reinterpret_cast<std::uint64_t>(picture->resource.Get());
        return picture;
    }
    Machine gpu;
};
} // namespace

std::unique_ptr<Bench> Bench::open(Options options) { return std::make_unique<NativeBench>(options); }
} // namespace hardware
