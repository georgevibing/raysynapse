// SPDX-License-Identifier: MIT
// Replaces entries in the interface tables of Direct3D 12 for this process only. The C declarations give each
// entry its type and its place.
#define CINTERFACE
#define D3D12_NO_HELPERS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <initguid.h> // The interface names live in this file.
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include "witness.hpp"
#include <algorithm>
#include <iostream>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

namespace hardware::witness {
namespace {
using Kind = Event::Kind;
constexpr GUID tombstone{0x6f1d3c52, 0x7a04, 0x4e8b, {0x91, 0x2c, 0x55, 0x0e, 0x4b, 0x37, 0xa8, 0x10}};

std::unordered_map<void*, void*> originals; // Table entry to the function that was there.
std::unordered_map<std::uint64_t, std::uint64_t> numbers;
std::map<D3D12_GPU_VIRTUAL_ADDRESS, std::pair<std::uint64_t, std::uint64_t>> addresses; // Start to size and number.
struct View { std::uint64_t object; Word word; };
std::unordered_map<SIZE_T, View> views;
std::unordered_map<void*, bool> dispatches; // Command signature to its kind.
struct Heap { SIZE_T cpu; UINT64 gpu; };
Heap bound{};
UINT step = 0;
UINT64 tables[2]{};
std::uint64_t vertices = 0, indices = 0, issued = 0;
std::vector<Event> events;
std::mutex creation; // For the calls that may come from several threads.

ID3D12Device* latest = nullptr;
std::vector<ID3D12InfoQueue*> logs; // One per device, with the debug layer only.
ID3D12Fence* gate = nullptr;
UINT64 gates = 0, opened = 0;
bool holding = false;
bool presenting = false; // DXGI submits work of its own in there.

template<class Function> Function next(Function& entry) { return reinterpret_cast<Function>(originals.at(&entry)); }
template<class Function> void hook(Function& entry, Function mine) {
    if (originals.contains(&entry)) return;
    DWORD old = 0;
    if (!VirtualProtect(&entry, sizeof(entry), PAGE_READWRITE, &old)) throw std::runtime_error("Cannot watch Direct3D 12");
    originals.emplace(&entry, reinterpret_cast<void*>(entry));
    entry = mine;
    VirtualProtect(&entry, sizeof(entry), old, &old);
}
#define NEXT(self, method) next((self)->lpVtbl->method)

Event& add(Kind kind, std::uint64_t object = 0) {
    auto& event = events.emplace_back();
    event.kind = kind;
    event.object = object;
    return event;
}
std::uint64_t find(const void* native) { return number(reinterpret_cast<std::uint64_t>(native)); }
std::uint64_t locate(D3D12_GPU_VIRTUAL_ADDRESS address) {
    auto it = addresses.upper_bound(address);
    if (it == addresses.begin()) return 0;
    --it;
    return address < it->first + it->second.first ? it->second.second : 0;
}
void use(std::uint64_t object, Word word) {
    auto& event = add(Kind::use, object);
    event.before = event.after = word;
}
Word word(D3D12_RESOURCE_STATES state) {
    if (state & D3D12_RESOURCE_STATE_UNORDERED_ACCESS) return Word::storage;
    if (state & D3D12_RESOURCE_STATE_RENDER_TARGET) return Word::color;
    if (state & (D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)) return Word::sampled;
    if (state & D3D12_RESOURCE_STATE_COPY_SOURCE) return Word::copySource;
    if (state & D3D12_RESOURCE_STATE_COPY_DEST) return Word::copyTarget;
    if (state & D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT) return Word::indirect;
    return Word::none; // COMMON is also the state for presentation.
}

// The runtime releases private data together with its owner. That is the moment the memory may go.
struct Tombstone {
    IUnknownVtbl* lpVtbl;
    LONG count;
    std::uint64_t object;
    Kind kind;
    D3D12_GPU_VIRTUAL_ADDRESS address;
};
HRESULT STDMETHODCALLTYPE tombQuery(IUnknown* self, REFIID, void** out) { *out = self; self->lpVtbl->AddRef(self); return S_OK; }
ULONG STDMETHODCALLTYPE tombAdd(IUnknown* self) { return ULONG(InterlockedIncrement(&reinterpret_cast<Tombstone*>(self)->count)); }
ULONG STDMETHODCALLTYPE tombRelease(IUnknown* self) {
    auto* stone = reinterpret_cast<Tombstone*>(self);
    const auto left = InterlockedDecrement(&stone->count);
    if (!left) {
        add(stone->kind, stone->object);
        if (stone->address) addresses.erase(stone->address);
        delete stone;
    }
    return ULONG(left);
}
IUnknownVtbl tombTable{tombQuery, tombAdd, tombRelease};

template<class Child> void watch(Child* child, Kind kind, std::uint64_t object, D3D12_GPU_VIRTUAL_ADDRESS address = 0) {
    auto* stone = new Tombstone{&tombTable, 1, object, kind, address};
    child->lpVtbl->SetPrivateDataInterface(child, tombstone, reinterpret_cast<IUnknown*>(stone));
    tombRelease(reinterpret_cast<IUnknown*>(stone));
}
void created(ID3D12Resource* resource, const D3D12_RESOURCE_DESC& desc, std::uint64_t heap) {
    const auto id = numbers[reinterpret_cast<std::uint64_t>(resource)] = ++issued;
    auto& event = add(Kind::create, id);
    event.other = heap;
    event.x = UINT(desc.Width);
    event.y = desc.Height;
    D3D12_GPU_VIRTUAL_ADDRESS address = 0;
    if (desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) {
        event.bytes = desc.Width;
        address = resource->lpVtbl->GetGPUVirtualAddress(resource);
        addresses[address] = {desc.Width, id};
    }
    watch(resource, Kind::destroy, id, address);
}

HRESULT STDMETHODCALLTYPE createCommitted(ID3D12Device* self, const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags,
    const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, REFIID iid, void** out) {
    const auto result = NEXT(self, CreateCommittedResource)(self, heap, flags, desc, state, clear, iid, out);
    if (SUCCEEDED(result)) created(static_cast<ID3D12Resource*>(*out), *desc, 0);
    return result;
}
HRESULT STDMETHODCALLTYPE createPlaced(ID3D12Device* self, ID3D12Heap* heap, UINT64 offset, const D3D12_RESOURCE_DESC* desc,
    D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, REFIID iid, void** out) {
    const auto result = NEXT(self, CreatePlacedResource)(self, heap, offset, desc, state, clear, iid, out);
    if (SUCCEEDED(result)) created(static_cast<ID3D12Resource*>(*out), *desc, find(heap));
    return result;
}
HRESULT STDMETHODCALLTYPE createHeap(ID3D12Device* self, const D3D12_HEAP_DESC* desc, REFIID iid, void** out) {
    const auto result = NEXT(self, CreateHeap)(self, desc, iid, out);
    if (FAILED(result)) return result;
    const auto id = numbers[reinterpret_cast<std::uint64_t>(*out)] = ++issued;
    add(Kind::allocate, id).bytes = desc->SizeInBytes;
    watch(static_cast<ID3D12Heap*>(*out), Kind::free, id);
    return result;
}
void addPipeline() {
    const std::scoped_lock lock(creation);
    add(Kind::pipeline);
}
HRESULT STDMETHODCALLTYPE createGraphics(ID3D12Device* self, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID iid, void** out) {
    addPipeline();
    return NEXT(self, CreateGraphicsPipelineState)(self, desc, iid, out);
}
HRESULT STDMETHODCALLTYPE createCompute(ID3D12Device* self, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID iid, void** out) {
    addPipeline();
    return NEXT(self, CreateComputePipelineState)(self, desc, iid, out);
}
HRESULT STDMETHODCALLTYPE createSignature(ID3D12Device* self, const D3D12_COMMAND_SIGNATURE_DESC* desc, ID3D12RootSignature* root,
    REFIID iid, void** out) {
    const auto result = NEXT(self, CreateCommandSignature)(self, desc, root, iid, out);
    if (SUCCEEDED(result))
        dispatches[*out] = desc->pArgumentDescs[desc->NumArgumentDescs - 1].Type == D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
    return result;
}
void STDMETHODCALLTYPE viewStorage(ID3D12Device* self, ID3D12Resource* resource, ID3D12Resource* counter,
    const D3D12_UNORDERED_ACCESS_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE at) {
    views[at.ptr] = {find(resource), Word::storage};
    NEXT(self, CreateUnorderedAccessView)(self, resource, counter, desc, at);
}
void STDMETHODCALLTYPE viewSampled(ID3D12Device* self, ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc,
    D3D12_CPU_DESCRIPTOR_HANDLE at) {
    views[at.ptr] = {find(resource), Word::sampled};
    NEXT(self, CreateShaderResourceView)(self, resource, desc, at);
}
void STDMETHODCALLTYPE viewTarget(ID3D12Device* self, ID3D12Resource* resource, const D3D12_RENDER_TARGET_VIEW_DESC* desc,
    D3D12_CPU_DESCRIPTOR_HANDLE at) {
    views[at.ptr] = {find(resource), Word::color};
    NEXT(self, CreateRenderTargetView)(self, resource, desc, at);
}

// A new heap can reuse the address of an old one. Remove the views of the old one.
HRESULT STDMETHODCALLTYPE createDescriptors(ID3D12Device* self, const D3D12_DESCRIPTOR_HEAP_DESC* desc, REFIID iid, void** out) {
    const auto result = NEXT(self, CreateDescriptorHeap)(self, desc, iid, out);
    if (FAILED(result)) return result;
    auto* heap = static_cast<ID3D12DescriptorHeap*>(*out);
    D3D12_CPU_DESCRIPTOR_HANDLE first{};
    heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(heap, &first);
    const auto size = SIZE_T(self->lpVtbl->GetDescriptorHandleIncrementSize(self, desc->Type)) * desc->NumDescriptors;
    std::erase_if(views, [&](const auto& view) { return view.first >= first.ptr && view.first < first.ptr + size; });
    return result;
}

using List = ID3D12GraphicsCommandList;
void STDMETHODCALLTYPE setHeaps(List* self, UINT count, ID3D12DescriptorHeap* const* heaps) {
    D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
    D3D12_GPU_DESCRIPTOR_HANDLE gpu{};
    heaps[0]->lpVtbl->GetCPUDescriptorHandleForHeapStart(heaps[0], &cpu);
    heaps[0]->lpVtbl->GetGPUDescriptorHandleForHeapStart(heaps[0], &gpu);
    bound = {cpu.ptr, gpu.ptr};
    NEXT(self, SetDescriptorHeaps)(self, count, heaps);
}
void STDMETHODCALLTYPE setComputeTable(List* self, UINT index, D3D12_GPU_DESCRIPTOR_HANDLE at) {
    tables[0] = at.ptr;
    NEXT(self, SetComputeRootDescriptorTable)(self, index, at);
}
void STDMETHODCALLTYPE setGraphicsTable(List* self, UINT index, D3D12_GPU_DESCRIPTOR_HANDLE at) {
    tables[1] = at.ptr;
    NEXT(self, SetGraphicsRootDescriptorTable)(self, index, at);
}
// A table has ten places here. Places that no view was written to stay unused.
void useTable(unsigned kind) {
    if (!tables[kind]) return;
    for (UINT i = 0; i < 10; ++i) {
        const auto it = views.find(SIZE_T(bound.cpu + (tables[kind] - bound.gpu) + SIZE_T(i) * step));
        if (it != views.end()) use(it->second.object, it->second.word);
    }
    tables[kind] = 0;
}
void useGeometry() {
    useTable(1);
    if (vertices) use(vertices, Word::vertex);
    if (indices) use(indices, Word::index);
}
void STDMETHODCALLTYPE dispatch(List* self, UINT x, UINT y, UINT z) {
    useTable(0);
    auto& event = add(Kind::dispatch);
    event.x = x; event.y = y; event.z = z;
    NEXT(self, Dispatch)(self, x, y, z);
}
void STDMETHODCALLTYPE drawInstanced(List* self, UINT count, UINT instances, UINT first, UINT base) {
    vertices = indices = 0;
    useTable(1);
    auto& event = add(Kind::draw);
    event.x = count; event.y = instances;
    NEXT(self, DrawInstanced)(self, count, instances, first, base);
}
void STDMETHODCALLTYPE drawIndexed(List* self, UINT count, UINT instances, UINT first, INT base, UINT from) {
    useGeometry();
    auto& event = add(Kind::draw);
    event.x = count; event.y = instances;
    NEXT(self, DrawIndexedInstanced)(self, count, instances, first, base, from);
}
void STDMETHODCALLTYPE executeIndirect(List* self, ID3D12CommandSignature* signature, UINT count, ID3D12Resource* arguments,
    UINT64 offset, ID3D12Resource* counts, UINT64 countOffset) {
    const bool compute = dispatches.at(signature);
    if (compute) useTable(0);
    else useGeometry();
    use(find(arguments), Word::indirect);
    add(compute ? Kind::dispatchIndirect : Kind::drawIndirect, find(arguments)).bytes = offset;
    NEXT(self, ExecuteIndirect)(self, signature, count, arguments, offset, counts, countOffset);
}
void STDMETHODCALLTYPE barriers(List* self, UINT count, const D3D12_RESOURCE_BARRIER* list) {
    for (UINT i = 0; i < count; ++i) {
        const auto& barrier = list[i];
        auto& event = add(Kind::transition);
        if (barrier.Type == D3D12_RESOURCE_BARRIER_TYPE_ALIASING) {
            event.kind = Kind::alias;
            event.object = find(barrier.Aliasing.pResourceAfter);
            event.other = find(barrier.Aliasing.pResourceBefore);
        } else if (barrier.Type == D3D12_RESOURCE_BARRIER_TYPE_UAV) {
            event.object = find(barrier.UAV.pResource);
            event.before = event.after = Word::storage;
        } else {
            event.object = find(barrier.Transition.pResource);
            event.before = word(barrier.Transition.StateBefore);
            event.after = word(barrier.Transition.StateAfter);
            event.x = barrier.Transition.StateBefore;
            event.y = barrier.Transition.StateAfter;
        }
    }
    NEXT(self, ResourceBarrier)(self, count, list);
}
void start(D3D12_CPU_DESCRIPTOR_HANDLE target, unsigned load, unsigned store) {
    auto& event = add(Kind::begin, views.at(target.ptr).object);
    event.before = event.after = Word::color;
    event.x = load;
    event.y = store;
}
void STDMETHODCALLTYPE setTargets(List* self, UINT count, const D3D12_CPU_DESCRIPTOR_HANDLE* targets, BOOL single,
    const D3D12_CPU_DESCRIPTOR_HANDLE* depth) {
    if (count) start(*targets, 0, 0);
    else add(Kind::end);
    NEXT(self, OMSetRenderTargets)(self, count, targets, single, depth);
}
void hookList(List* list);
void STDMETHODCALLTYPE endPass(ID3D12GraphicsCommandList4* self);
void STDMETHODCALLTYPE beginPass(ID3D12GraphicsCommandList4* self, UINT count, const D3D12_RENDER_PASS_RENDER_TARGET_DESC* targets,
    const D3D12_RENDER_PASS_DEPTH_STENCIL_DESC* depth, D3D12_RENDER_PASS_FLAGS flags) {
    const auto load = targets->BeginningAccess.Type;
    start(targets->cpuDescriptor, load == D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_PRESERVE ? 0
        : load == D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR ? 1 : 2,
        targets->EndingAccess.Type == D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE ? 0 : 1);
    NEXT(self, BeginRenderPass)(self, count, targets, depth, flags);
    hookList(reinterpret_cast<List*>(self));
    hook(self->lpVtbl->EndRenderPass, &endPass);
}
void STDMETHODCALLTYPE endPass(ID3D12GraphicsCommandList4* self) {
    add(Kind::end);
    NEXT(self, EndRenderPass)(self);
}
void STDMETHODCALLTYPE setVertices(List* self, UINT slot, UINT count, const D3D12_VERTEX_BUFFER_VIEW* list) {
    vertices = count && list ? locate(list->BufferLocation) : 0;
    NEXT(self, IASetVertexBuffers)(self, slot, count, list);
}
void STDMETHODCALLTYPE setIndices(List* self, const D3D12_INDEX_BUFFER_VIEW* view) {
    indices = view ? locate(view->BufferLocation) : 0;
    NEXT(self, IASetIndexBuffer)(self, view);
}
void copied(ID3D12Resource* from, ID3D12Resource* to) {
    use(find(from), Word::copySource);
    use(find(to), Word::copyTarget);
    add(Kind::copy, find(to)).other = find(from);
}
void STDMETHODCALLTYPE copyBuffer(List* self, ID3D12Resource* to, UINT64 at, ID3D12Resource* from, UINT64 start, UINT64 bytes) {
    copied(from, to);
    events.back().bytes = bytes;
    NEXT(self, CopyBufferRegion)(self, to, at, from, start, bytes);
}
void STDMETHODCALLTYPE copyTexture(List* self, const D3D12_TEXTURE_COPY_LOCATION* to, UINT x, UINT y, UINT z,
    const D3D12_TEXTURE_COPY_LOCATION* from, const D3D12_BOX* box) {
    copied(from->pResource, to->pResource);
    NEXT(self, CopyTextureRegion)(self, to, x, y, z, from, box);
}
void STDMETHODCALLTYPE endQuery(List* self, ID3D12QueryHeap* heap, D3D12_QUERY_TYPE type, UINT index) {
    add(Kind::stamp).x = index;
    NEXT(self, EndQuery)(self, heap, type, index);
}
void STDMETHODCALLTYPE resolveQueries(List* self, ID3D12QueryHeap* heap, D3D12_QUERY_TYPE type, UINT first, UINT count,
    ID3D12Resource* to, UINT64 offset) {
    add(Kind::resolve, find(to)).x = count;
    NEXT(self, ResolveQueryData)(self, heap, type, first, count, to, offset);
}
void STDMETHODCALLTYPE execute(ID3D12CommandQueue* self, UINT count, ID3D12CommandList* const* lists) {
    if (presenting) return NEXT(self, ExecuteCommandLists)(self, count, lists);
    ID3D12Device* device = nullptr;
    self->lpVtbl->GetDevice(self, IID_ID3D12Device, reinterpret_cast<void**>(&device));
    latest = device;
    if (holding) {
        if (!gate) device->lpVtbl->CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, IID_ID3D12Fence, reinterpret_cast<void**>(&gate));
        self->lpVtbl->Wait(self, gate, ++gates);
    }
    device->lpVtbl->Release(device);
    add(Kind::submit).x = count;
    NEXT(self, ExecuteCommandLists)(self, count, lists);
}
HRESULT STDMETHODCALLTYPE present(IDXGISwapChain1* self, UINT interval, UINT flags) {
    presenting = true;
    const auto result = NEXT(self, Present)(self, interval, flags);
    presenting = false;
    add(Kind::present).x = UINT(result);
    return result;
}
HRESULT STDMETHODCALLTYPE createQueue(ID3D12Device* self, const D3D12_COMMAND_QUEUE_DESC* desc, REFIID iid, void** out) {
    const auto result = NEXT(self, CreateCommandQueue)(self, desc, iid, out);
    if (SUCCEEDED(result)) hook(static_cast<ID3D12CommandQueue*>(*out)->lpVtbl->ExecuteCommandLists, &execute);
    return result;
}
// The runtime gives a list another table inside a render pass.
void hookList(List* list) {
    auto& table = *list->lpVtbl;
    hook(table.SetDescriptorHeaps, &setHeaps);
    hook(table.SetComputeRootDescriptorTable, &setComputeTable);
    hook(table.SetGraphicsRootDescriptorTable, &setGraphicsTable);
    hook(table.Dispatch, &dispatch);
    hook(table.DrawInstanced, &drawInstanced);
    hook(table.DrawIndexedInstanced, &drawIndexed);
    hook(table.ExecuteIndirect, &executeIndirect);
    hook(table.ResourceBarrier, &barriers);
    hook(table.OMSetRenderTargets, &setTargets);
    hook(table.IASetVertexBuffers, &setVertices);
    hook(table.IASetIndexBuffer, &setIndices);
    hook(table.CopyBufferRegion, &copyBuffer);
    hook(table.CopyTextureRegion, &copyTexture);
    hook(table.EndQuery, &endQuery);
    hook(table.ResolveQueryData, &resolveQueries);
}
HRESULT STDMETHODCALLTYPE createList(ID3D12Device* self, UINT node, D3D12_COMMAND_LIST_TYPE type, ID3D12CommandAllocator* allocator,
    ID3D12PipelineState* state, REFIID iid, void** out) {
    const auto result = NEXT(self, CreateCommandList)(self, node, type, allocator, state, iid, out);
    if (FAILED(result)) return result;
    hookList(static_cast<List*>(*out));
    ID3D12GraphicsCommandList4* newer = nullptr;
    auto* list = static_cast<List*>(*out);
    if (SUCCEEDED(list->lpVtbl->QueryInterface(list, IID_ID3D12GraphicsCommandList4, reinterpret_cast<void**>(&newer)))) {
        hook(newer->lpVtbl->BeginRenderPass, &beginPass);
        hook(newer->lpVtbl->EndRenderPass, &endPass);
        newer->lpVtbl->Release(newer);
    }
    return result;
}
HRESULT STDMETHODCALLTYPE createChain(IDXGIFactory2* self, IUnknown* device, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc,
    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* full, IDXGIOutput* output, IDXGISwapChain1** out) {
    const auto result = NEXT(self, CreateSwapChainForHwnd)(self, device, window, desc, full, output, out);
    if (SUCCEEDED(result)) hook((*out)->lpVtbl->Present, &present);
    return result;
}

template<class Function> Function exported(const wchar_t* library, const char* name) {
    const auto module = LoadLibraryExW(library, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto function = module ? GetProcAddress(module, name) : nullptr;
    if (!function) throw std::runtime_error(std::string("Missing ") + name);
    return reinterpret_cast<Function>(reinterpret_cast<void*>(function));
}
} // namespace

void watch() {} // The linker already put these calls in place.
std::vector<Event> take() { return std::exchange(events, {}); }
void mark(unsigned value) { add(Kind::mark).x = value; }
std::uint64_t number(std::uint64_t native) {
    const auto it = numbers.find(native);
    return it == numbers.end() ? 0 : it->second;
}
void hold() { holding = true; }
void open(unsigned count) {
    if (count == ~0u) {
        holding = false;
        opened = gates;
    } else {
        opened = std::min<UINT64>(gates, opened + count);
    }
    if (gate) gate->lpVtbl->Signal(gate, opened);
    if (!holding && gate) {
        gate->lpVtbl->Release(gate); // A queue that still waits keeps its own reference.
        gate = nullptr;
        gates = opened = 0;
    }
}
void lose() {
    ID3D12Device5* device = nullptr;
    if (!latest || FAILED(latest->lpVtbl->QueryInterface(latest, IID_ID3D12Device5, reinterpret_cast<void**>(&device))))
        throw std::runtime_error("No device to remove");
    device->lpVtbl->RemoveDevice(device);
    device->lpVtbl->Release(device);
}
void renew() {}
bool ready() { return true; }
int messages() {
    int count = logs.empty() ? -1 : 0;
    for (auto* log : logs)
        for (UINT64 i = 0; i < log->lpVtbl->GetNumStoredMessages(log); ++i) {
            SIZE_T bytes = 0;
            log->lpVtbl->GetMessage(log, i, nullptr, &bytes);
            std::vector<char> data(bytes);
            auto* message = reinterpret_cast<D3D12_MESSAGE*>(data.data());
            if (FAILED(log->lpVtbl->GetMessage(log, i, message, &bytes)) || message->Severity > D3D12_MESSAGE_SEVERITY_WARNING) continue;
            std::cout << "Debug layer " << message->pDescription << '\n';
            ++count;
        }
    return count;
}
} // namespace hardware::witness

// These two take the place of the entry points in the import library.
extern "C" HRESULT WINAPI D3D12CreateDevice(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID iid, void** out) {
    using namespace hardware::witness;
    static const bool debug = [] {
        if (!GetEnvironmentVariableA("HARDWARE_DEBUG", nullptr, 0)) return false;
        ID3D12Debug* layer = nullptr;
        if (FAILED(exported<PFN_D3D12_GET_DEBUG_INTERFACE>(L"d3d12.dll", "D3D12GetDebugInterface")(IID_ID3D12Debug, reinterpret_cast<void**>(&layer))))
            throw std::runtime_error("Install the Windows Graphics Tools for the debug layer");
        layer->lpVtbl->EnableDebugLayer(layer);
        layer->lpVtbl->Release(layer);
        return true;
    }();
    static const auto create = exported<PFN_D3D12_CREATE_DEVICE>(L"d3d12.dll", "D3D12CreateDevice");
    const auto result = create(adapter, level, iid, out);
    if (FAILED(result) || !out) return result;
    auto* device = static_cast<ID3D12Device*>(*out);
    ID3D12InfoQueue* log = nullptr;
    if (debug && SUCCEEDED(device->lpVtbl->QueryInterface(device, IID_ID3D12InfoQueue, reinterpret_cast<void**>(&log)))) logs.push_back(log);
    step = device->lpVtbl->GetDescriptorHandleIncrementSize(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto& table = *device->lpVtbl;
    hook(table.CreateCommittedResource, &createCommitted);
    hook(table.CreatePlacedResource, &createPlaced);
    hook(table.CreateHeap, &createHeap);
    hook(table.CreateGraphicsPipelineState, &createGraphics);
    hook(table.CreateComputePipelineState, &createCompute);
    hook(table.CreateCommandSignature, &createSignature);
    hook(table.CreateUnorderedAccessView, &viewStorage);
    hook(table.CreateShaderResourceView, &viewSampled);
    hook(table.CreateRenderTargetView, &viewTarget);
    hook(table.CreateDescriptorHeap, &createDescriptors);
    hook(table.CreateCommandQueue, &createQueue);
    hook(table.CreateCommandList, &createList);
    return result;
}
extern "C" HRESULT WINAPI CreateDXGIFactory2(UINT flags, REFIID iid, void** out) {
    using namespace hardware::witness;
    using Create = HRESULT(WINAPI*)(UINT, REFIID, void**);
    static const auto create = exported<Create>(L"dxgi.dll", "CreateDXGIFactory2");
    const auto result = create(flags, iid, out);
    if (SUCCEEDED(result)) hook(static_cast<IDXGIFactory2*>(*out)->lpVtbl->CreateSwapChainForHwnd, &createChain);
    return result;
}
