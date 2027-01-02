#include "amd.hpp"
#include "amd-policy.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <initializer_list>
#include <map>
#include <utility>
#include <limits>
#include <bit>

#if defined(_WIN32) && defined(RAYSYNAPSE_ENABLE_FSR_SIGNED)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <ffx_api.h>
#include <ffx_upscale.h>
#include <dx12/ffx_api_dx12.h>
#include <atomic>
#include <mutex>
#endif

namespace raysynapse::gpu::d3d12::upscale::vendor {
namespace {
using detail::AmdCalls;
using detail::AmdResult;
using detail::AmdProvider;
[[maybe_unused]] constexpr std::array<std::string_view, 2> AMD_FILES{
    "amd_fidelityfx_loader_dx12.dll", "amd_fidelityfx_upscaler_dx12.dll"};
constexpr std::uint64_t AMD_RESOURCES = (1ULL << 6) - 1;
Support unavailable(Reason reason, std::string detail) {
    Support support; support.reason = reason; support.detail = std::move(detail);
    for (auto& mode : support.modes) mode.reason = reason;
    return support;
}
}
struct Amd::Impl {
    struct Context {
        std::uintptr_t handle = 0;
        logic::ViewState state;
        AmdProvider provider;
        std::uint64_t required = 0;
    };
    std::unique_ptr<AmdCalls> calls;
    std::map<View, Context> views;
    Reason reason = Reason::notBuilt;
    std::string diagnostic = "AMD signed runtime support is not built";
    bool disabled = false;
    explicit Impl(std::unique_ptr<AmdCalls> api = {}) : calls(std::move(api)) {
        if (calls) { reason = Reason::none; diagnostic.clear(); }
    }
    bool result(AmdResult r) {
        reason = r.reason; diagnostic = std::move(r.detail); return bool(r);
    }
    bool fail(Reason r, std::string text) { return result({r, std::move(text)}); }
    bool stop() {
        disabled = true;
        if (!calls) return true;
        for (auto it = views.begin(); it != views.end();) {
            auto outcome = calls->destroy(it->second.handle);
            if (!outcome) { result(std::move(outcome)); return false; }
            it = views.erase(it);
        }
        auto outcome = calls->finish();
        if (!outcome) { result(std::move(outcome)); return false; }
        calls.reset(); reason = Reason::notPrepared; diagnostic = "AMD signed runtime has been shut down"; return true;
    }
    ~Impl() {
        // If a broken vendor refuses destruction, keep its module, device and
        // descriptor storage alive until process exit. Freeing underneath it
        // could access released COM objects. Explicit shutdown exposes the error.
        if (!stop()) (void)calls.release();
    }
};

#if defined(_WIN32) && defined(RAYSYNAPSE_ENABLE_FSR_SIGNED)
namespace {
using Microsoft::WRL::ComPtr;
std::atomic_flag amdOwner{};
class NativeAmd final : public AmdCalls {
    struct NativeContext;
    // The pinned DX12 callbacks have no user pointer. Serial FFX calls install
    // their context allocator here; allocation callbacks from vendor workers are
    // supported while the enclosing synchronous call is live. No fallback pool.
    static inline std::mutex callMutex;
    static inline std::atomic<NativeContext*> active{};
    detail::RuntimeLease lease; // Unloads after modules below are explicitly freed.
    AmdConfig config;
    ComPtr<ID3D12Device> device;
    ComPtr<IUnknown> deviceIdentity;
    HMODULE loader = nullptr, upscaler = nullptr;
    PfnFfxCreateContext createFn = nullptr;
    PfnFfxDestroyContext destroyFn = nullptr;
    PfnFfxQuery queryFn = nullptr;
    PfnFfxConfigure configureFn = nullptr;
    PfnFfxDispatch dispatchFn = nullptr;
    logic::Budget budget;
    Reason startup = Reason::none;
    std::string startupDetail;
    bool owns = false;
    mutable std::mutex allocationMutex;
    bool allocationRefused = false;
    struct NativeContext {
        NativeAmd* owner = nullptr;
        ffxContext context = nullptr;
        Settings settings{};
        Size render{};
        ffxCreateContextDescUpscale description{};
        ffxCreateBackendDX12Desc backend{};
        ffxCreateContextDescUpscaleVersion version{};
        ffxCreateBackendDX12AllocationCallbacksDesc allocations{};
        std::map<ID3D12Resource*, std::uint64_t> resources;
        std::map<ID3D12Heap*, std::uint64_t> heaps;
        std::unique_ptr<NativeContext> next;
    };
    std::unique_ptr<NativeContext> contexts;
    struct Scope {
        std::unique_lock<std::mutex> lock{callMutex};
        explicit Scope(NativeContext* c) { active.store(c); }
        ~Scope() { active.store(nullptr); }
    };
    static std::uint32_t flags(const Settings& s) {
        return FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE |
               (detail::amdDepthInverted(s.depth) ? FFX_UPSCALE_ENABLE_DEPTH_INVERTED : 0U);
    }
    static AmdResult result(ffxReturnCode_t code, const char* operation) {
        if (code == FFX_API_RETURN_OK) return {};
        const auto reason = code == FFX_API_RETURN_ERROR_MEMORY ? Reason::memoryRefused :
                            code == FFX_API_RETURN_NO_PROVIDER ? Reason::hardwareUnsupported : Reason::evaluationFailed;
        return {reason, std::string(operation) + ": FFX code " + std::to_string(code)};
    }
    AmdResult nativeResult(ffxReturnCode_t code, const char* operation) const {
        if (FAILED(device->GetDeviceRemovedReason())) return {Reason::deviceLost, operation};
        return result(code, operation);
    }
    static ffxReturnCode_t allocateResource(std::uint32_t, D3D12_RESOURCE_STATES state,
        const D3D12_HEAP_PROPERTIES* props, const D3D12_RESOURCE_DESC* desc,
        const FfxApiResourceDescription*, const D3D12_CLEAR_VALUE* clear, ID3D12Resource** out) {
        auto* c = active.load();
        if (!c || !props || !desc || !out) return FFX_API_RETURN_ERROR_PARAMETER;
        *out = nullptr; auto& a = *c->owner; std::lock_guard lock(a.allocationMutex);
        const auto bytes = a.device->GetResourceAllocationInfo(0, 1, desc).SizeInBytes;
        if (!bytes || bytes == std::numeric_limits<std::uint64_t>::max() || !a.budget.reserve(bytes)) { a.allocationRefused = true; return FFX_API_RETURN_ERROR_MEMORY; }
        try {
            if (FAILED(a.device->CreateCommittedResource(props, D3D12_HEAP_FLAG_NONE, desc, state, clear, IID_PPV_ARGS(out)))) {
                a.budget.release(bytes); a.allocationRefused = true; return FFX_API_RETURN_ERROR_MEMORY;
            }
            c->resources.emplace(*out, bytes); return FFX_API_RETURN_OK;
        } catch (...) {
            if (*out) { (*out)->Release(); *out = nullptr; }
            a.budget.release(bytes); a.allocationRefused = true; return FFX_API_RETURN_ERROR_MEMORY;
        }
    }
    static ffxReturnCode_t releaseResource(std::uint32_t, ID3D12Resource* resource) {
        auto* c = active.load(); if (!c) return FFX_API_RETURN_ERROR_PARAMETER;
        if (!resource) return FFX_API_RETURN_OK;
        auto& a = *c->owner; std::lock_guard lock(a.allocationMutex);
        const auto found = c->resources.find(resource);
        if (found == c->resources.end()) return FFX_API_RETURN_ERROR_PARAMETER;
        resource->Release(); a.budget.release(found->second); c->resources.erase(found); return FFX_API_RETURN_OK;
    }
    static ffxReturnCode_t allocateHeap(std::uint32_t, const D3D12_HEAP_DESC* desc, bool,
                                      ID3D12Heap** out, std::uint64_t* offset) {
        auto* c = active.load(); if (!c || !desc || !out || !offset) return FFX_API_RETURN_ERROR_PARAMETER;
        *out = nullptr; *offset = 0; auto& a = *c->owner; std::lock_guard lock(a.allocationMutex);
        if (!desc->SizeInBytes || !a.budget.reserve(desc->SizeInBytes)) { a.allocationRefused = true; return FFX_API_RETURN_ERROR_MEMORY; }
        try {
            if (FAILED(a.device->CreateHeap(desc, IID_PPV_ARGS(out)))) { a.budget.release(desc->SizeInBytes); a.allocationRefused = true; return FFX_API_RETURN_ERROR_MEMORY; }
            c->heaps.emplace(*out, desc->SizeInBytes); return FFX_API_RETURN_OK;
        } catch (...) {
            if (*out) { (*out)->Release(); *out = nullptr; }
            a.budget.release(desc->SizeInBytes); a.allocationRefused = true; return FFX_API_RETURN_ERROR_MEMORY;
        }
    }
    static ffxReturnCode_t releaseHeap(std::uint32_t, ID3D12Heap* heap, std::uint64_t offset, std::uint64_t) {
        auto* c = active.load(); if (!c || offset) return FFX_API_RETURN_ERROR_PARAMETER;
        if (!heap) return FFX_API_RETURN_OK;
        auto& a = *c->owner; std::lock_guard lock(a.allocationMutex);
        const auto found = c->heaps.find(heap); if (found == c->heaps.end()) return FFX_API_RETURN_ERROR_PARAMETER;
        heap->Release(); a.budget.release(found->second); c->heaps.erase(found); return FFX_API_RETURN_OK;
    }
    void cleanup(NativeContext& c) {
        // A failed create may leave callback allocations without a context.
        std::lock_guard lock(allocationMutex);
        for (const auto& [resource, count] : c.resources) { resource->Release(); budget.release(count); }
        for (const auto& [heap, count] : c.heaps) { heap->Release(); budget.release(count); }
        c.resources.clear(); c.heaps.clear();
    }
    static bool image(ID3D12Resource* resource, Size size, std::initializer_list<DXGI_FORMAT> formats,
                      bool output = false, bool larger = false) {
        if (!resource) return false;
        const auto d = resource->GetDesc();
        return d.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && d.DepthOrArraySize == 1 && d.MipLevels == 1 &&
               d.SampleDesc.Count == 1 && d.SampleDesc.Quality == 0 &&
               (larger ? d.Width >= size.width && d.Height >= size.height : d.Width == size.width && d.Height == size.height) &&
               std::find(formats.begin(), formats.end(), d.Format) != formats.end() &&
               (output ? bool(d.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) : !(d.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE));
    }
    bool sameDevice(ID3D12Resource* resource) const {
        if (!resource) return true;
        ComPtr<IUnknown> owner;
        return SUCCEEDED(resource->GetDevice(IID_PPV_ARGS(&owner))) && owner.Get() == deviceIdentity.Get();
    }
  public:
    explicit NativeAmd(const AmdConfig& request) : config(request), budget(request.memory) {
        if (request.device) request.device->QueryInterface(IID_PPV_ARGS(&device));
        if (!device || FAILED(device->QueryInterface(IID_PPV_ARGS(&deviceIdentity)))) {
            startup = Reason::hardwareUnsupported; startupDetail = "AmdConfig.device is null"; return;
        }
        if (!budget.valid()) { startup = Reason::memoryRefused; startupDetail = "AmdConfig.memory requires reserve and release together"; return; }
        if (amdOwner.test_and_set()) { startup = Reason::sessionMismatch; startupDetail = "AMD signed runtime already has an owner"; return; }
        owns = true;
        startup = lease.verify(config.runtime, AMD_FILES, startupDetail);
        if (startup != Reason::none) return;
        const auto folder = config.runtime.directory.lexically_normal();
        // Verified provider first: AMD loader lookup can otherwise prefer an
        // executable-directory or previously loaded provider of the same name.
        upscaler = LoadLibraryExW((folder / L"amd_fidelityfx_upscaler_dx12.dll").c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        loader = upscaler ? LoadLibraryExW((folder / L"amd_fidelityfx_loader_dx12.dll").c_str(), nullptr,
                                          LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32) : nullptr;
        if (loader) {
            createFn = std::bit_cast<PfnFfxCreateContext>(GetProcAddress(loader, "ffxCreateContext"));
            destroyFn = std::bit_cast<PfnFfxDestroyContext>(GetProcAddress(loader, "ffxDestroyContext"));
            queryFn = std::bit_cast<PfnFfxQuery>(GetProcAddress(loader, "ffxQuery"));
            configureFn = std::bit_cast<PfnFfxConfigure>(GetProcAddress(loader, "ffxConfigure"));
            dispatchFn = std::bit_cast<PfnFfxDispatch>(GetProcAddress(loader, "ffxDispatch"));
        }
        if (!createFn || !destroyFn || !queryFn || !configureFn || !dispatchFn) {
            startup = Reason::programMissing; startupDetail = "Verified AMD runtime failed to load or lacks a required export";
        }
    }
    ~NativeAmd() override {
        if (loader) FreeLibrary(loader);
        if (upscaler) FreeLibrary(upscaler);
        deviceIdentity.Reset();
        device.Reset();
        if (owns) amdOwner.clear();
    }
    Support support(Size output) override {
        if (startup != Reason::none) return unavailable(startup, startupDetail);
        if (!logic::validSize(output)) return unavailable(Reason::viewSizeUnsupported, "AMD output extent is invalid");
        Scope call(nullptr);
        std::uint64_t count = 0;
        ffxQueryDescGetVersions versions{}; versions.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        versions.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE; versions.device = device.Get(); versions.outputCount = &count;
        auto r = nativeResult(queryFn(nullptr, &versions.header), "ffxQuery versions count");
        if (!r) return unavailable(r.reason, std::move(r.detail));
        if (!count || count > 64) return unavailable(Reason::hardwareUnsupported, "AMD returned no bounded provider list");
        std::vector<std::uint64_t> ids(static_cast<std::size_t>(count)); std::vector<const char*> names(ids.size());
        versions.versionIds = ids.data(); versions.versionNames = names.data();
        r = nativeResult(queryFn(nullptr, &versions.header), "ffxQuery versions");
        if (!r) return unavailable(r.reason, std::move(r.detail));
        if (count > ids.size()) return unavailable(Reason::providerUnknown, "AMD provider count changed during query");
        bool recognized = false;
        for (std::size_t i = 0; i < count; ++i)
            recognized |= ids[i] && names[i] && detail::amdProvider(names[i]) != UpscaleActive::off;
        if (!recognized) return unavailable(Reason::providerUnknown, "AMD did not enumerate a recognized 3.1 or 4 provider");
        Support answer; answer.reason = Reason::providerSelected;
        answer.detail = "AMD chooses the provider at context creation; FSR 4 is not tried on a card that runs it";
        answer.modes[0] = {true, Reason::none, output.width, output.height, 0};
        for (unsigned mode = 1; mode < answer.modes.size(); ++mode) {
            auto& target = answer.modes[mode];
            ffxQueryDescUpscaleGetRenderResolutionFromQualityMode size{};
            size.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GETRENDERRESOLUTIONFROMQUALITYMODE;
            size.displayWidth = output.width; size.displayHeight = output.height; size.qualityMode = mode - 1;
            size.pOutRenderWidth = &target.width; size.pOutRenderHeight = &target.height;
            r = nativeResult(queryFn(nullptr, &size.header), "ffxQuery render size");
            if (!r) { target.reason = r.reason; continue; }
            if (target.width < 64 || target.height < 64 || target.width > output.width || target.height > output.height) {
                target.reason = Reason::viewSizeUnsupported; continue;
            }
            // Avoid nested Scope: this is the same synchronous query operation.
            FfxApiEffectMemoryUsage usage{};
            ffxQueryDescUpscaleGetGPUMemoryUsageV2 memory{}; memory.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GPU_MEMORY_USAGE_V2;
            memory.device = device.Get(); memory.maxRenderSize = {target.width, target.height}; memory.maxUpscaleSize = {output.width, output.height};
            memory.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE; memory.gpuMemoryUsageUpscaler = &usage;
            r = nativeResult(queryFn(nullptr, &memory.header), "ffxQuery GPU memory");
            target.estimatedBytes = usage.totalUsageInBytes;
            target.available = bool(r) && usage.totalUsageInBytes <= config.memory.limit;
            target.reason = !r ? r.reason : !target.available ? Reason::memoryBudget : Reason::none;
            answer.available |= target.available;
        }
        if (!answer.available) { answer.reason = Reason::viewSizeUnsupported; answer.detail = "No AMD mode fits the requested extent and memory budget"; }
        return answer;
    }
    AmdResult estimate(const Settings& settings, Size render, std::uint64_t& bytes) override {
        if (startup != Reason::none) return {startup, startupDetail};
        Scope call(nullptr);
        FfxApiEffectMemoryUsage usage{};
        ffxQueryDescUpscaleGetGPUMemoryUsageV2 memory{}; memory.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GPU_MEMORY_USAGE_V2;
        memory.device = device.Get(); memory.maxRenderSize = {render.width, render.height};
        memory.maxUpscaleSize = {settings.output.width, settings.output.height}; memory.flags = flags(settings); memory.gpuMemoryUsageUpscaler = &usage;
        auto r = nativeResult(queryFn(nullptr, &memory.header), "ffxQuery GPU memory before create");
        bytes = usage.totalUsageInBytes;
        if (!r) return r;
        { std::lock_guard lock(allocationMutex);
          if (bytes > config.memory.limit || budget.bytes() > config.memory.limit - bytes)
              return {Reason::memoryRefused, "AMD estimated memory including live contexts exceeds Memory.limit"}; }

        return {};
    }
    AmdResult create(const Settings& settings, Size render, std::uintptr_t& handle) override {
        handle = 0;
        auto c = std::make_unique<NativeContext>(); c->owner = this; c->settings = settings; c->render = render;
        c->description.header = {FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, &c->backend.header};
        c->description.flags = flags(settings); c->description.maxRenderSize = {render.width, render.height};
        c->description.maxUpscaleSize = {settings.output.width, settings.output.height};
        c->backend.header = {FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12, &c->version.header}; c->backend.device = device.Get();
        c->version.header = {FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION, &c->allocations.header}; c->version.version = FFX_UPSCALER_VERSION;
        c->allocations.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12_ALLOCATION_CALLBACKS;
        c->allocations.pfnFfxResourceAllocator = allocateResource; c->allocations.pfnFfxResourceDeallocator = releaseResource;
        c->allocations.pfnFfxHeapAllocator = allocateHeap; c->allocations.pfnFfxHeapDeallocator = releaseHeap;
        Scope call(c.get());
        { std::lock_guard lock(allocationMutex); budget.clearRefusal(); allocationRefused = false; }
        // CPU memory uses the API default malloc/free. GPU allocation admission
        // is separate and runs through the four DX12 callbacks above.
        auto r = nativeResult(createFn(&c->context, &c->description.header, nullptr), "ffxCreateContext");
        { std::lock_guard lock(allocationMutex);
          if (!r && r.reason != Reason::deviceLost && allocationRefused) r = {Reason::memoryRefused, "AMD GPU allocation refused during context creation"}; }
        if (!r || !c->context) {
            const auto destroyed = c->context ? destroyFn(&c->context, nullptr) : FFX_API_RETURN_OK;
            if (destroyed != FFX_API_RETURN_OK) {
                // Retain descriptors/resources for a later explicit finish.
                c->next = std::move(contexts); contexts = std::move(c);
                return nativeResult(destroyed, "ffxDestroyContext after failed create");
            }
            cleanup(*c);
            return !r ? r : AmdResult{Reason::evaluationFailed, "ffxCreateContext returned a null context"};
        }
        handle = reinterpret_cast<std::uintptr_t>(c.get());
        c->next = std::move(contexts); contexts = std::move(c); return {};
    }
    AmdResult provider(std::uintptr_t handle, AmdProvider& out) override {
        auto& c = *reinterpret_cast<NativeContext*>(handle); Scope call(&c);
        ffxQueryGetProviderVersion version{}; version.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
        auto r = nativeResult(queryFn(&c.context, &version.header), "ffxQuery provider version");
        if (!r) return r;
        if (!version.versionId || !version.versionName) return {Reason::providerUnknown, "AMD context returned no provider identity"};
        out.id = version.versionId; out.name = version.versionName; return {};
    }
    AmdResult requirements(std::uintptr_t handle, std::uint64_t& out) override {
        auto& c = *reinterpret_cast<NativeContext*>(handle); Scope call(&c);
        ffxQueryDescUpscaleGetResourceRequirements query{};
        query.header.type = FFX_API_QUERY_DESC_TYPE_UPSCALE_GET_RESOURCE_REQUIREMENTS;
        auto r = nativeResult(queryFn(&c.context, &query.header), "ffxQuery resource requirements");
        out = query.required_resources;
        if (!r) return r;
        if ((query.required_resources | query.optional_resources) & ~AMD_RESOURCES)
            return {Reason::providerUnknown, "AMD provider requests an unknown resource kind"};
        return {};
    }
    AmdResult dispatch(std::uintptr_t handle, ID3D12GraphicsCommandList& list, const Frame& frame, bool reset) override {
        auto& c = *reinterpret_cast<NativeContext*>(handle); const auto& i = frame.images;
        if (!image(i.color, frame.render, {DXGI_FORMAT_R16G16B16A16_FLOAT}) ||
            !image(i.motion, frame.render, {DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT}, false, true) ||
            !image(i.depth, frame.render, {DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_D32_FLOAT}, false, true) ||
            !image(i.exposure, {1, 1}, {DXGI_FORMAT_R32_FLOAT}) ||
            !image(i.output, c.settings.output, {DXGI_FORMAT_R16G16B16A16_FLOAT}, true) ||
            (i.reactive && !image(i.reactive, frame.render, {DXGI_FORMAT_R8_UNORM}, false, true)) ||
            (i.composition && !image(i.composition, frame.render, {DXGI_FORMAT_R8_UNORM}, false, true)))
            return {Reason::combinationUnsupported, "AMD image format, sample count or render rectangle is invalid; masks require separate R8 planes"};
        for (auto* resource : {i.color, i.depth, i.motion, i.exposure, i.output, i.reactive, i.composition})
            if (!sameDevice(resource)) return {Reason::sessionMismatch, "AMD input belongs to a different device"};
        ComPtr<IUnknown> commandDevice;
        if (FAILED(list.GetDevice(IID_PPV_ARGS(&commandDevice))) || commandDevice.Get() != deviceIdentity.Get())
            return {Reason::sessionMismatch, "AMD command list belongs to a different device"};
        Scope call(&c);
        ffxDispatchDescUpscale desc{}; desc.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE; desc.commandList = &list;
        desc.color = ffxApiGetResourceDX12(i.color); desc.depth = ffxApiGetResourceDX12(i.depth);
        // Actual depth resources need the float shader view. A caller's R32F
        // data texture retains the API helper's read-only usage.
        const auto depthFormat = i.depth->GetDesc().Format;
        if (depthFormat == DXGI_FORMAT_D32_FLOAT || depthFormat == DXGI_FORMAT_R32_TYPELESS) {
            desc.depth.description.format = FFX_API_SURFACE_FORMAT_R32_FLOAT;
            desc.depth.description.usage |= FFX_API_RESOURCE_USAGE_DEPTHTARGET;
        }
        desc.motionVectors = ffxApiGetResourceDX12(i.motion); desc.exposure = ffxApiGetResourceDX12(i.exposure);
        desc.reactive = ffxApiGetResourceDX12(i.reactive); desc.transparencyAndComposition = ffxApiGetResourceDX12(i.composition);
        desc.output = ffxApiGetResourceDX12(i.output, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        const auto coordinates = detail::amdCoordinates(frame.render, frame.jitter, c.settings.depth);
        desc.jitterOffset = {coordinates.jitterOffset[0], coordinates.jitterOffset[1]};
        desc.motionVectorScale = {coordinates.motionScale[0], coordinates.motionScale[1]};
        desc.renderSize = {frame.render.width, frame.render.height}; desc.upscaleSize = {c.settings.output.width, c.settings.output.height};
        desc.frameTimeDelta = frame.milliseconds; desc.preExposure = frame.preExposure; desc.reset = reset || frame.reset;
        desc.cameraNear = frame.nearClip; desc.cameraFar = frame.farClip; desc.cameraFovAngleVertical = frame.verticalFov;
        desc.viewSpaceToMetersFactor = frame.viewSpaceToMeters; // Sharpening/auto-exposure stay off.
        { std::lock_guard lock(allocationMutex); budget.clearRefusal(); allocationRefused = false; }
        auto outcome = nativeResult(dispatchFn(&c.context, &desc.header), "ffxDispatch");
        { std::lock_guard lock(allocationMutex);
          if (!outcome && outcome.reason != Reason::deviceLost && allocationRefused)
              return {Reason::memoryRefused, "AMD GPU allocation refused during dispatch"}; }
        if (!outcome && outcome.reason != Reason::memoryRefused && outcome.reason != Reason::deviceLost)
            outcome.reason = Reason::evaluationFailed;
        return outcome;
    }
    AmdResult destroy(std::uintptr_t handle) override {
        auto* link = &contexts;
        while (*link && reinterpret_cast<std::uintptr_t>(link->get()) != handle) link = &(*link)->next;
        if (!*link) return {Reason::historyUnavailable, "AMD destroy received an unknown context"};
        auto& c = **link; Scope call(&c);
        const auto code = c.context ? destroyFn(&c.context, nullptr) : FFX_API_RETURN_OK;
        if (code != FFX_API_RETURN_OK) return result(code, "ffxDestroyContext");
        cleanup(c); auto retired = std::move(*link); *link = std::move(retired->next); return {};
    }
    AmdResult finish() override {
        while (contexts) {
            auto outcome = destroy(reinterpret_cast<std::uintptr_t>(contexts.get()));
            if (!outcome) return outcome;
        }
        return {};
    }
    std::uint64_t bytes() const override { std::lock_guard lock(allocationMutex); return budget.bytes(); }
};
}
#endif

Amd::Amd(const AmdConfig& config) {
#if defined(_WIN32) && defined(RAYSYNAPSE_ENABLE_FSR_SIGNED)
    impl = std::make_unique<Impl>(std::make_unique<NativeAmd>(config));
#else
    (void)config; impl = std::make_unique<Impl>();
#endif
}
Amd::Amd(std::unique_ptr<AmdCalls> calls) : impl(std::make_unique<Impl>(std::move(calls))) {}
Amd::~Amd() = default;
bool Amd::compiled() {
#if defined(_WIN32) && defined(RAYSYNAPSE_ENABLE_FSR_SIGNED)
    return true;
#else
    return false;
#endif
}
Support Amd::query(Size output) {
    if (!impl->calls || impl->disabled) return unavailable(impl->reason, impl->diagnostic);
    if (!logic::validSize(output)) { impl->fail(Reason::viewSizeUnsupported, "AMD output extent is invalid"); return unavailable(impl->reason, impl->diagnostic); }
    auto support = impl->calls->support(output);
    impl->reason = support.reason; impl->diagnostic = support.detail; return support;
}
Selection Amd::selected(View view) const {
    const auto found = impl->views.find(view);
    if (found == impl->views.end()) return {};
    const auto& c = found->second;
    return {detail::amdProvider(c.provider.name), c.provider.name, c.state.settings, c.state.render};
}
bool Amd::prepare(View view, const Settings& settings) {
    if (!impl->calls || impl->disabled) return false;
    if (!view || !logic::validSettings(settings)) return impl->fail(Reason::viewSizeUnsupported, "AMD view/settings are invalid");
    const auto old = impl->views.find(view);
    if (old != impl->views.end() && old->second.state.pending)
        return impl->fail(Reason::historyUnavailable, "AMD view has an encoded list awaiting submitted/discarded");
    if (old != impl->views.end() && old->second.state.settings == settings) return impl->result({});
    const auto support = query(settings.output);
    const auto& mode = support.modes[static_cast<std::size_t>(settings.mode)];
    if (!support.available || !mode.available) return impl->fail(!support.available ? support.reason : mode.reason, support.detail);
    Impl::Context candidate; candidate.state.prepared(view, settings, {mode.width, mode.height});
    std::uint64_t estimate = 0;
    if (!impl->result(impl->calls->estimate(settings, candidate.state.render, estimate))) return false;
    if (!impl->result(impl->calls->create(settings, candidate.state.render, candidate.handle))) return false;
    if (!candidate.handle) return impl->fail(Reason::evaluationFailed, "AMD create returned no context");
    auto failCandidate = [&](AmdResult result) {
        auto retired = impl->calls->destroy(candidate.handle);
        if (!retired) { impl->disabled = true; return impl->result(std::move(retired)); }
        return impl->result(std::move(result));
    };
    auto result = impl->calls->provider(candidate.handle, candidate.provider);
    if (!result) return failCandidate(std::move(result));
    if (!candidate.provider.id || detail::amdProvider(candidate.provider.name) == UpscaleActive::off)
        return failCandidate({Reason::providerUnknown, "Unrecognized AMD provider: " + candidate.provider.name});
    result = impl->calls->requirements(candidate.handle, candidate.required);
    if (!result) return failCandidate(std::move(result));
    if (candidate.required & ~AMD_RESOURCES) return failCandidate({Reason::providerUnknown, "Unknown AMD required resource kind"});
    // Allocate map bookkeeping before retiring the completed old context.
    if (old == impl->views.end()) {
        try { impl->views.emplace(view, std::move(candidate)); }
        catch (...) { return failCandidate({Reason::memoryRefused, "AMD view bookkeeping allocation refused"}); }
    } else {
        auto retired = impl->calls->destroy(old->second.handle);
        if (!retired) { impl->disabled = true; return failCandidate(std::move(retired)); }
        old->second = std::move(candidate);
    }
    return impl->result({});
}
bool Amd::encode(View view, ID3D12GraphicsCommandList& list, const Frame& frame) {
    if (!impl->calls || impl->disabled) return false;
    const auto found = impl->views.find(view);
    if (found == impl->views.end()) return impl->fail(Reason::historyUnavailable, "AMD view has not been prepared");
    auto& context = found->second; auto& state = context.state;
    if (!state.accepts(frame.presentedFrame) || !logic::validFrame(frame, state.render, state.settings.output))
        return impl->fail(Reason::combinationUnsupported, "AMD frame/serial does not match the prepared view");
    if (((context.required & (1ULL << 4)) && !frame.images.reactive) || ((context.required & (1ULL << 5)) && !frame.images.composition))
        return impl->fail(Reason::combinationUnsupported, "AMD selected provider requires a missing mask plane");
    const bool reset = state.reset || frame.reset || (state.hasFrame && frame.presentedFrame - state.lastFrame != 1);
    auto result = impl->calls->dispatch(context.handle, list, frame, reset);
    if (!result) {
        // Validation refuses before recording. Native evaluation/memory/device
        // failures disable this device generation without destroying live GPU objects.
        if (result.reason == Reason::evaluationFailed || result.reason == Reason::memoryRefused || result.reason == Reason::deviceLost)
            impl->disabled = true;
        state.reset = true;
        return impl->result(std::move(result));
    }
    state.encoded(frame.presentedFrame); state.reset = reset; return impl->result({});
}
void Amd::submitted(View view) {
    if (!impl->calls) return;
    const auto found = impl->views.find(view);
    if ((found == impl->views.end() || !found->second.state.submitted()) && !impl->disabled) impl->fail(Reason::historyUnavailable, "AMD submitted without a successful encode");
}
void Amd::discarded(View view) {
    if (!impl->calls) return;
    const auto found = impl->views.find(view);
    if ((found == impl->views.end() || !found->second.state.discarded()) && !impl->disabled) impl->fail(Reason::historyUnavailable, "AMD discarded without a successful encode");
}
void Amd::reset(View view) { if (auto found = impl->views.find(view); found != impl->views.end()) found->second.state.reset = true; }
void Amd::release(View view) {
    const auto found = impl->views.find(view); if (found == impl->views.end()) return;
    if (found->second.state.pending) { if (!impl->disabled) impl->fail(Reason::historyUnavailable, "AMD release awaits submitted/discarded"); return; }
    auto outcome = impl->calls->destroy(found->second.handle);
    if (!outcome) { if (!impl->disabled) impl->result(std::move(outcome)); impl->disabled = true; return; }
    impl->views.erase(found);
}
std::uint64_t Amd::bytes() const { return impl->calls ? impl->calls->bytes() : 0; }
Reason Amd::reason() const { return impl->reason; }
std::string_view Amd::detail() const { return impl->diagnostic; }
void Amd::shutdown() { impl->stop(); }
std::unique_ptr<Adapter> detail::makeAmdTestAdapter(std::unique_ptr<AmdCalls> calls) {
    return std::unique_ptr<Adapter>(new Amd(std::move(calls)));
}
} // namespace raysynapse::gpu::d3d12::upscale::vendor
