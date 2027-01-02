// SPDX-License-Identifier: MIT
// Private transport fixture: no runtime DLL, config value or game can select it.
// The headers of Windows come first: some still need its macro `far`, which ours take away.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wincodec.h>
#include <wrl/client.h>
#undef near
#undef far
#undef small
#include "vendor-refusals.hpp"
#include "upscaling/upscale-fallbacks.hpp"
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/device/d3d12/upscale/transport-owner.hpp>
#include <raysynapse/device/upscaling/plan.hpp>
#include <raysynapse/materials/environment.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/stage/stage.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
using namespace raysynapse;
namespace v = gpu::d3d12::upscale::vendor;
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
constexpr unsigned width = 240, height = 144;
// In one second the camera moves from one side of the bodies to the other, and their detail changes. The software adapter would
// need too much of its time for that.
constexpr unsigned steadyFrames = 60, softwareSteadyFrames = 3;
constexpr std::uint64_t mib = 1024 * 1024, nativeLimit = 512 * mib, combinedLimit = 960 * mib;
constexpr std::uint64_t defaultPrivateLimit = 448 * mib;
// Both effects providers on an RTX 4090 with the debug layer: the highest run peaked at 461.9 MiB, and runs of one state vary
// by up to 50. The descriptor heap of one pipeline takes 36 of them, 12 more since it has room for every effect in every view.
constexpr std::uint64_t effectsPrivateLimit = 512 * mib;
// WARP peaked at 851.66 MiB of private commit with both effects providers.
constexpr std::uint64_t softwareEffectsPrivateLimit = 896 * mib;
void require(bool ok, const char* text) { if (!ok) throw std::runtime_error(text); }
void check(HRESULT result, const char* text) { require(SUCCEEDED(result), text); }
struct Bounds {
    const std::uint64_t privateLimit;
    HANDLE job = nullptr;
    HANDLE notifications = nullptr;
    std::jthread watchdog;
    Bounds(bool effects, bool software) : privateLimit(!effects ? defaultPrivateLimit : software ? softwareEffectsPrivateLimit : effectsPrivateLimit) {
        std::cout << "LIMITS seconds=280 privateCommitMiB=" << privateLimit / mib
                  << " nativeResourceMiB=" << nativeLimit / mib << " combinedMiB=" << combinedLimit / mib
                  << " frameWaitSeconds=5; driver transients are sampled, not hard capped\n";
        job = CreateJobObjectW(nullptr, nullptr);
        require(job != nullptr, "memoryRefused: cannot create process memory job");
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY;
        limit.ProcessMemoryLimit = privateLimit;
        // A WARP allocation can fail inside the driver and surface as device
        // removal. Record an actual denial separately from the peak estimate.
        notifications = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
        JOBOBJECT_ASSOCIATE_COMPLETION_PORT port{this, notifications};
        require(notifications && SetInformationJobObject(job, JobObjectAssociateCompletionPortInformation,
                                                         &port, sizeof port),
                "Cannot observe the transport private commit limit");
        require(SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof limit) &&
                AssignProcessToJobObject(job, GetCurrentProcess()), "memoryRefused: cannot install private commit limit");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(280);
        watchdog = std::jthread([deadline](std::stop_token stop) {
            while (!stop.stop_requested()) {
                if (std::chrono::steady_clock::now() >= deadline) {
                    std::fputs("FAIL: finite transport deadline expired\n", stderr);
                    TerminateProcess(GetCurrentProcess(), 124);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        });
    }
    ~Bounds() {
        watchdog.request_stop();
        if (watchdog.joinable()) watchdog.join();
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION used{};
        if (QueryInformationJobObject(job, JobObjectExtendedLimitInformation, &used, sizeof used, nullptr))
            std::cout << "Peak private commit bytes=" << used.PeakProcessMemoryUsed << '\n';
        DWORD message{};
        ULONG_PTR key{};
        OVERLAPPED* process{};
        while (GetQueuedCompletionStatus(notifications, &message, &key, &process, 0)) {
            if (message == JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT &&
                reinterpret_cast<ULONG_PTR>(process) == GetCurrentProcessId()) {
                std::cout << "JOB_OBJECT_MSG_PROCESS_MEMORY_LIMIT: Windows denied private commit at "
                          << privateLimit << " bytes\n";
                break;
            }
        }
        CloseHandle(job);
        CloseHandle(notifications);
    }
};
struct Window {
    HWND handle = nullptr;
    explicit Window(unsigned w = width, unsigned h = height) {
        WNDCLASSW type{};
        type.lpfnWndProc = DefWindowProcW; type.hInstance = GetModuleHandleW(nullptr); type.lpszClassName = L"RaySynapseVendorCheck";
        require(RegisterClassW(&type) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS, "Cannot register hidden window");
        handle = CreateWindowExW(0, type.lpszClassName, L"Transport check", WS_OVERLAPPEDWINDOW,
                                 0, 0, int(w), int(h), nullptr, nullptr, type.hInstance, nullptr);
        require(handle != nullptr, "Cannot create hidden presentation window");
    }
    ~Window() { if (handle) DestroyWindow(handle); }
};
struct Event {
    const char* name = "";
    std::uint64_t view = 0, frame = 0;
    std::uintptr_t list = 0;
    unsigned attempt = 0;
    bool nvidia = false;
};
struct Trace {
    struct ObservedInputs {
        unsigned encodes = 0;
        bool sawReactive = false, sawComposition = false, sawNullMasks = false, sawFinitePreExposure = false;
        v::Size render{}, output{};
    };
    // Effects can nest two fixtures. Preallocate their traces off the Windows stack.
    Trace() : events(16384) {}
    std::vector<Event> events;
    unsigned size = 0, attempt = 0;
    bool inside = false, disableDlss = false, disableAmd = false;
    bool refusePrepare = false, refuseEncode = false, lose = false;
    unsigned errors = 0, encoded = 0, preparations = 0;
    ObservedInputs dlssInputs{}, amdInputs{};
    std::uint64_t memoryPeak = 0;
    IDXGISwapChain3* chain = nullptr; // Borrowed only while Player exists.
    UINT pendingBuffer = 0, presentedBuffer = 0;
    void add(const char* name, bool nvidia = false, v::View view = 0, std::uint64_t frame = 0, const void* list = nullptr) {
        require(size < events.size(), "Finite transport trace capacity exceeded");
        events[size++] = {name, view, frame, reinterpret_cast<std::uintptr_t>(list), inside ? attempt : 0, nvidia};
    }
    unsigned count(std::string_view name) const {
        return unsigned(std::count_if(events.begin(), events.begin() + size, [&](const Event& e) { return e.name == name; }));
    }
    void write(const fs::path& file, std::string_view scene) const {
        std::ofstream out(file);
        out << "{\"schema\":1,\"scene\":\"" << scene << "\",\"errors\":" << errors << ",\"memoryPeak\":" << memoryPeak << ",\"events\":[";
        for (unsigned i = 0; i < size; ++i) {
            const auto& e = events[i];
            out << (i ? "," : "") << "{\"event\":\"" << e.name << "\",\"view\":" << e.view << ",\"frame\":" << e.frame
                << ",\"list\":\"" << std::hex << e.list << std::dec << "\",\"attempt\":" << e.attempt << ",\"nvidia\":" << (e.nvidia ? "true" : "false") << "}";
        }
        out << "]}\n";
    }
};
// Intercept the real queue, not a model of its submissions. The temporary queue
// shares the implementation vtable with the already constructed Context queue.
struct QueueWatch {
    using Execute = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
    static inline Execute real = nullptr;
    static inline Trace* trace = nullptr;
    static inline void** slot = nullptr;
    static inline ID3D12CommandQueue* nativeQueue = nullptr;
    static inline bool waits = false; // For the graphics card after each list, so that whatever is written too late shows every time.
    static void STDMETHODCALLTYPE execute(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists) {
        nativeQueue = queue;
        if (trace && trace->inside) {
            if (trace->chain) trace->pendingBuffer = trace->chain->GetCurrentBackBufferIndex();
            for (UINT i = 0; i < count; ++i) trace->add("execute", false, 0, 0, lists[i]);
        }
        real(queue, count, lists);
        if (!waits) return;
        ComPtr<ID3D12Device> device; ComPtr<ID3D12Fence> fence;
        if (FAILED(queue->GetDevice(IID_PPV_ARGS(&device))) || FAILED(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence))) ||
            FAILED(queue->Signal(fence.Get(),1)) || FAILED(fence->SetEventOnCompletion(1,nullptr)))
            std::fputs("FAIL: cannot wait for the queue\n",stderr), TerminateProcess(GetCurrentProcess(),1);
    }
    static void install(ID3D12Device& device, Trace& log) {
        trace = &log;
        if (slot) return;
        ComPtr<ID3D12CommandQueue> queue;
        D3D12_COMMAND_QUEUE_DESC desc{};
        desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        check(device.CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "Cannot observe transport queue");
        slot = &(*reinterpret_cast<void***>(queue.Get()))[10];
        DWORD old = 0;
        require(VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old), "Cannot observe ExecuteCommandLists");
        real = reinterpret_cast<Execute>(*slot); *slot = reinterpret_cast<void*>(&execute);
        DWORD ignored; VirtualProtect(slot, sizeof(void*), old, &ignored);
    }
    static void stop() {
        trace = nullptr;
        if (!slot) return;
        DWORD old = 0;
        if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) {
            *slot = reinterpret_cast<void*>(real);
            DWORD ignored; VirtualProtect(slot, sizeof(void*), old, &ignored);
        }
        slot = nullptr; real = nullptr; nativeQueue = nullptr;
    }
};
// Hard admission for committed resources, including transport/driver allocations
// made through this device after bind. A private COM tag balances destruction.
struct ResourceWatch {
    using Create = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_HEAP_PROPERTIES*, D3D12_HEAP_FLAGS,
        const D3D12_RESOURCE_DESC*, D3D12_RESOURCE_STATES, const D3D12_CLEAR_VALUE*, REFIID, void**);
    static inline Create real = nullptr;
    static inline void** slot = nullptr;
    static inline std::atomic<std::uint64_t> live{0}, peak{0}, allocations{0};
    // What was made while no frame should make anything. Its owner names it afterwards. It lives until the next look.
    static inline std::atomic<bool> steady{false};
    static inline ComPtr<ID3D12Resource> made;
    static constexpr GUID tag{0x8e26b970,0x1e8c,0x452a,{0xaa,0x82,0x7d,0x5c,0x9c,0x06,0x12,0x31}};
    struct Charge final : IUnknown {
        std::atomic<ULONG> references{1}; std::uint64_t bytes;
        explicit Charge(std::uint64_t n) : bytes(n) {}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
            if (!out) return E_POINTER; *out = nullptr;
            if (id != __uuidof(IUnknown)) return E_NOINTERFACE;
            *out = this; AddRef(); return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
        ULONG STDMETHODCALLTYPE Release() override { const auto n = --references; if (!n) { live -= bytes; delete this; } return n; }
    };
    static HRESULT STDMETHODCALLTYPE create(ID3D12Device* device, const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags,
        const D3D12_RESOURCE_DESC* desc, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, REFIID iid, void** out) {
        const auto bytes = device->GetResourceAllocationInfo(0, 1, desc).SizeInBytes;
        auto current = live.load();
        do { if (bytes > nativeLimit || current > nativeLimit - bytes) { if (out) *out = nullptr; return E_OUTOFMEMORY; } }
        while (!live.compare_exchange_weak(current, current + bytes));
        auto previous = peak.load(); while (previous < current + bytes && !peak.compare_exchange_weak(previous, current + bytes)) {}
        const auto result = real(device, heap, flags, desc, state, clear, iid, out);
        if (FAILED(result) || !out || !*out) { live -= bytes; return result; }
        ++allocations;
        ComPtr<ID3D12Resource> resource;
        if (FAILED(static_cast<IUnknown*>(*out)->QueryInterface(IID_PPV_ARGS(&resource)))) { live -= bytes; return result; }
        auto* charge = new(std::nothrow) Charge(bytes);
        if (!charge) { resource.Reset(); static_cast<IUnknown*>(*out)->Release(); *out = nullptr; live -= bytes; return E_OUTOFMEMORY; }
        const auto tagged = resource->SetPrivateDataInterface(tag, charge); charge->Release();
        if (FAILED(tagged)) { resource.Reset(); static_cast<IUnknown*>(*out)->Release(); *out = nullptr; return tagged; }
        if (steady.exchange(false)) made = std::move(resource); // The first of them.
        return result;
    }
    // Its name, its bytes or its size, and its heap. Lets go of it.
    static std::string first() {
        steady = false;
        const auto resource = std::exchange(made, {});
        if (!resource) return "nothing";
        wchar_t name[128]{};
        UINT bytes = sizeof name - sizeof(wchar_t);
        if (FAILED(resource->GetPrivateData(WKPDID_D3DDebugObjectNameW, &bytes, name))) name[0] = 0;
        const auto desc = resource->GetDesc();
        D3D12_HEAP_PROPERTIES heap{};
        (void)resource->GetHeapProperties(&heap, nullptr);
        std::string text;
        for (const wchar_t* c = name; *c; ++c) text += char(*c); // The engine names its resources in plain letters.
        text = (text.empty() ? "a resource without a name" : text) + ", " + std::to_string(desc.Width);
        if (desc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER) text += " x " + std::to_string(desc.Height) + " x " + std::to_string(desc.DepthOrArraySize);
        return text + (heap.Type == D3D12_HEAP_TYPE_UPLOAD ? " (upload)" : heap.Type == D3D12_HEAP_TYPE_READBACK ? " (readback)" : "");
    }
    static void install(ID3D12Device& device) {
        if (slot) return;
        slot = &(*reinterpret_cast<void***>(&device))[27];
        DWORD old = 0;
        require(VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old), "Cannot install resource admission");
        real = reinterpret_cast<Create>(*slot); *slot = reinterpret_cast<void*>(&create);
        DWORD ignored; VirtualProtect(slot, sizeof(void*), old, &ignored);
    }
    static void stop() {
        if (!slot) return;
        DWORD old = 0;
        if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) {
            *slot = reinterpret_cast<void*>(real); DWORD ignored; VirtualProtect(slot, sizeof(void*), old, &ignored);
        }
        slot = nullptr; real = nullptr;
    }
};
struct Fake final : v::Adapter {
    struct View { v::View key = 0; v::Settings settings{}; v::Size render{}; bool pending = false; };
    Trace& log; bool nvidia;
    ID3D12Device* device = nullptr; // Context outlives explicit shutdown.
    std::array<View, 8> views{};
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> program;
    ComPtr<ID3D12DescriptorHeap> descriptors;
    UINT stride = 0;
    v::Reason why = v::Reason::none;
    bool stopped = false;
    Fake(Trace& trace, bool nv) : log(trace), nvidia(nv) { log.add("create", nvidia); }
    ~Fake() override { log.add("destructor", nvidia); }
    void bind(ID3D12Device& native) {
        device = &native; QueueWatch::install(native, log); ResourceWatch::install(native); log.add("bind", nvidia);
        constexpr char shader[] = R"(
Texture2D<float4> source : register(t0);
RWTexture2D<float4> destination : register(u0);
cbuffer Size : register(b0) { uint2 renderSize; uint2 outputSize; uint poison; };
[numthreads(8,8,1)] void main(uint3 p:SV_DispatchThreadID) {
 if (any(p.xy >= outputSize)) return;
 uint2 at = min(p.xy * renderSize / outputSize, renderSize - 1);
 destination[p.xy] = poison ? float4(1,0,1,1) : source.Load(int3(at,0));
})";
        ComPtr<ID3DBlob> code, error, signature;
        check(D3DCompile(shader, sizeof shader - 1, "private-vendor-copy", nullptr, nullptr, "main", "cs_5_0",
              D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
              code.ReleaseAndGetAddressOf(), error.ReleaseAndGetAddressOf()), "Cannot compile private copy program");
        D3D12_DESCRIPTOR_RANGE ranges[2]{{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,1,0,0,0},{D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,1}};
        D3D12_ROOT_PARAMETER parameters[2]{};
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[0].DescriptorTable = {2, ranges};
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[1].Constants = {0,0,5};
        const D3D12_ROOT_SIGNATURE_DESC rootDesc{2, parameters, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        check(D3D12SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1,
              signature.ReleaseAndGetAddressOf(), error.ReleaseAndGetAddressOf()), "Cannot serialize private copy root");
        check(native.CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(), IID_PPV_ARGS(&root)), "Cannot create private copy root");
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature = root.Get(); pso.CS = {code->GetBufferPointer(), code->GetBufferSize()};
        check(native.CreateComputePipelineState(&pso, IID_PPV_ARGS(&program)), "Cannot create private copy pipeline");
        const D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 128, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        check(native.CreateDescriptorHeap(&heap, IID_PPV_ARGS(&descriptors)), "Cannot create private copy descriptors");
        stride = native.GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }
    v::Support query(v::Size output) override {
        v::Support answer;
        answer.provider = nvidia ? gpu::UpscaleActive::dlss : gpu::UpscaleActive::off;
        answer.providerVersion = nvidia ? "private-copy-dlss" : "private-copy-amd";
        answer.available = !(nvidia ? log.disableDlss : log.disableAmd);
        answer.reason = answer.available ? (nvidia ? v::Reason::none : v::Reason::providerSelected) : v::Reason::hardwareUnsupported;
        answer.detail = answer.available ? "" : "private fixture unavailable";
        for (unsigned i = 0; i < answer.modes.size(); ++i) {
            const auto size = gpu::upscaling::renderSize({output.width,output.height}, static_cast<v::Mode>(i));
            answer.modes[i] = {answer.available, answer.available ? v::Reason::none : answer.reason, size.width, size.height, 65536};
        }
        return answer;
    }
    View* find(v::View key) { for (auto& view : views) if (view.key == key) return &view; return nullptr; }
    v::Selection selected(v::View key) const override {
        for (const auto& view : views) if (view.key == key)
            return {nvidia ? gpu::UpscaleActive::dlss : gpu::UpscaleActive::fsr31Runtime,
                    nvidia ? "private-copy-dlss" : "private-copy-amd", view.settings, view.render};
        return {};
    }
    bool prepare(v::View key, const v::Settings& settings) override {
        ++log.preparations; log.add("prepare", nvidia, key);
        if (log.refusePrepare && nvidia) { why = v::Reason::memoryRefused; log.add("prepare-refused", nvidia, key); return false; }
        auto* view = find(key);
        if (!view) {
            const unsigned cap = nvidia ? 4 : unsigned(views.size());
            for (unsigned i = 0; i < cap; ++i) if (!views[i].key) { view = &views[i]; break; }
        }
        if (!view) { why = v::Reason::viewLimit; log.add("view-limit", nvidia, key); return false; }
        require(!view->pending, "prepare before vendor submission completion");
        const auto size = gpu::upscaling::renderSize({settings.output.width,settings.output.height}, settings.mode);
        *view = {key, settings, {size.width,size.height}, false}; why = v::Reason::none;
        return true;
    }
    void state(ID3D12GraphicsCommandList& list, ID3D12Resource* image, D3D12_RESOURCE_STATES expected) {
        require(image != nullptr, "Vendor input is missing");
        ComPtr<ID3D12DebugCommandList> debug;
        check(list.QueryInterface(IID_PPV_ARGS(&debug)), "Debug command-list assertions unavailable");
        if (!debug->AssertResourceState(image, 0, expected)) { ++log.errors; throw std::runtime_error("Wrong vendor resource entry state"); }
    }
    bool encode(v::View key, ID3D12GraphicsCommandList& list, const v::Frame& frame) override {
        auto* view = find(key);
        require(view && !view->pending && frame.render == view->render, "Vendor encode lacks prepared view");
        ++log.encoded;
        const auto inputState = nvidia ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        for (auto* image : {frame.images.color,frame.images.depth,frame.images.motion,frame.images.exposure}) state(list,image,inputState);
        state(list,frame.images.output,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        const auto exposure = frame.images.exposure->GetDesc(), output = frame.images.output->GetDesc();
        require(exposure.Width == 1 && exposure.Height == 1 && exposure.Format == DXGI_FORMAT_R32_FLOAT, "Exposure is not the normalized 1x1 R32 image");
        require(output.Width == view->settings.output.width && output.Height == view->settings.output.height && output.Format == DXGI_FORMAT_R16G16B16A16_FLOAT,
                "Vendor result dimensions or format mismatch");
        require(frame.images.color != frame.images.output && frame.milliseconds >= 0 && frame.preExposure > 0 && std::isfinite(frame.preExposure),
                "Invalid normalized vendor input");
        auto& observed = nvidia ? log.dlssInputs : log.amdInputs;
        ++observed.encodes;
        observed.sawFinitePreExposure = true;
        observed.render = frame.render;
        observed.output = view->settings.output;
        if (nvidia) {
            require(frame.images.reactive == nullptr && frame.images.composition == nullptr,
                    "DLSS unexpectedly received AMD mask planes");
            observed.sawNullMasks = true;
        } else {
            for (auto* mask : {frame.images.reactive,frame.images.composition}) {
                state(list,mask,inputState); const auto desc = mask->GetDesc();
                require(desc.Format == DXGI_FORMAT_R8_UNORM && desc.Width == frame.render.width && desc.Height == frame.render.height,
                        "AMD masks are not separate render-sized R8 planes");
            }
            require(frame.images.reactive != frame.images.composition, "AMD planes alias");
            observed.sawReactive = true;
            observed.sawComposition = true;
        }
        const bool refused = nvidia && (log.refuseEncode || log.lose);
        log.add(refused ? (log.lose ? "encode-lost" : "encode-refused") : "encode", nvidia,key,frame.presentedFrame,&list);
        if (frame.reset) log.add("reset-frame",nvidia,key,frame.presentedFrame,&list);
        // Eight descriptor copies per view outlive the renderer's three flights.
        const auto index = unsigned(view - views.data()) * 8 + unsigned(frame.presentedFrame % 8);
        auto cpu = descriptors->GetCPUDescriptorHandleForHeapStart(); cpu.ptr += SIZE_T(index) * 2 * stride;
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; srv.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(frame.images.color,&srv,cpu); cpu.ptr += stride;
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav{}; uav.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        device->CreateUnorderedAccessView(frame.images.output,nullptr,&uav,cpu);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {frame.images.color,0,inputState,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};
        if (nvidia) list.ResourceBarrier(1,&barrier);
        ID3D12DescriptorHeap* heap = descriptors.Get(); list.SetDescriptorHeaps(1,&heap);
        list.SetComputeRootSignature(root.Get()); list.SetPipelineState(program.Get());
        auto gpu = descriptors->GetGPUDescriptorHandleForHeapStart(); gpu.ptr += UINT64(index) * 2 * stride;
        list.SetComputeRootDescriptorTable(0,gpu);
        const UINT constants[]{frame.render.width,frame.render.height,view->settings.output.width,view->settings.output.height,refused ? 1u : 0u};
        list.SetComputeRoot32BitConstants(1,5,constants,0);
        list.Dispatch((view->settings.output.width+7)/8,(view->settings.output.height+7)/8,1);
        if (nvidia) { std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter); list.ResourceBarrier(1,&barrier); }
        if (log.lose && nvidia) {
            ComPtr<ID3D12Device5> remove; check(device->QueryInterface(IID_PPV_ARGS(&remove)), "Device removal fixture unavailable");
            remove->RemoveDevice(); why = v::Reason::deviceLost; return false;
        }
        why = refused ? v::Reason::evaluationFailed : v::Reason::none;
        view->pending = !refused;
        return !refused;
    }
    void submitted(v::View key) override { auto* view=find(key); require(view && view->pending,"Unrecorded vendor submission"); view->pending=false; log.add("submitted",nvidia,key); }
    void discarded(v::View key) override { if (auto* view=find(key)) view->pending=false; log.add("discarded",nvidia,key); }
    void reset(v::View key) override { log.add("reset",nvidia,key); }
    void release(v::View key) override { if (auto* view=find(key)) { require(!view->pending,"Release of uncompleted vendor recording"); *view={}; } log.add("release",nvidia,key); }
    std::uint64_t bytes() const override { return stopped ? 0 : 65536; }
    v::Reason reason() const override { return why; }
    std::string_view detail() const override { return why == v::Reason::viewLimit ? "private fixture four-view limit" : "private fixture refusal"; }
    void shutdown() override {
        require(!stopped,"Vendor shutdown called twice"); stopped=true; log.add("adapter-shutdown",nvidia);
        for (auto& view:views) view={}; descriptors.Reset(); program.Reset(); root.Reset(); device=nullptr; why=v::Reason::none;
    }
};
std::unique_ptr<v::Adapter> create(void* user, bool nvidia) { return std::make_unique<Fake>(*static_cast<Trace*>(user),nvidia); }
bool bind(void*, v::Adapter& adapter, ID3D12Device& device) { static_cast<Fake&>(adapter).bind(device); return true; }
bool attach(void* user, v::Adapter&, IDXGISwapChain3*& chain) {
    require(chain!=nullptr,"Proxy attach precedes chain construction");
    auto& trace=*static_cast<Trace*>(user); trace.chain=chain; trace.add("attach"); return true;
}
void event(void* user, v::TestEvent value) {
    constexpr std::array<const char*, 6> names{"beforeGraphics","deviceReady","chainAttached","presented","shutdown","destroyed"};
    auto& trace=*static_cast<Trace*>(user);
    if(value==v::TestEvent::presented) trace.presentedBuffer=trace.pendingBuffer;
    if(value==v::TestEvent::destroyed) trace.chain=nullptr;
    trace.add(names.at(static_cast<unsigned>(value)));
}
struct Fixture {
    Trace trace;
    v::TestFactory factory{&trace,create,bind,attach,event};
    render::Log messages;
    Window window;
    explicit Fixture(unsigned w = width, unsigned h = height) : window(w, h) {
        v::installTestFactory(&factory);
        messages.show(render::LogLevel::detail);
        messages.pass([&](const render::LogLine& line) {
            if (line.text.starts_with("D3D12 [") && line.level >= render::LogLevel::warning) ++trace.errors;
            if (line.level >= render::LogLevel::warning) std::cerr << line.text << '\n';
        });
        messages.start();
    }
    ~Fixture() { v::installTestFactory(nullptr); QueueWatch::stop(); ResourceWatch::stop(); }
};
struct Player {
    Fixture& fixture;
    materials::Environment light;
    stage::Stage place{stage::Budget{},stage::Skin::gpu};
    std::unique_ptr<gpu::Pipeline> pipeline;
    unsigned frame = 0, targets = 0, viewWidth = width, viewHeight = height;
    bool effectsScene = false;
    Player(Fixture& f, const fs::path& root, bool debug, bool shaders, bool software, bool absent = false, bool off = false,
           bool nvidiaEnabled = true, bool withEffects = false, unsigned w = width, unsigned h = height, bool culled = true) : fixture(f),
        light(materials::bakeEnvironment(64,32,std::vector<glm::vec3>(64*32,{.42f,.48f,.58f}),32,64)),
        viewWidth(w), viewHeight(h), effectsScene(withEffects) {
        for (const char* name : {"plate.pack","star.rig"}) {
            std::ifstream input(root/"bodies"/name,std::ios::binary);
            require(bool(input),"Missing existing body fixture");
            const std::vector<char> bytes(std::istreambuf_iterator<char>(input),{});
            (void)place.spawn(place.load(std::as_bytes(std::span(bytes)),name));
        }
        if (effectsScene) {
            const auto addShape = [&](render::Geometry shape, render::Material material, glm::vec3 pos) {
                const auto name = material.name;
                render::MeshBuilder builder;
                const auto surface = builder.material(std::move(material));
                builder.mesh(std::move(shape), surface);
                (void)place.spawn(place.load(builder.finish(), name), glm::translate(glm::mat4(1), pos));
            };
            addShape(render::plane(8.f, 8.f),
                     {.name = "Reflective floor", .base = {.32f, .34f, .38f, 1.f}, .roughness = .08f, .metallic = .1f},
                     {0.f, 0.f, 0.f});
            addShape(render::sphere(.55f, 16, 8),
                     {.name = "Blended glass", .base = {.35f, .7f, .9f, .3f}, .roughness = .08f, .blend = true, .doubleSided = true},
                     {0.f, 1.f, .8f});
            addShape(render::box(.4f, .4f, .4f),
                     {.name = "Bloom emitter", .base = {1.f, .9f, .7f, 1.f}, .emissive = {12.f, 9.f, 4.f}, .roughness = .4f},
                     {-.8f, 1.2f, .2f});
        }
        gpu::Quality quality{.shadowResolution=128,.photometric=true,.environment=&light};
        quality.temporalScale=gpu::TemporalScale::native; quality.sunCascades=3; quality.pageSize=512; quality.sunDistance=40;
        quality.outputPass=true; quality.skinning=place.skinning(); quality.occlusionCulling=culled;
        if (effectsScene) { quality.screenReflections=true; quality.weather=true; quality.openSky=true; }
        if (!absent) quality.upscale=gpu::Upscale{.mode=off ? gpu::UpscaleMode::off : gpu::UpscaleMode::quality};
        gpu::Config config{.width=viewWidth,.height=viewHeight,.shaderDirectory=root/"shaders",.window=absent || off ? nullptr : fixture.window.handle,
                           .debug=debug || shaders,.debugShaders=shaders,.trackMemory=true,.softwareAdapter=software,.repeatable=true};
        if (!off) {
            if (nvidiaEnabled)
                config.vendorUpscaling={.projectId="7ba1e635-941b-4ff0-b84e-cf64b36bd29e",.engineVersion="1.0",
                                        .nvidiaRuntime=fs::absolute(root/"private-nvidia"),.amdRuntime=fs::absolute(root/"private-amd")};
            else
                config.vendorUpscaling={.amdRuntime=fs::absolute(root/"private-amd")};
        }
        pipeline=std::make_unique<gpu::Pipeline>(place.scene(),config,quality);
        std::cout<<"ADAPTER "<<pipeline->adapter()<<'\n';
    }
    void setTargets(unsigned count) {
        std::vector<gpu::RenderTarget> descriptions(count,{viewWidth,viewHeight});
        pipeline->setTargets(descriptions); targets=count;
        for (unsigned i=0;i<count;++i) pipeline->setUpscale(i,{.mode=gpu::UpscaleMode::quality});
    }
    gpu::UpscaleState draw(bool cut=false, upscale_host::WindowCapture* readback=nullptr) {
        (void)place.update(1/60.f); (void)place.sync(*pipeline);
        const float turn = effectsScene ? .05f * float(frame) : 0.f;
        const glm::vec3 eye(.8f + .4f * std::sin(turn), 1.5f, 4.f * std::cos(turn)), aim(0,.8f,0);
        render::ViewInput input{.camera={eye,glm::normalize(aim-eye),1.f,float(viewWidth)/float(viewHeight),.05f,200},
                                .width=viewWidth,.height=viewHeight,.time=float(frame)/60,.sampling=render::Sampling::temporal};
        input.cut=cut;
        gpu::Lighting lighting; lighting.direction=glm::normalize(glm::vec3(.45f,.62f,.35f));
        lighting.radiance={3.4f,3.1f,2.7f}; lighting.ambient={0,0,0}; lighting.clear={.42f,.48f,.58f,1};
        gpu::Effects effects; effects.extent=40; effects.indirect=effects.bounceRadius=0; effects.samples=1;
        effects.lastPass = readback;
        if (effectsScene) {
            const double elapsed = double(frame) / 60.;
            effects.reflections = 1.f;
            effects.exposure.mode = gpu::ExposureMode::automatic;
            effects.exposure.seconds = 1.f / 60.f;
            effects.finish.bloom = .15f;
            effects.weather.temperature = 12.f;
            effects.weather.humidity = .9f;
            effects.weather.precipitation = 12.f;
            effects.weather.snowFraction = 0.f;
            effects.weather.wind = {4.f, 1.f};
            effects.weather.seconds = 20. + elapsed;
            effects.weather.drift = glm::dvec2(effects.weather.wind) * effects.weather.seconds;
            effects.weather.carried = true;
            effects.weatherLook.veil = 2.f;
            effects.weatherLook.shutter = .025f;
            auto& sky = effects.openSky;
            sky.tier = render::SkyTier::low;
            sky.sunlight = 4.f;
            sky.sun = glm::normalize(glm::vec3(.4f, .65f, .35f));
            sky.time = 20. + elapsed * 10.;
            sky.driftX = 240. + elapsed * 120.;
            sky.driftZ = 60. + elapsed * 30.;
            sky.highClouds.cirrus = .7f;
            effects.continuousLighting = true;
        }
        const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        gpu::UpscaleState state;
        do {
            ++fixture.trace.attempt; fixture.trace.inside=true;
            try {
                for (unsigned i=0;i<targets;++i) pipeline->renderTo(i,input,lighting,effects,place.policy());
                if (readback) readback->arm();
                pipeline->draw(input,lighting,effects,place.policy());
            } catch (...) { fixture.trace.inside=false; throw; }
            fixture.trace.inside=false; state=pipeline->upscaleState();
            const auto memory=pipeline->memory();
            fixture.trace.memoryPeak=std::max(fixture.trace.memoryPeak,memory.program+std::max(memory.bytes,memory.used.value_or(0)));
            require(memory.bytes <= nativeLimit && fixture.trace.memoryPeak <= combinedLimit,"memoryRefused: sampled transport memory ceiling");
            bool anyPreparing=state.preparing;
            for (unsigned i=0;i<targets;++i) anyPreparing|=pipeline->upscaleState(i).preparing;
            if (!anyPreparing) break;
            require(std::chrono::steady_clock::now()<until,"Transport preparation exceeded five seconds");
            Sleep(2);
        } while (true);
        ++frame; return state;
    }
    std::vector<char> capture(const fs::path& file) {
        if (fixture.trace.chain) {
            auto* queue=QueueWatch::nativeQueue;
            require(queue!=nullptr,"No native queue for presentation readback");
            ComPtr<ID3D12Device> device; check(queue->GetDevice(IID_PPV_ARGS(&device)),"Readback device unavailable");
            ComPtr<ID3D12Resource> surface;
            check(fixture.trace.chain->GetBuffer(fixture.trace.presentedBuffer,IID_PPV_ARGS(&surface)),"Last presented surface unavailable");
            const auto description=surface->GetDesc();
            require(description.Format==DXGI_FORMAT_R8G8B8A8_UNORM,"Private presentation readback requires SDR RGBA8");
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{}; UINT64 bytes=0;
            device->GetCopyableFootprints(&description,0,1,0,&layout,nullptr,nullptr,&bytes);
            D3D12_RESOURCE_DESC buffer{}; buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER; buffer.Width=bytes;
            buffer.Height=buffer.DepthOrArraySize=buffer.MipLevels=1; buffer.SampleDesc.Count=1; buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                             D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
            ComPtr<ID3D12Resource> readback;
            check(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buffer,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&readback)),"Readback memory refused");
            ComPtr<ID3D12CommandAllocator> allocator; ComPtr<ID3D12GraphicsCommandList> list;
            check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)),"Readback allocator refused");
            check(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&list)),"Readback list refused");
            D3D12_RESOURCE_BARRIER barrier{}; barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition={surface.Get(),0,D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_COPY_SOURCE}; list->ResourceBarrier(1,&barrier);
            D3D12_TEXTURE_COPY_LOCATION source{}; source.pResource=surface.Get(); source.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION target{}; target.pResource=readback.Get(); target.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; target.PlacedFootprint=layout;
            list->CopyTextureRegion(&target,0,0,0,&source,nullptr);
            std::swap(barrier.Transition.StateBefore,barrier.Transition.StateAfter); list->ResourceBarrier(1,&barrier);
            check(list->Close(),"Readback list did not close");
            ID3D12CommandList* submitted=list.Get(); queue->ExecuteCommandLists(1,&submitted);
            ComPtr<ID3D12Fence> fence; check(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence)),"Readback fence refused");
            struct Handle { HANDLE value=CreateEventW(nullptr,FALSE,FALSE,nullptr); ~Handle(){if(value) CloseHandle(value);} } completion;
            require(completion.value!=nullptr,"Readback event refused");
            check(queue->Signal(fence.Get(),1),"Readback queue signal failed"); check(fence->SetEventOnCompletion(1,completion.value),"Readback fence event failed");
            require(WaitForSingleObject(completion.value,5000)==WAIT_OBJECT_0,"Readback exceeded five seconds");
            check(device->GetDeviceRemovedReason(),"Device lost during presentation readback");
            void* mapped=nullptr; const D3D12_RANGE range{0,SIZE_T(bytes)};
            check(readback->Map(0,&range,&mapped),"Cannot map presentation readback");
            std::vector<char> pixels(std::size_t(description.Width)*description.Height*4);
            for(UINT y=0;y<description.Height;++y)
                std::memcpy(pixels.data()+std::size_t(y)*description.Width*4,static_cast<const char*>(mapped)+layout.Offset+std::size_t(y)*layout.Footprint.RowPitch,std::size_t(description.Width)*4);
            const D3D12_RANGE written{0,0}; readback->Unmap(0,&written);
            auto picture=file; picture.replace_extension(".ppm"); std::ofstream output(picture,std::ios::binary);
            output<<"P6\n"<<description.Width<<' '<<description.Height<<"\n255\n";
            for(std::size_t i=0;i<pixels.size();i+=4) output.write(pixels.data()+i,3);
            require(bool(output),"Cannot preserve presentation picture");
            return pixels;
        }
        pipeline->capture(file);
        std::ifstream input(file,std::ios::binary); require(bool(input),"Missing picture capture");
        return {std::istreambuf_iterator<char>(input),{}};
    }
};
void order(const Trace& log) {
    for (unsigned i=0;i<log.size;++i) {
        const auto& e=log.events[i];
        const bool success=std::string_view(e.name)=="encode";
        if (!success && std::string_view(e.name)!="encode-refused" && std::string_view(e.name)!="encode-lost") continue;
        std::array<std::uintptr_t,3> after{}; unsigned count=0;
        bool sawSubmittedBetweenVendorAndDisplay=false;
        for (unsigned j=i+1;j<log.size && log.events[j].attempt==e.attempt;++j) {
            const std::string_view name=log.events[j].name;
            if (name.starts_with("encode") || name=="prepare") break;
            if (name=="execute" && count<3) after[count++]=log.events[j].list;
            if (name=="submitted" && log.events[j].view==e.view) {
                require(success && count==2,"Vendor submitted event is out of order");
                sawSubmittedBetweenVendorAndDisplay=true;
            }
        }
        if (success) {
            require(count==3 && after[0]!=e.list && after[1]==e.list && after[2]==after[0] && sawSubmittedBetweenVendorAndDisplay,
                    "Post-encode queue order is not scene, isolated vendor, display");
        } else {
            require(count==0,"Refused scene, vendor or display commands were submitted");
            for (unsigned j=i;j>0 && log.events[j-1].attempt==e.attempt;--j) {
                const std::string_view name=log.events[j-1].name;
                if (name=="prepare" || name=="submitted" || name.starts_with("encode")) break;
                require(name!="execute","Scene commands submitted before refused vendor encode");
            }
        }
    }
}
void lifetime(const Trace& log, bool expectAttach = true) {
    const auto at=[&](std::string_view name) { for(unsigned i=0;i<log.size;++i) if (log.events[i].name==name) return i; return log.size; };
    if (expectAttach) {
        require(at("beforeGraphics")<at("create") && at("create")<at("deviceReady") && at("deviceReady")<at("bind"),
                "DLSS startup is not before graphics/device binding");
        require(at("attach")<at("presented") && at("chainAttached")<at("presented"),"DLSS chain was not attached before first Present");
    } else {
        require(at("beforeGraphics")<at("deviceReady") && at("deviceReady")<at("create") && at("create")<at("bind"),
                "AMD-only startup did not bind after device creation");
        require(log.count("attach")==0 && log.count("chainAttached")==0,"AMD-only path unexpectedly attached a swap-chain proxy");
    }
    require(log.count("shutdown")==1 && log.count("destroyed")==1,"Session shutdown/destruction must occur once");
    require(at("adapter-shutdown")<at("destroyed") && at("destroyed")<at("destructor"),"Vendor resources or module outlive the wrong native boundary");
}
// Staging that no frame needs any more may go back during steady frames. No name may take more, also not while another gives back.
void requireNoGrowth(const render::MemoryReport& before, const render::MemoryReport& after) {
    for (const auto& use : after.uses) {
        const auto was = std::ranges::find_if(before.uses, [&](const auto& u) { return u.name == use.name && u.kind == use.kind && u.heap == use.heap; });
        const auto bytes = was == before.uses.end() ? 0 : was->bytes;
        if (use.bytes > bytes)
            throw std::runtime_error("Steady vendor-effects frame grew GPU memory: " + use.name + " from " + std::to_string(bytes) + " to " +
                                     std::to_string(use.bytes) + " bytes, in all from " + std::to_string(before.bytes) + " to " + std::to_string(after.bytes));
    }
}
} // namespace

int vendorRefusals(const fs::path& root, const fs::path& out, std::string_view scene, bool debug, bool shaders, bool software) {
    require(debug || shaders,"Vendor transport checks require --debug");
    constexpr std::array scenes{"vendor-startup","vendor-amd","vendor-prepare","vendor-encode","vendor-lost","vendor-views","vendor-mode","vendor-targets","vendor-hidden","vendor-off","vendor-missing-file","vendor-wrong-file","vendor-foreign-card","vendor-memory-refused","vendor-effects"};
    require(std::ranges::find(scenes,scene,[](const char* s){ return std::string_view(s); })!=scenes.end(),"Unknown vendor scene");
    Bounds bounds(scene=="vendor-effects", software);
    if (scene=="vendor-missing-file") return upscale_fallbacks::runOne(root/"shaders",out,"missing-file",debug || shaders,software);
    if (scene=="vendor-wrong-file") return upscale_fallbacks::runOne(root/"shaders",out,"wrong-file",debug || shaders,software);
    if (scene=="vendor-foreign-card") return upscale_fallbacks::runOne(root/"shaders",out,"foreign-card",debug || shaders,software);
    if (scene=="vendor-memory-refused") return upscale_fallbacks::runOne(root/"shaders",out,"memory-refused",debug || shaders,software);
    if (scene=="vendor-effects") {
        // Quality mode at 384x216 draws 256x144, meeting the 256-pixel minimum for upscaled clouds.
        constexpr unsigned effectsWidth = 384, effectsHeight = 216;
        const auto runEffects = [&](bool nvidia) {
            Fixture fixture(effectsWidth, effectsHeight);
            auto& trace = fixture.trace;
            trace.disableDlss = !nvidia;
            trace.disableAmd = nvidia;
            try {
                {
                    Player player(fixture,root,debug,shaders,software,false,false,nvidia,true,effectsWidth,effectsHeight);
                    auto state = player.draw(true);
                    const auto expected = nvidia ? gpu::UpscaleActive::dlss : gpu::UpscaleActive::fsr31Runtime;
                    require(state.active==expected,"Vendor effects did not draw with expected provider");
                    const auto cloudDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
                    while (player.pipeline->openSkyState().cloudsComing) {
                        require(std::chrono::steady_clock::now() < cloudDeadline, "OpenSky high clouds did not finish compiling");
                        Sleep(20);
                        state = player.draw();
                    }
                    require(player.pipeline->openSkyState().reason.empty(), "OpenSky high clouds reported a failure");
                    // Settle all three flight slots and consecutive drifting high-cloud frames before steady checks.
                    for (unsigned settle = 0; settle < 4; ++settle)
                        state = player.draw();
                    require(state.active==expected && state.historyFrames>=5,"Vendor effects failed to warm up across flights");
                    const auto allocsBefore = ResourceWatch::allocations.load();
                    const auto memBefore = player.pipeline->memory();
                    ResourceWatch::steady = true;
                    for (unsigned i=0;i<(software ? softwareSteadyFrames : steadyFrames);++i) state = player.draw();
                    const auto made = ResourceWatch::first();
                    require(state.active==expected,"Vendor effects dropped out during steady frames");
                    if (ResourceWatch::allocations.load()!=allocsBefore)
                        throw std::runtime_error("Steady vendor-effects frame allocated GPU resources: " + made);
                    requireNoGrowth(memBefore, player.pipeline->memory());
                    const auto& observed = nvidia ? trace.dlssInputs : trace.amdInputs;
                    require(observed.encodes>=8 && observed.sawFinitePreExposure && observed.render.width>=256 &&
                            observed.output.width==effectsWidth && observed.output.height==effectsHeight,
                            "Vendor effects missed expected normalized inputs");
                    const auto memJson = player.pipeline->memory().json();
                    if (nvidia) {
                        require(observed.sawNullMasks && !observed.sawReactive && !observed.sawComposition,
                                "DLSS effects path must not allocate or receive AMD masks");
                        require(memJson.find("DLSS vendor history")!=std::string::npos,"Pipeline::memory omitted DLSS entry");
                        require(memJson.find("Vendor composite snapshot")==std::string::npos &&
                                memJson.find("Vendor reactive mask")==std::string::npos &&
                                memJson.find("Vendor composition mask")==std::string::npos &&
                                memJson.find("Upscale cloud constants")==std::string::npos,
                                "DLSS must not allocate AMD mask, snapshot or cloud-mask resources");
                    } else {
                        require(observed.sawReactive && observed.sawComposition && !observed.sawNullMasks,
                                "AMD effects path must receive separate render-sized R8 masks");
                        require(memJson.find("AMD vendor history")!=std::string::npos,"Pipeline::memory omitted AMD entry");
                        require(memJson.find("Vendor composite snapshot")!=std::string::npos &&
                                memJson.find("Vendor reactive mask")!=std::string::npos &&
                                memJson.find("Vendor composition mask")!=std::string::npos &&
                                memJson.find("Upscale cloud constants")!=std::string::npos,
                                "AMD effects path must allocate mask, snapshot and cloud-mask resources");
                    }
                    // Both providers present to a window, but only DLSS attaches a proxy.
                    // Read back before Present on a separate frame so the steady checks count no capture allocations.
                    upscale_host::WindowCapture capture;
                    state = player.draw(false, &capture);
                    require(state.active==expected && !state.heldLastPicture, "Vendor effects did not draw the capture frame");
                    const auto* picture = nvidia ? "dlss-effects.png" : "amd-effects.png";
                    upscale_host::requireNonBlankPicture(capture.save(out / picture), picture);
                    std::ofstream(out/(nvidia ? "dlss-memory.json" : "amd-memory.json"))<<memJson<<'\n';
                    require(trace.errors==0,"D3D12 debug layer reported an error or warning in vendor-effects");
                }
                order(trace);
                lifetime(trace,nvidia);
                require(ResourceWatch::live==0,"Vendor effects leaked native resources across teardown");
                trace.write(out/(nvidia ? "transport-dlss-effects.json" : "transport-amd-effects.json"),
                            nvidia ? "vendor-effects-dlss" : "vendor-effects-amd");
                std::ofstream(out/(nvidia ? "messages-dlss.json" : "messages-amd.json"))<<fixture.messages.json()<<'\n';
                std::cout<<"PASS vendor-effects("<<(nvidia ? "dlss" : "amd")<<") encodes="<<trace.encoded
                         <<" steadyAllocs=0 nativePeak="<<ResourceWatch::peak<<" sampledCombinedPeak="<<trace.memoryPeak<<'\n';
            } catch(...) {
                trace.write(out/(nvidia ? "transport-dlss-effects.json" : "transport-amd-effects.json"),
                            nvidia ? "vendor-effects-dlss" : "vendor-effects-amd");
                std::ofstream(out/(nvidia ? "messages-dlss.json" : "messages-amd.json"))<<fixture.messages.json()<<'\n';
                throw;
            }
        };
        runEffects(true);
        runEffects(false);
        return 0;
    }
    if (scene=="vendor-hidden") {
        // In the first frames nobody knows yet what shows, so every tested object waits for the commands of the graphics card.
        const auto draw=[&](bool culled) {
            Fixture fixture;
            fixture.trace.disableAmd=true;
            std::vector<std::vector<char>> pictures;
            {
                Player player(fixture,root,debug,shaders,software,false,false,true,false,width,height,culled);
                QueueWatch::waits=true;
                for(unsigned i=0;i<6;++i) {
                    require(player.draw(i==0).active==gpu::UpscaleActive::dlss,"The requested transport provider did not draw");
                    pictures.push_back(player.capture(out/((culled ? "tested-" : "all-")+std::to_string(i)+".png")));
                }
                QueueWatch::waits=false;
                require(!culled || player.pipeline->occlusionCulling().tested,"The occlusion test looked at nothing");
                require(fixture.trace.errors==0,"D3D12 debug layer reported a transport error or warning");
            }
            order(fixture.trace); lifetime(fixture.trace);
            return pictures;
        };
        const auto all=draw(false), tested=draw(true);
        for(std::size_t i=0;i<all.size();++i)
            if(tested[i]!=all[i]) throw std::runtime_error("With a vendor the occlusion test changes the picture of frame "+std::to_string(i));
        std::cout<<"PASS vendor-hidden pictures="<<all.size()<<'\n';
        return 0;
    }
    {
    Fixture fixture;
    auto& trace=fixture.trace;
    trace.disableDlss=scene=="vendor-amd";
    trace.disableAmd=scene!="vendor-amd";
    trace.refusePrepare=scene=="vendor-prepare";
    try {
        if (scene=="vendor-off") {
            std::vector<char> absent;
            { Player player(fixture,root,debug,shaders,software,true); (void)player.draw(true); absent=player.capture(out/"absent.png"); }
            { Player player(fixture,root,debug,shaders,software,false,true); (void)player.draw(true); require(player.capture(out/"off.png")==absent,"Off differs from absent picture"); }
            require(trace.count("create")==0 && trace.count("attach")==0 && trace.encoded==0,"Absent or empty-runtime off creates a vendor");
        } else {
            {
                Player player(fixture,root,debug,shaders,software);
                auto state=player.draw(true);
                const auto expected=scene=="vendor-amd" ? gpu::UpscaleActive::fsr31Runtime : scene=="vendor-prepare" ? gpu::UpscaleActive::fsr31 : gpu::UpscaleActive::dlss;
                require(state.active==expected,"The requested transport provider did not draw");
                (void)player.draw();
                const auto before=player.capture(out/"before.png");
                if (scene=="vendor-startup") {
                    require(player.pipeline->memory().json().find("DLSS vendor history")!=std::string::npos,
                            "Pipeline::memory did not report DLSS vendor bytes");
                } else if (scene=="vendor-prepare") {
                    const auto attempts=trace.preparations;
                    for(unsigned i=0;i<3;++i) (void)player.draw(); // Each frame in flight has made its own by then.
                    const auto count=ResourceWatch::allocations.load();
                    ResourceWatch::steady=true;
                    for(unsigned i=0;i<3;++i) state=player.draw();
                    const auto made=ResourceWatch::first();
                    require(state.active==gpu::UpscaleActive::fsr31,"The built-in FSR stopped after a refused vendor");
                    if(ResourceWatch::allocations.load()!=count)
                        throw std::runtime_error("The built-in FSR starts again in a steady frame: "+made);
                    require(trace.preparations==attempts && trace.encoded==0,"Prepare refusal was retried in steady frames");
                    require(player.pipeline->upscaleState().support.dlss.reason==gpu::UpscaleReason::memoryRefused,"Prepare refusal reason was lost");
                } else if (scene=="vendor-encode") {
                    trace.refuseEncode=true; state=player.draw();
                    require(state.heldLastPicture && state.reason==gpu::UpscaleReason::evaluationFailed,"Encode refusal did not retain the last picture/reason");
                    require(player.capture(out/"refused.png")==before,"Discarded poison commands changed the retained picture");
                    const auto attempts=trace.encoded;
                    for(unsigned i=0;i<3;++i) state=player.draw();
                    require(state.active==gpu::UpscaleActive::fsr31 && trace.encoded==attempts,"Encode refusal did not latch built-in fallback");
                } else if (scene=="vendor-lost") {
                    trace.lose=true; bool removed=false;
                    try { (void)player.draw(); } catch(const gpu::DeviceLost&) { removed=true; }
                    require(removed && player.pipeline->lost().has_value(),"Removed device did not report DeviceLost");
                } else if (scene=="vendor-views") {
                    player.setTargets(4); (void)player.draw();
                    unsigned dlss=player.pipeline->upscaleState().active==gpu::UpscaleActive::dlss ? 1 : 0, fallback=0;
                    for(unsigned i=0;i<4;++i) {
                        const auto view=player.pipeline->upscaleState(i);
                        dlss+=view.active==gpu::UpscaleActive::dlss;
                        fallback+=view.active==gpu::UpscaleActive::fsr31;
                    }
                    fallback+=player.pipeline->upscaleState().active==gpu::UpscaleActive::fsr31;
                    require(dlss==4 && fallback==1 && trace.count("view-limit")>0,"Four views plus fifth refusal is not isolated");
                    const auto first=trace.size; (void)player.draw();
                    std::uint64_t serial=UINT64_MAX; unsigned views=0;
                    for(unsigned i=first;i<trace.size;++i) if(std::string_view(trace.events[i].name)=="encode" && trace.events[i].nvidia) {
                        if(serial==UINT64_MAX) serial=trace.events[i].frame;
                        require(serial==trace.events[i].frame,"Subviews used different presentation tokens"); ++views;
                    }
                    require(views==4,"Four active DLSS views did not encode");
                } else if (scene=="vendor-mode") {
                    const auto old=player.pipeline->upscaleState();
                    player.pipeline->setUpscale({.mode=gpu::UpscaleMode::native});
                    const auto pending=player.pipeline->upscaleState();
                    require(pending.width==old.width && pending.active==old.active,"Mode edit destroyed completed view state");
                    state=player.draw();
                    require(state.active==gpu::UpscaleActive::dlss && state.width==width && state.height==height && state.historyFrames==1,"Mode replacement did not reset its committed history");
                } else if (scene=="vendor-targets") {
                    player.setTargets(1); (void)player.draw(); const auto releases=trace.count("release");
                    player.setTargets(0); (void)player.draw(); require(trace.count("release")>releases,"Removed target retained its vendor view");
                    player.setTargets(2); (void)player.draw();
                    for(unsigned i=0;i<2;++i) require(player.pipeline->upscaleState(i).active==gpu::UpscaleActive::dlss,"Added target failed to acquire independent vendor view");
                }
                if(scene!="vendor-lost") {
                    (void)player.capture(out/"after.png");
                    std::ofstream(out/"memory.json")<<player.pipeline->memory().json()<<'\n';
                    require(trace.errors==0,"D3D12 debug layer reported a transport error or warning");
                }
            }
            order(trace); lifetime(trace);
        }
        require(ResourceWatch::live==0,"Native fixture resources leaked across teardown");
        trace.write(out/"transport.json",scene);
        std::ofstream(out/"messages.json")<<fixture.messages.json()<<'\n';
        std::cout<<"PASS "<<scene<<" encodes="<<trace.encoded<<" preparations="<<trace.preparations<<" nativePeak="<<ResourceWatch::peak<<" sampledCombinedPeak="<<trace.memoryPeak<<'\n';
    } catch(...) {
        trace.write(out/"transport.json",scene);
        std::ofstream(out/"messages.json")<<fixture.messages.json()<<'\n';
        throw;
    }
    }
    if (scene=="vendor-amd") {
        Fixture amdOnly;
        {
            Player player(amdOnly,root,debug,shaders,software,false,false,false);
            const auto state=player.draw(true);
            require(state.active==gpu::UpscaleActive::fsr31Runtime,"AMD-only transport did not draw");
            (void)player.draw();
            require(player.pipeline->memory().json().find("AMD vendor history")!=std::string::npos,
                    "Pipeline::memory did not report AMD vendor bytes");
            require(amdOnly.trace.errors==0,"D3D12 debug layer reported a transport error on AMD-only path");
        }
        order(amdOnly.trace);
        lifetime(amdOnly.trace,false);
        require(ResourceWatch::live==0,"AMD-only fixture resources leaked across teardown");
        amdOnly.trace.write(out/"transport-amd-only.json","vendor-amd-only");
    }
    return 0;
}
