// SPDX-License-Identifier: MIT
// Replaces entries in the interface tables of Direct3D 12 for this test program only. The C declarations give each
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
#include "calls.hpp"
#include <condition_variable>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

namespace raysynapse::gpu::test::calls {
namespace {
using Kind = Event::Kind;
constexpr GUID tombstone{0x3b0c61d7, 0x52e9, 0x4c0f, {0x8e, 0x15, 0x90, 0x7a, 0x21, 0x64, 0xfe, 0x03}};

std::recursive_mutex mutex;
std::unordered_map<void*, void*> originals; // Table entry to the function that was there.
std::vector<Event> events;
struct Refusal { Call call; unsigned skip; HRESULT code; unsigned times; };
std::pair<bool, Refusal> wanted{};
bool happened = false;
HRESULT signalFails = S_OK;
unsigned counted = 0;

struct Queue { ID3D12Fence* fence; UINT64 value; };
std::map<ID3D12CommandQueue*, Queue> queues;
ID3D12CommandQueue *latest = nullptr, *held = nullptr;
std::uint64_t latestDevice = 0;
unsigned number = 0;                      // The part of the test that makes objects now.
thread_local bool presenting = false;     // DXGI submits work of its own in there.
std::vector<char> pixels;                 // Of the last image for the window.
int bright = -1;                          // What the displays say about HDR, or nothing of its own.
ID3D12Fence* gate = nullptr;
UINT64 gates = 0;

std::mutex compilers;
std::condition_variable compile;
bool compilersWait = false;
unsigned compilersHeld = 0;
std::set<std::uint64_t> apart; // Programs that another thread than the main one made.
const auto mainThread = std::this_thread::get_id();
struct Heap { SIZE_T cpu; UINT64 gpu; SIZE_T bytes; };
std::map<SIZE_T, Heap> heaps; // The heaps that programs see.
ID3D12InfoQueue1* debugLog = nullptr;
Messages said;

template<class Function> Function next(Function& entry) {
    const std::lock_guard lock(mutex);
    return reinterpret_cast<Function>(originals.at(&entry));
}
template<class Function> void hook(Function& entry, Function mine) {
    const std::lock_guard lock(mutex);
    if (originals.contains(&entry)) return;
    DWORD old = 0;
    if (!VirtualProtect(&entry, sizeof(entry), PAGE_READWRITE, &old)) throw std::runtime_error("Cannot watch Direct3D 12");
    originals.emplace(&entry, reinterpret_cast<void*>(entry));
    entry = mine;
    VirtualProtect(&entry, sizeof(entry), old, &old);
}
#define NEXT(self, method) next((self)->lpVtbl->method)
void ok(HRESULT result, const char* what = "read the image of the window") {
    if (FAILED(result)) throw std::runtime_error(std::string("Cannot ") + what);
}
std::uint64_t key(const void* object) { return reinterpret_cast<std::uint64_t>(object); }
void add(Kind kind, std::uint64_t object = 0, std::uint64_t a = 0, std::uint64_t b = 0, std::uint64_t owner = 0) {
    const std::lock_guard lock(mutex);
    events.push_back({kind, owner, object, a, b});
}
// The code to fail with, or nothing.
HRESULT fails(Call call) {
    const std::lock_guard lock(mutex);
    const bool common = call == Call::create || call == Call::map || call == Call::begin || call == Call::close;
    counted += common;
    auto& [armed, refusal] = wanted;
    if (!armed || (refusal.call != call && !(refusal.call == Call::any && common))) return S_OK;
    if (refusal.skip) return --refusal.skip, S_OK;
    armed = --refusal.times;
    happened = true;
    return refusal.code ? refusal.code : E_OUTOFMEMORY;
}

// The runtime releases private data together with its owner.
struct Tombstone {
    IUnknownVtbl* lpVtbl;
    LONG count;
    std::uint64_t object, owner;
};
HRESULT STDMETHODCALLTYPE tombQuery(IUnknown* self, REFIID, void** out) { *out = self; self->lpVtbl->AddRef(self); return S_OK; }
ULONG STDMETHODCALLTYPE tombAdd(IUnknown* self) { return ULONG(InterlockedIncrement(&reinterpret_cast<Tombstone*>(self)->count)); }
ULONG STDMETHODCALLTYPE tombRelease(IUnknown* self) {
    auto* stone = reinterpret_cast<Tombstone*>(self);
    const auto left = InterlockedDecrement(&stone->count);
    if (!left) {
        add(Kind::destroy, stone->object, 0, 0, stone->owner);
        delete stone;
    }
    return ULONG(left);
}
IUnknownVtbl tombTable{tombQuery, tombAdd, tombRelease};
template<class Child> void watch(ID3D12Device* device, void* made) {
    auto* child = static_cast<Child*>(made);
    auto* stone = new Tombstone{&tombTable, 1, key(child), key(device) + number};
    child->lpVtbl->SetPrivateDataInterface(child, tombstone, reinterpret_cast<IUnknown*>(stone));
    tombRelease(reinterpret_cast<IUnknown*>(stone));
}

// ---- Resources.
HRESULT STDMETHODCALLTYPE mapBuffer(ID3D12Resource* self, UINT part, const D3D12_RANGE* range, void** out) {
    if (const auto code = fails(Call::map); FAILED(code)) return code;
    return NEXT(self, Map)(self, part, range, out);
}
HRESULT STDMETHODCALLTYPE createCommitted(ID3D12Device* self, const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags,
    const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, REFIID iid, void** out) {
    if (const auto code = fails(Call::create); FAILED(code)) return code;
    const auto result = NEXT(self, CreateCommittedResource)(self, heap, flags, desc, state, clear, iid, out);
    if (FAILED(result) || !out) return result;
    hook(static_cast<ID3D12Resource*>(*out)->lpVtbl->Map, &mapBuffer);
    watch<ID3D12Resource>(self, *out);
    return result;
}
HRESULT STDMETHODCALLTYPE createDescriptors(ID3D12Device* self, const D3D12_DESCRIPTOR_HEAP_DESC* desc, REFIID iid, void** out) {
    if (const auto code = fails(Call::table); FAILED(code)) return code;
    const auto result = NEXT(self, CreateDescriptorHeap)(self, desc, iid, out);
    if (FAILED(result)) return result;
    auto* heap = static_cast<ID3D12DescriptorHeap*>(*out);
    watch<ID3D12DescriptorHeap>(self, heap);
    if (!(desc->Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)) return result;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
    D3D12_GPU_DESCRIPTOR_HANDLE gpu{};
    heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(heap, &cpu);
    heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(heap, &gpu);
    const std::lock_guard lock(mutex);
    heaps[cpu.ptr] = {cpu.ptr, gpu.ptr, SIZE_T(self->lpVtbl->GetDescriptorHandleIncrementSize(self, desc->Type)) * desc->NumDescriptors};
    return result;
}
void written(ID3D12Device* self, D3D12_CPU_DESCRIPTOR_HANDLE at) {
    const std::lock_guard lock(mutex);
    auto it = heaps.upper_bound(at.ptr);
    if (it == heaps.begin()) return;
    --it;
    if (at.ptr < it->second.cpu + it->second.bytes) add(Kind::write, it->second.gpu + (at.ptr - it->second.cpu), 0, 0, key(self));
}
void STDMETHODCALLTYPE viewSampled(ID3D12Device* self, ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc, D3D12_CPU_DESCRIPTOR_HANDLE at) {
    written(self, at);
    NEXT(self, CreateShaderResourceView)(self, resource, desc, at);
}
void STDMETHODCALLTYPE copyDescriptors(ID3D12Device* self, UINT count, D3D12_CPU_DESCRIPTOR_HANDLE to, D3D12_CPU_DESCRIPTOR_HANDLE from, D3D12_DESCRIPTOR_HEAP_TYPE type) {
    const auto step = self->lpVtbl->GetDescriptorHandleIncrementSize(self, type);
    for (UINT i = 0; i < count; ++i) written(self, {to.ptr + SIZE_T(i) * step});
    NEXT(self, CopyDescriptorsSimple)(self, count, to, from, type);
}
void wait() {
    if (std::this_thread::get_id() == mainThread) return;
    std::unique_lock lock(compilers);
    ++compilersHeld;
    compile.wait(lock, [] { return !compilersWait; });
    --compilersHeld;
}
void made(ID3D12Device* self, void* program) {
    watch<ID3D12PipelineState>(self, program);
    const std::lock_guard lock(mutex);
    if (std::this_thread::get_id() == mainThread) apart.erase(key(program));
    else apart.insert(key(program));
}
HRESULT STDMETHODCALLTYPE createGraphics(ID3D12Device* self, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID iid, void** out) {
    wait();
    const auto result = NEXT(self, CreateGraphicsPipelineState)(self, desc, iid, out);
    if (SUCCEEDED(result) && out) made(self, *out);
    return result;
}
HRESULT STDMETHODCALLTYPE createCompute(ID3D12Device* self, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID iid, void** out) {
    wait();
    const auto result = NEXT(self, CreateComputePipelineState)(self, desc, iid, out);
    if (SUCCEEDED(result) && out) made(self, *out);
    return result;
}

// The library reads the stored messages with every frame and clears them, so they are counted before that.
void CALLBACK hear(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id, LPCSTR text, void*) {
    if (severity > D3D12_MESSAGE_SEVERITY_WARNING) return;
    const std::lock_guard lock(mutex);
    const bool inside = (id >= D3D12_MESSAGE_ID_GPU_BASED_VALIDATION_DESCRIPTOR_HEAP_INDEX_OUT_OF_BOUNDS && id <= D3D12_MESSAGE_ID_GPU_BASED_VALIDATION_INCOMPATIBLE_RESOURCE_STATE)
        || id == D3D12_MESSAGE_ID_GPU_BASED_VALIDATION_INVALID_RESOURCE || id == D3D12_MESSAGE_ID_GPU_BASED_VALIDATION_RESOURCE_ACCESS_OUT_OF_BOUNDS
        || id == D3D12_MESSAGE_ID_GPU_BASED_VALIDATION_INCOMPATIBLE_TEXTURE_LAYOUT; // Newer runtimes report a wrong state of a texture with this one.
    if (!said.all++ || (inside && !said.inside)) said.first = "D3D12 [" + std::to_string(id) + "] " + text;
    said.inside += inside;
}

void listen(ID3D12Device* device) {
    if (debugLog || FAILED(device->lpVtbl->QueryInterface(device, IID_ID3D12InfoQueue1, reinterpret_cast<void**>(&debugLog)))) return;
    DWORD cookie = 0;
    ok(debugLog->lpVtbl->RegisterMessageCallback(debugLog, &hear, D3D12_MESSAGE_CALLBACK_FLAG_NONE, nullptr, &cookie), "listen to the validation");
}

// ---- Commands.
using List = ID3D12GraphicsCommandList;
void STDMETHODCALLTYPE barriers(List* self, UINT count, const D3D12_RESOURCE_BARRIER* list) {
    constexpr auto read = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    std::vector<D3D12_RESOURCE_BARRIER> kept;
    for (UINT i = 0; i < count; ++i) {
        const auto& b = list[i];
        const bool wanted = b.Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION && b.Transition.StateBefore == D3D12_RESOURCE_STATE_RENDER_TARGET && (b.Transition.StateAfter & read);
        if (!wanted || SUCCEEDED(fails(Call::transition))) kept.push_back(b);
    }
    if (!kept.empty()) NEXT(self, ResourceBarrier)(self, UINT(kept.size()), kept.data());
}
HRESULT STDMETHODCALLTYPE resetAllocator(ID3D12CommandAllocator* self) {
    if (const auto code = fails(Call::begin); FAILED(code)) return code;
    return NEXT(self, Reset)(self);
}
HRESULT STDMETHODCALLTYPE resetList(List* self, ID3D12CommandAllocator* allocator, ID3D12PipelineState* state) {
    if (const auto code = fails(Call::begin); FAILED(code)) return code;
    return NEXT(self, Reset)(self, allocator, state);
}
HRESULT STDMETHODCALLTYPE closeList(List* self) {
    // The list ends either way, as with a mistake in its commands.
    const auto code = fails(Call::close);
    const auto result = NEXT(self, Close)(self);
    return FAILED(code) ? code : result;
}
void STDMETHODCALLTYPE setProgram(List* self, ID3D12PipelineState* state) {
    bool theirs;
    {
        const std::lock_guard lock(mutex);
        theirs = apart.contains(key(state));
    }
    add(Kind::state, 0, program, theirs);
    NEXT(self, SetPipelineState)(self, state);
}
void STDMETHODCALLTYPE setViewports(List* self, UINT count, const D3D12_VIEWPORT* list) {
    add(Kind::state, 0, viewport);
    NEXT(self, RSSetViewports)(self, count, list);
}
void STDMETHODCALLTYPE setScissors(List* self, UINT count, const D3D12_RECT* list) {
    add(Kind::state, 0, scissor);
    NEXT(self, RSSetScissorRects)(self, count, list);
}
void STDMETHODCALLTYPE setHeaps(List* self, UINT count, ID3D12DescriptorHeap* const* list) {
    add(Kind::state, 0, tables);
    NEXT(self, SetDescriptorHeaps)(self, count, list);
}
void STDMETHODCALLTYPE setLayout(List* self, ID3D12RootSignature* root) {
    add(Kind::state, 0, layout);
    NEXT(self, SetGraphicsRootSignature)(self, root);
}
void STDMETHODCALLTYPE setTargets(List* self, UINT count, const D3D12_CPU_DESCRIPTOR_HANDLE* list, BOOL single, const D3D12_CPU_DESCRIPTOR_HANDLE* depth) {
    add(Kind::state, 0, target);
    NEXT(self, OMSetRenderTargets)(self, count, list, single, depth);
}
void STDMETHODCALLTYPE setGraphicsTable(List* self, UINT index, D3D12_GPU_DESCRIPTOR_HANDLE at) {
    add(Kind::bind, at.ptr);
    NEXT(self, SetGraphicsRootDescriptorTable)(self, index, at);
}
void STDMETHODCALLTYPE setComputeTable(List* self, UINT index, D3D12_GPU_DESCRIPTOR_HANDLE at) {
    add(Kind::bind, at.ptr);
    NEXT(self, SetComputeRootDescriptorTable)(self, index, at);
}
void STDMETHODCALLTYPE draw(List* self, UINT count, UINT instances, UINT first, UINT from) {
    add(Kind::draw, 0, count, instances);
    NEXT(self, DrawInstanced)(self, count, instances, first, from);
}
void STDMETHODCALLTYPE drawIndexed(List* self, UINT count, UINT instances, UINT first, INT base, UINT from) {
    add(Kind::draw, 0, count, instances);
    NEXT(self, DrawIndexedInstanced)(self, count, instances, first, base, from);
}
void STDMETHODCALLTYPE dispatch(List* self, UINT x, UINT y, UINT z) {
    add(Kind::dispatch, 0, x, y);
    NEXT(self, Dispatch)(self, x, y, z);
}
void STDMETHODCALLTYPE copyBuffer(List* self, ID3D12Resource* to, UINT64 at, ID3D12Resource* from, UINT64 first, UINT64 bytes) {
    add(Kind::copy, key(to), 0, 0);
    NEXT(self, CopyBufferRegion)(self, to, at, from, first, bytes);
}
void STDMETHODCALLTYPE copyTexture(List* self, const D3D12_TEXTURE_COPY_LOCATION* to, UINT x, UINT y, UINT z, const D3D12_TEXTURE_COPY_LOCATION* from, const D3D12_BOX* box) {
    const auto rows = box ? box->bottom - box->top : from->Type == D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT ? from->PlacedFootprint.Footprint.Height : 0;
    add(Kind::copy, key(to->pResource), y, rows);
    NEXT(self, CopyTextureRegion)(self, to, x, y, z, from, box);
}
HRESULT STDMETHODCALLTYPE createAllocator(ID3D12Device* self, D3D12_COMMAND_LIST_TYPE type, REFIID iid, void** out) {
    const auto result = NEXT(self, CreateCommandAllocator)(self, type, iid, out);
    if (SUCCEEDED(result)) hook(static_cast<ID3D12CommandAllocator*>(*out)->lpVtbl->Reset, &resetAllocator);
    return result;
}
HRESULT STDMETHODCALLTYPE createList(ID3D12Device* self, UINT node, D3D12_COMMAND_LIST_TYPE type, ID3D12CommandAllocator* allocator,
    ID3D12PipelineState* state, REFIID iid, void** out) {
    const auto result = NEXT(self, CreateCommandList)(self, node, type, allocator, state, iid, out);
    if (FAILED(result)) return result;
    auto& table = *static_cast<List*>(*out)->lpVtbl;
    hook(table.Reset, &resetList);
    hook(table.Close, &closeList);
    hook(table.SetPipelineState, &setProgram);
    hook(table.RSSetViewports, &setViewports);
    hook(table.RSSetScissorRects, &setScissors);
    hook(table.SetDescriptorHeaps, &setHeaps);
    hook(table.SetGraphicsRootSignature, &setLayout);
    hook(table.OMSetRenderTargets, &setTargets);
    hook(table.SetGraphicsRootDescriptorTable, &setGraphicsTable);
    hook(table.SetComputeRootDescriptorTable, &setComputeTable);
    hook(table.DrawInstanced, &draw);
    hook(table.DrawIndexedInstanced, &drawIndexed);
    hook(table.Dispatch, &dispatch);
    hook(table.CopyBufferRegion, &copyBuffer);
    hook(table.CopyTextureRegion, &copyTexture);
    hook(table.ResourceBarrier, &barriers);
    return result;
}

// ---- The queue. Execution returns nothing, so a refusal shows in the signal that follows.
void STDMETHODCALLTYPE execute(ID3D12CommandQueue* self, UINT count, ID3D12CommandList* const* lists) {
    if (presenting) return NEXT(self, ExecuteCommandLists)(self, count, lists);
    ID3D12Device* device = nullptr;
    self->lpVtbl->GetDevice(self, IID_ID3D12Device, reinterpret_cast<void**>(&device));
    latest = self;
    latestDevice = key(device);
    device->lpVtbl->Release(device);
    signalFails = fails(Call::submit);
    if (FAILED(signalFails)) return;
    if (count > 1 && FAILED(signalFails = fails(Call::tail))) count = 1;
    add(Kind::submit, 0, count, 0, latestDevice);
    NEXT(self, ExecuteCommandLists)(self, count, lists);
}
HRESULT STDMETHODCALLTYPE signal(ID3D12CommandQueue* self, ID3D12Fence* fence, UINT64 value) {
    if (presenting) return NEXT(self, Signal)(self, fence, value);
    if (FAILED(signalFails)) return std::exchange(signalFails, S_OK);
    const auto result = NEXT(self, Signal)(self, fence, value);
    if (SUCCEEDED(result)) queues[self] = {fence, value};
    return result;
}
HRESULT STDMETHODCALLTYPE createQueue(ID3D12Device* self, const D3D12_COMMAND_QUEUE_DESC* desc, REFIID iid, void** out) {
    const auto result = NEXT(self, CreateCommandQueue)(self, desc, iid, out);
    if (FAILED(result)) return result;
    hook(static_cast<ID3D12CommandQueue*>(*out)->lpVtbl->ExecuteCommandLists, &execute);
    hook(static_cast<ID3D12CommandQueue*>(*out)->lpVtbl->Signal, &signal);
    return result;
}
template<class T> struct Owned {
    T* object = nullptr;
    ~Owned() { if (object) object->lpVtbl->Release(object); }
    T* operator->() const { return object; }
    void** out() { return reinterpret_cast<void**>(&object); }
};
// Copies the image that comes next, on the queue that drew it. None of this counts as work of the library.
void film(IDXGISwapChain1* window) {
    Owned<IDXGISwapChain3> chain;
    ok(window->lpVtbl->QueryInterface(window, IID_IDXGISwapChain3, chain.out()));
    Owned<ID3D12Resource> image, buffer;
    ok(chain->lpVtbl->GetBuffer(chain.object, chain->lpVtbl->GetCurrentBackBufferIndex(chain.object), IID_ID3D12Resource, image.out()));
    Owned<ID3D12Device> device;
    ok(image->lpVtbl->GetDevice(image.object, IID_ID3D12Device, device.out()));
    auto* gpu = device.object;
    D3D12_RESOURCE_DESC desc{};
    image->lpVtbl->GetDesc(image.object, &desc);
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT place{};
    UINT64 row = 0, bytes = 0;
    gpu->lpVtbl->GetCopyableFootprints(gpu, &desc, 0, 1, 0, &place, nullptr, &row, &bytes);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC line{};
    line.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    line.Width = bytes;
    line.Height = line.DepthOrArraySize = line.MipLevels = 1;
    line.SampleDesc.Count = 1;
    line.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ok(NEXT(gpu, CreateCommittedResource)(gpu, &heap, D3D12_HEAP_FLAG_NONE, &line, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_ID3D12Resource, buffer.out()));
    Owned<ID3D12CommandAllocator> allocator;
    ok(NEXT(gpu, CreateCommandAllocator)(gpu, D3D12_COMMAND_LIST_TYPE_DIRECT, IID_ID3D12CommandAllocator, allocator.out()));
    Owned<List> list;
    ok(NEXT(gpu, CreateCommandList)(gpu, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.object, nullptr, IID_ID3D12GraphicsCommandList, list.out()));
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Transition = {image.object, 0, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE};
    NEXT(list.object, ResourceBarrier)(list.object, 1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION to{}, from{};
    to.pResource = buffer.object;
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint = place;
    from.pResource = image.object;
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    NEXT(list.object, CopyTextureRegion)(list.object, &to, 0, 0, 0, &from, nullptr);
    std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
    NEXT(list.object, ResourceBarrier)(list.object, 1, &barrier);
    ok(NEXT(list.object, Close)(list.object));
    ID3D12CommandList* const lists[]{reinterpret_cast<ID3D12CommandList*>(list.object)};
    NEXT(latest, ExecuteCommandLists)(latest, 1, lists);
    Owned<ID3D12Fence> fence;
    ok(gpu->lpVtbl->CreateFence(gpu, 0, D3D12_FENCE_FLAG_NONE, IID_ID3D12Fence, fence.out()));
    ok(NEXT(latest, Signal)(latest, fence.object, 1));
    ok(fence->lpVtbl->SetEventOnCompletion(fence.object, 1, nullptr)); // Waits here.
    char* data = nullptr;
    ok(NEXT(buffer.object, Map)(buffer.object, 0, nullptr, reinterpret_cast<void**>(&data)));
    pixels.clear();
    for (UINT y = 0; y < place.Footprint.Height; ++y) {
        const auto* first = data + std::size_t(y) * place.Footprint.RowPitch;
        pixels.insert(pixels.end(), first, first + row);
    }
    buffer->lpVtbl->Unmap(buffer.object, 0, nullptr);
}
HRESULT STDMETHODCALLTYPE present(IDXGISwapChain1* self, UINT interval, UINT flags) {
    film(self);
    auto result = fails(Call::present);
    if (SUCCEEDED(result)) {
        presenting = true;
        result = NEXT(self, Present)(self, interval, flags);
        presenting = false;
    }
    add(Kind::present, 0, std::uint64_t(UINT(result)));
    return result;
}
// ResizeBuffers fails and keeps its buffers, as it does while a reference to one of them exists.
HRESULT STDMETHODCALLTYPE resizeImages(IDXGISwapChain1* self, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) {
    if (const auto code = fails(Call::resize); FAILED(code)) return code;
    return NEXT(self, ResizeBuffers)(self, count, width, height, format, flags);
}
HRESULT STDMETHODCALLTYPE setColours(IDXGISwapChain3* self, DXGI_COLOR_SPACE_TYPE space) {
    if (const auto code = fails(Call::colours); FAILED(code)) return code;
    return NEXT(self, SetColorSpace1)(self, space);
}
HRESULT STDMETHODCALLTYPE createChain(IDXGIFactory2* self, IUnknown* device, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc,
    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* full, IDXGIOutput* output, IDXGISwapChain1** out) {
    const auto result = NEXT(self, CreateSwapChainForHwnd)(self, device, window, desc, full, output, out);
    if (FAILED(result)) return result;
    hook((*out)->lpVtbl->Present, &present);
    hook((*out)->lpVtbl->ResizeBuffers, &resizeImages);
    Owned<IDXGISwapChain3> chain;
    ok((*out)->lpVtbl->QueryInterface(*out, IID_IDXGISwapChain3, chain.out()), "watch the colours of the window");
    hook(chain->lpVtbl->SetColorSpace1, &setColours);
    return result;
}
HRESULT STDMETHODCALLTYPE describeDisplay(IDXGIOutput6* self, DXGI_OUTPUT_DESC1* out) {
    const auto result = NEXT(self, GetDesc1)(self, out);
    if (SUCCEEDED(result) && bright >= 0) out->ColorSpace = bright ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    return result;
}
// A factory goes out of date when a display changes. Here that may be at any time.
BOOL STDMETHODCALLTYPE upToDate(IDXGIFactory2* self) { return bright < 0 && NEXT(self, IsCurrent)(self); }
void watchDisplays(IDXGIFactory2* factory) {
    for (UINT i = 0;; ++i) {
        Owned<IDXGIAdapter1> adapter;
        if (FAILED(factory->lpVtbl->EnumAdapters1(factory, i, &adapter.object))) return;
        Owned<IDXGIOutput> output;
        Owned<IDXGIOutput6> newer;
        if (FAILED(adapter->lpVtbl->EnumOutputs(adapter.object, 0, &output.object)) ||
            FAILED(output->lpVtbl->QueryInterface(output.object, IID_IDXGIOutput6, newer.out()))) continue;
        return hook(newer->lpVtbl->GetDesc1, &describeDisplay);
    }
}
template<class Function> Function exported(const wchar_t* library, const char* name) {
    const auto module = LoadLibraryExW(library, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto function = module ? GetProcAddress(module, name) : nullptr;
    if (!function) throw std::runtime_error(std::string("Missing ") + name);
    return reinterpret_cast<Function>(reinterpret_cast<void*>(function));
}
} // namespace

void refuse(Call call, unsigned skip, long code, unsigned times) {
    const std::lock_guard lock(mutex);
    wanted = {true, {call, skip, HRESULT(code), times}};
    happened = false;
}
bool refused() {
    const std::lock_guard lock(mutex);
    wanted.first = false;
    return std::exchange(happened, false);
}
unsigned fallible() {
    const std::lock_guard lock(mutex);
    return std::exchange(counted, 0);
}
void hold() {
    ID3D12Device* device = nullptr;
    latest->lpVtbl->GetDevice(latest, IID_ID3D12Device, reinterpret_cast<void**>(&device));
    if (FAILED(device->lpVtbl->CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, IID_ID3D12Fence, reinterpret_cast<void**>(&gate))))
        throw std::runtime_error("Cannot hold the queue");
    device->lpVtbl->Release(device);
    held = latest;
    held->lpVtbl->Wait(held, gate, 1);
}
void release() {
    if (!gate) return;
    gate->lpVtbl->Signal(gate, 1);
    gate->lpVtbl->Release(gate); // A queue that still waits keeps its own reference.
    gate = nullptr;
}
void forget() {
    release();
    held = nullptr;
}
bool pending() {
    const auto it = queues.find(held);
    return it != queues.end() && it->second.fence->lpVtbl->GetCompletedValue(it->second.fence) < it->second.value;
}
void holdCompilers() {
    const std::lock_guard lock(compilers);
    compilersWait = true;
}
void releaseCompilers() {
    {
        const std::lock_guard lock(compilers);
        compilersWait = false;
    }
    compile.notify_all();
}
unsigned heldCompilers() {
    const std::lock_guard lock(compilers);
    return compilersHeld;
}
void mark(unsigned value) { add(Kind::mark, 0, value); }
std::vector<Event> take() {
    const std::lock_guard lock(mutex);
    return std::exchange(events, {});
}
std::uint64_t device() { return latestDevice + number; }
void part(unsigned value) { number = value; }
std::vector<char> shown() { return pixels; }
void displays(bool hdr) { bright = hdr; }
void disturb(void* commands) {
    auto* list = static_cast<List*>(commands);
    list->lpVtbl->ClearState(list, nullptr); // Program, layout, tables, viewport, scissor and targets are gone.
}
Messages messages() {
    if (!debugLog) throw std::runtime_error("The device has no debug layer. Install the Windows Graphics Tools");
    const std::lock_guard lock(mutex);
    return std::exchange(said, {});
}
} // namespace raysynapse::gpu::test::calls

// These two take the place of the entry points in the import library.
extern "C" HRESULT WINAPI D3D12CreateDevice(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID iid, void** out) {
    using namespace raysynapse::gpu::test::calls;
    static const auto create = exported<PFN_D3D12_CREATE_DEVICE>(L"d3d12.dll", "D3D12CreateDevice");
    const auto result = create(adapter, level, iid, out);
    if (FAILED(result) || !out) return result;
    auto* device = static_cast<ID3D12Device*>(*out);
    listen(device);
    auto& table = *device->lpVtbl;
    hook(table.CreateCommittedResource, &createCommitted);
    hook(table.CreateDescriptorHeap, &createDescriptors);
    hook(table.CreateShaderResourceView, &viewSampled);
    hook(table.CopyDescriptorsSimple, &copyDescriptors);
    hook(table.CreateGraphicsPipelineState, &createGraphics);
    hook(table.CreateComputePipelineState, &createCompute);
    hook(table.CreateCommandAllocator, &createAllocator);
    hook(table.CreateCommandList, &createList);
    hook(table.CreateCommandQueue, &createQueue);
    return result;
}
extern "C" HRESULT WINAPI CreateDXGIFactory2(UINT flags, REFIID iid, void** out) {
    using namespace raysynapse::gpu::test::calls;
    using Create = HRESULT(WINAPI*)(UINT, REFIID, void**);
    static const auto create = exported<Create>(L"dxgi.dll", "CreateDXGIFactory2");
    const auto result = create(flags, iid, out);
    if (FAILED(result)) return result;
    auto* factory = static_cast<IDXGIFactory2*>(*out);
    hook(factory->lpVtbl->CreateSwapChainForHwnd, &createChain);
    hook(factory->lpVtbl->IsCurrent, &upToDate);
    watchDisplays(factory);
    return result;
}
