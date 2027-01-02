#include "contract.hpp"
#include "dlss-policy.hpp"

#ifdef RAYSYNAPSE_ENABLE_STREAMLINE
#include <sl.h>
#include <sl_dlss_d.h>
#include <wintrust.h>
#include <softpub.h>
#include <atomic>
#include <bit>
#include <algorithm>
#include <mutex>

namespace raysynapse::gpu::d3d12::upscale {
namespace {
constexpr auto OK = sl::Result::eOk;
constexpr std::array FEATURES{sl::kFeatureDLSS, sl::kFeatureDLSS_RR};
std::atomic_flag owner{};

// Keep the user-supplied runtime outside the application. Require a trusted local
// NVIDIA signature on every DLL in the dedicated directory and never query the network.
bool signedByNvidia(const std::filesystem::path& path) {
    WINTRUST_FILE_INFO file{};
    file.cbStruct = sizeof(file);
    file.pcwszFilePath = path.c_str();
    WINTRUST_DATA data{};
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &file;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
    GUID policy = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    bool valid = false;
    if (WinVerifyTrust(nullptr, &policy, &data) == ERROR_SUCCESS) {
        auto* state = WTHelperProvDataFromStateData(data.hWVTStateData);
        auto* signer = state ? WTHelperGetProvSignerFromChain(state, 0, FALSE, 0) : nullptr;
        auto* cert = signer ? WTHelperGetProvCertFromChain(signer, 0) : nullptr;
        wchar_t subject[256]{};
        if (cert && cert->pCert &&
            CertGetNameStringW(cert->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, subject, 256) > 1)
            valid = _wcsicmp(subject, L"NVIDIA Corporation") == 0;
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr, &policy, &data);
    return valid;
}

bool trustedRuntime(const std::filesystem::path& path, bool rr) {
    if (path.native().find(L'\0') != std::wstring::npos || !path.is_absolute() ||
        path.native().starts_with(L"\\\\") || GetDriveTypeW(path.root_path().c_str()) != DRIVE_FIXED)
        return false;
    std::error_code ec;
    for (const auto* name : {L"sl.interposer.dll", L"sl.common.dll", L"sl.dlss.dll", L"nvngx_dlss.dll"})
        if (!std::filesystem::is_regular_file(path / name, ec))
            return false;
    if (rr && (!std::filesystem::is_regular_file(path / L"sl.dlss_d.dll", ec) ||
               !std::filesystem::is_regular_file(path / L"nvngx_dlssd.dll", ec)))
        return false;
    std::filesystem::directory_iterator files(path, ec);
    for (; !ec && files != std::filesystem::directory_iterator{}; files.increment(ec)) {
        const auto& file = files->path();
        if (_wcsicmp(file.extension().c_str(), L".dll") == 0 && !signedByNvidia(file))
            return false;
    }
    return !ec;
}

bool makeOptions(sl::DLSSOptions& options, UINT width, UINT height, Quality quality, bool normalized) {
    if (!detail::validExtent(width, height)) return false;
    switch (quality) {
    case Quality::quality: options.mode = sl::DLSSMode::eMaxQuality; break;
    case Quality::balanced: options.mode = sl::DLSSMode::eBalanced; break;
    case Quality::performance: options.mode = sl::DLSSMode::eMaxPerformance; break;
    case Quality::ultraPerformance: options.mode = sl::DLSSMode::eUltraPerformance; break;
    case Quality::dlaa: options.mode = sl::DLSSMode::eDLAA; break;
    default: return false;
    }
    options.outputWidth = width;
    options.outputHeight = height;
    options.colorBuffersHDR = sl::eTrue;
    options.useAutoExposure = normalized ? sl::eFalse : sl::eTrue;
    // Let the DLSS runtime choose the preset for each mode.
    return true;
}

sl::float4x4 rows(glm::mat4 m) {
    // GLM applies columns on the left of column vectors. Streamline's clip-space
    // transformation contract applies row vectors on the left of each matrix.
    sl::float4x4 result;
    for (int i = 0; i < 4; ++i)
        result[i] = {m[i].x, m[i].y, m[i].z, m[i].w};
    return result;
}

sl::Constants camera(const Camera& frame, const detail::Matrices& m, bool initial, sl::DLSSDOptions* rr) {
    if (rr) {
        rr->worldToCameraView = rows(m.view);
        rr->cameraViewToWorld = rows(m.inverseView);
    }
    sl::Constants c{};
    c.cameraViewToClip = rows(m.projection);
    c.clipToCameraView = rows(m.inverseProjection);
    c.clipToLensClip = rows(glm::mat4(1.f));
    c.clipToPrevClip = rows(m.relative);
    c.prevClipToClip = rows(m.inverseRelative);
    c.cameraPos = {frame.eye.x, frame.eye.y, frame.eye.z};
    c.cameraRight = {m.right.x, m.right.y, m.right.z};
    c.cameraUp = {m.up.x, m.up.y, m.up.z};
    c.cameraFwd = {m.forward.x, m.forward.y, m.forward.z};
    c.cameraNear = frame.nearClip;
    c.cameraFar = frame.farClip;
    c.cameraFOV = 2.f * std::atan(1.f / m.projection[1][1]);
    c.cameraAspectRatio = m.projection[1][1] / m.projection[0][0];
    c.cameraPinholeOffset = {0, 0};
    c.jitterOffset = {m.sampleOffset.x, m.sampleOffset.y};
    c.mvecScale = {-1.f, -1.f};
    c.motionVectorsJittered = sl::eTrue;
    c.motionVectors3D = sl::eFalse;
    c.cameraMotionIncluded = sl::eTrue;
    c.depthInverted = sl::eFalse;
    c.reset = (initial || frame.reset) ? sl::eTrue : sl::eFalse;
    return c;
}

bool validImages(const Images& images, const sl::Extent& input, const sl::Extent& output, bool rr) {
    auto valid = [&](ID3D12Resource* resource, DXGI_FORMAT format) {
        return resource && resource != &images.output &&
               detail::validImage(resource->GetDesc(), input.width, input.height, format);
    };
    if (!valid(&images.color, HDR_FORMAT) || !valid(&images.velocity, VELOCITY_FORMAT) ||
        !valid(&images.depth, DXGI_FORMAT_R32_TYPELESS) ||
        !detail::validImage(images.output.GetDesc(), output.width, output.height, HDR_FORMAT, true))
        return false;
    const auto& g = images.guides;
    return !rr || (valid(g.diffuse, GUIDE_FORMATS[0]) && valid(g.specular, GUIDE_FORMATS[1]) &&
                   valid(g.normalRoughness, GUIDE_FORMATS[2]) && valid(g.hitDistance, GUIDE_FORMATS[3]) &&
                   valid(g.beforeTransparency, HDR_FORMAT));
}
const char* normalizedError(const NormalizedImages& input, const sl::Extent& render, const sl::Extent& output) {
    const auto& images = input.images;
    if (!detail::validExposure(input.preExposure, input.exposureScale))
        return "DLSS NormalizedImages.preExposure and exposureScale must be finite and positive";
    if (input.pixelSampleJitter && (!std::isfinite((*input.pixelSampleJitter)[0]) ||
                                    !std::isfinite((*input.pixelSampleJitter)[1])))
        return "DLSS NormalizedImages.pixelSampleJitter must be finite";
    if (&images.output == &images.color || &images.output == &images.depth ||
        &images.output == &images.velocity || &images.output == &input.exposure ||
        &images.output == input.biasHint)
        return "DLSS Images.output must not alias an input resource";
    if (!detail::validImage(images.color.GetDesc(), render.width, render.height, HDR_FORMAT))
        return "DLSS Images.color must be render-sized one-sample RGBA16F";
    if (!detail::validImage(images.output.GetDesc(), output.width, output.height, HDR_FORMAT, true))
        return "DLSS Images.output must be output-sized one-sample RGBA16F with UAV access";
    const auto depth = images.depth.GetDesc();
    if ((depth.Format != DXGI_FORMAT_R32_TYPELESS && depth.Format != DXGI_FORMAT_D32_FLOAT &&
         depth.Format != DXGI_FORMAT_R32_FLOAT) ||
        !detail::validRectangle(depth, input.depthX, input.depthY, render.width, render.height, depth.Format))
        return "DLSS Images.depth requires a bounded render rectangle in a readable one-sample D32/R32 image";
    const auto motion = images.velocity.GetDesc();
    if ((motion.Format != DXGI_FORMAT_R16G16_FLOAT && motion.Format != DXGI_FORMAT_R16G16B16A16_FLOAT) ||
        !detail::validRectangle(motion, 0, 0, render.width, render.height, motion.Format))
        return "DLSS Images.velocity requires a render rectangle in readable one-sample RG16F/RGBA16F";
    if (!detail::validImage(input.exposure.GetDesc(), 1, 1, DXGI_FORMAT_R32_FLOAT))
        return "DLSS NormalizedImages.exposure must be a readable 1x1 R32F image containing 1";
    if (input.biasHint &&
        !detail::validRectangle(input.biasHint->GetDesc(), 0, 0, render.width, render.height, DXGI_FORMAT_R8_UNORM))
        return "DLSS NormalizedImages.biasHint requires a render rectangle in readable one-sample R8_UNORM";
    return nullptr;
}
} // namespace

struct Session::Api {
    ComPtr<ID3D12Device> device;
    ComPtr<IUnknown> deviceIdentity;
    ComPtr<IDXGISwapChain3> presentation;
    HMODULE library{};
    PFun_slInit* init{};
    PFun_slShutdown* stop{};
    PFun_slSetD3DDevice* setDevice{};
    PFun_slIsFeatureSupported* supports{};
    PFun_slUpgradeInterface* upgrade{};
    PFun_slGetFeatureFunction* feature{};
    PFun_slDLSSGetOptimalSettings* query{};
    PFun_slDLSSSetOptions* configure{};
    PFun_slDLSSGetState* getState{};
    PFun_slGetFeatureRequirements* requirements{};
    PFun_slDLSSDGetOptimalSettings* queryRr{};
    PFun_slDLSSDSetOptions* configureRr{};
    PFun_slDLSSDGetState* getStateRr{};
    sl::DLSSDOptions rrOptions{};
    sl::Feature selected = sl::kFeatureDLSS;
    PFun_slGetNewFrameToken* next{};
    PFun_slSetConstants* constants{};
    PFun_slSetTagForFrame* tag{};
    PFun_slEvaluateFeature* evaluate{};
    PFun_slFreeResources* release{};
    sl::ViewportHandle viewport{0U};
    sl::Extent input{}, output{};
    bool initialized{}, evaluated{}, attached{}, bound{}, first = true;
    uint32_t index{};
    uint32_t maxViews = 4;
    int32_t native = 0;
    const char* frameError = nullptr;
    bool shutDown = false, failed = false, disabled = false;
    Status failure = Status::evaluationFailed;
    bool checkDevice() {
        if (failure == Status::deviceLost) return false;
        if (device) {
            const auto removed = device->GetDeviceRemovedReason();
            if (FAILED(removed)) {
                native = static_cast<int32_t>(removed);
                failed = true;
                failure = Status::deviceLost;
                return false;
            }
        }
        return true;
    }
    void fail(Status reason) {
        failed = true;
        if (checkDevice()) failure = reason;
    }
    uint64_t legacyEstimate = 0;
    bool shutdownResult = true, shutdownAttempted = false;
    std::atomic_bool quarantined = false;
    int32_t shutdownError = 0;
    vendor::logic::Tokens tokens;
    sl::FrameToken* sharedToken = nullptr;
    uint64_t tokenCount = 0, completedFence = 0;
    struct ViewData {
        vendor::logic::ViewState state;
        sl::ViewportHandle viewport{0U};
        sl::DLSSOptions options{};
        sl::Extent input{}, output{};
        uint64_t estimate = 0, fence = 0;
        bool evaluated = false;
    };
    std::array<ViewData, 4> views{};
    vendor::logic::Budget budget;
    std::mutex memoryMutex;
    static inline Api* allocationOwner = nullptr;
    // Private bytes travel with the allocation; callbacks need no growing map.
    static constexpr GUID memoryId{0x523ac70b, 0x61d4, 0x4bf7, {0xaa, 0x86, 0xad, 0x25, 0x87, 0x69, 0xfa, 0x10}};

    static sl::Resource allocate(const sl::ResourceAllocationDesc* description, void* nativeDevice) {
        sl::Resource result{};
        auto* self = allocationOwner;
        if (!self || self->quarantined || !description || !description->desc || !nativeDevice ||
            (description->type != sl::ResourceType::eTex2d && description->type != sl::ResourceType::eBuffer))
            return result;
        const auto* desc = static_cast<const D3D12_RESOURCE_DESC*>(description->desc);
        auto* d3dDevice = static_cast<ID3D12Device*>(nativeDevice);
        const auto bytes = d3dDevice->GetResourceAllocationInfo(0, 1, desc).SizeInBytes;
        std::lock_guard lock(self->memoryMutex);
        if (!bytes || bytes == UINT64_MAX || !self->budget.reserve(bytes)) return result;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask = heap.VisibleNodeMask = 1;
        if (description->heap) heap = *static_cast<const D3D12_HEAP_PROPERTIES*>(description->heap);
        ID3D12Resource* resource = nullptr;
        const auto hr = d3dDevice->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, desc,
            static_cast<D3D12_RESOURCE_STATES>(description->state), nullptr, IID_PPV_ARGS(&resource));
        if (FAILED(hr) || !resource) {
            (void)self->budget.release(bytes);
            self->native = static_cast<int32_t>(hr);
            return result;
        }
        if (FAILED(resource->SetPrivateData(memoryId, sizeof(bytes), &bytes))) {
            resource->Release();
            (void)self->budget.release(bytes);
            return result;
        }
        return sl::Resource(description->type, resource, description->state);
    }
    static void deallocate(sl::Resource* resource, void*) {
        if (!resource || !resource->native) return;
        auto* value = static_cast<ID3D12Resource*>(resource->native);
        uint64_t bytes = 0;
        UINT size = sizeof(bytes);
        const bool tracked = SUCCEEDED(value->GetPrivateData(memoryId, &size, &bytes)) && size == sizeof(bytes);
        value->Release();
        resource->native = nullptr;
        if (allocationOwner && !allocationOwner->quarantined && tracked) {
            std::lock_guard lock(allocationOwner->memoryMutex);
            (void)allocationOwner->budget.release(bytes);
        }
    }
    bool okay(sl::Result result) {
        if (failure != Status::deviceLost) native = static_cast<int32_t>(result);
        if (result != OK) (void)checkDevice();
        return result == OK;
    }
    ViewData* find(View key) {
        if (key) for (auto& view : views) if (view.state.key == key) return &view;
        return nullptr;
    }
    uint64_t estimates() const {
        uint64_t total = 0;
        for (const auto& view : views) {
            if (view.estimate > UINT64_MAX - total) return UINT64_MAX;
            total += view.estimate;
        }
        return total;
    }
    void recordShutdown(sl::Result result) {
        if (!okay(result)) { shutdownResult = false; shutdownError = native; }
    }
    void releaseViews() {
        if (evaluated) { recordShutdown(release(selected, viewport)); evaluated = false; }
        for (auto& view : views) {
            if (view.evaluated) recordShutdown(release(sl::kFeatureDLSS, view.viewport));
            view = {};
        }
        legacyEstimate = 0;
    }
    void clearMemoryRefusal() { std::lock_guard lock(memoryMutex); budget.clearRefusal(); }
    bool memoryRefused() { std::lock_guard lock(memoryMutex); return budget.refused(); }
    void releaseDevice() { presentation.Reset(); deviceIdentity.Reset(); device.Reset(); }
    bool shutdownRuntime() {
        if (shutdownAttempted || !initialized) return shutdownResult;
        shutdownAttempted = true;
        struct Calls {
            Api& api;
            bool releaseViews() { api.releaseViews(); return api.shutdownResult; }
            bool stop() {
                const auto result = api.stop();
                api.recordShutdown(result);
                if (result != OK) { api.quarantined = true; return false; }
                api.initialized = false;
                return true;
            }
            void releaseDevice() { api.releaseDevice(); }
        } calls{*this};
        shutdownResult = vendor::dlssPolicy::shutdown(calls);
        shutDown = true;
        // A failed slShutdown leaves callbacks and interposer code reachable.
        // Session quarantines this Api until process exit instead of unloading.
        // Quarantine refuses future allocations and stops calling host callbacks.
        if (!initialized) allocationOwner = nullptr;
        if (!shutdownResult) native = shutdownError;
        return shutdownResult;
    }

    bool ownsRuntime{};
    Config config;
    const wchar_t* plugin{};

    ~Api() {
        (void)shutdownRuntime();
        if (library) FreeLibrary(library);
        if (ownsRuntime) owner.clear();
    }

    template <typename T> bool load(T*& fn, const char* symbol) const {
        fn = std::bit_cast<T*>(GetProcAddress(library, symbol));
        return fn != nullptr;
    }

    bool rr() const { return selected == sl::kFeatureDLSS_RR; }

    template <typename T> bool resolve(T*& fn, const char* name, sl::Feature id = sl::kFeatureDLSS) const {
        void* address{};
        if (feature(id, name, address) != OK || !address)
            return false;
        fn = std::bit_cast<T*>(address);
        return true;
    }

    Status start(const Config& request) {
        if (!detail::validIdentity(request))
            return Status::invalidIdentity;
        config = request; // Keep strings stable until shutdown, including during failure cleanup.
        budget = vendor::logic::Budget({config.memory.user, config.memory.reserve,
                                       config.memory.release, config.memoryLimit});
        if (!budget.valid()) return Status::memoryRefused;
        const auto& path = config.runtime;
        if (config.mode == Mode::rayReconstruction)
            selected = sl::kFeatureDLSS_RR;
        if (!trustedRuntime(path, rr()))
            return Status::invalidRuntime;
        if (owner.test_and_set())
            return Status::busy;
        ownsRuntime = true;
        sl::Preferences preferences{};
        if (config.applicationId)
            preferences.applicationId = *config.applicationId;
        else {
            preferences.engine = sl::EngineType::eCustom;
            preferences.engineVersion = config.engineVersion.c_str();
            preferences.projectId = config.projectId.c_str();
        }
        library = LoadLibraryExW((path / L"sl.interposer.dll").c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library || !load(init, "slInit") || !load(stop, "slShutdown") ||
            !load(setDevice, "slSetD3DDevice") || !load(supports, "slIsFeatureSupported") ||
            !load(feature, "slGetFeatureFunction") || !load(upgrade, "slUpgradeInterface") ||
            !load(next, "slGetNewFrameToken") || !load(constants, "slSetConstants") ||
            !load(tag, "slSetTagForFrame") || !load(evaluate, "slEvaluateFeature") ||
            !load(release, "slFreeResources") || !load(requirements, "slGetFeatureRequirements"))
            return Status::initializationFailed;
        allocationOwner = this;
        preferences.allocateCallback = allocate;
        preferences.releaseCallback = deallocate;
        preferences.renderAPI = sl::RenderAPI::eD3D12;
        preferences.featuresToLoad = FEATURES.data();
        preferences.numFeaturesToLoad = rr() ? 2 : 1;
        plugin = path.c_str();
        preferences.pathsToPlugins = &plugin;
        preferences.numPathsToPlugins = 1;
        preferences.logLevel = sl::LogLevel::eOff;
        // Replace the defaults. Neither OTA checks nor downloaded plugins are enabled.
        using Flags = sl::PreferenceFlags;
        preferences.flags =
            Flags::eDisableCLStateTracking | Flags::eUseManualHooking | Flags::eUseFrameBasedResourceTagging;
        initialized = okay(init(preferences, sl::kSDKVersion));
        if (!initialized) allocationOwner = nullptr;
        return initialized ? Status::initialized : Status::initializationFailed;
    }
};

Session::Session(const Config& request) {
    if (request.mode == Mode::disabled)
        return;
    api = std::make_unique<Api>();
    state = api->start(request);
    if (state != Status::initialized)
        api.reset();
}

bool Session::compiled() {
    return true;
}

bool Session::bind(ID3D12Device& device) {
    if (state != Status::initialized)
        return false;
    state = Status::deviceUnsupported;
    api->device = &device;
    if (FAILED(device.QueryInterface(IID_PPV_ARGS(&api->deviceIdentity)))) return false;
    auto luid = device.GetAdapterLuid();
    sl::AdapterInfo adapter{};
    adapter.deviceLUID = reinterpret_cast<uint8_t*>(&luid);
    adapter.deviceLUIDSizeInBytes = sizeof(luid);
    if (!api->okay(api->setDevice(&device)))
        return false;
    const auto dlssSupport = api->supports(sl::kFeatureDLSS, adapter);
    if (!api->okay(dlssSupport)) {
        if (dlssSupport == sl::Result::eErrorDriverOutOfDate) state = Status::driverUnsupported;
        return false;
    }
    if (!api->resolve(api->query, "slDLSSGetOptimalSettings") ||
        !api->resolve(api->configure, "slDLSSSetOptions") ||
        !api->resolve(api->getState, "slDLSSGetState"))
        return false;
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 caps{};
    if (api->rr()) {
        if (FAILED(device.CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &caps, sizeof(caps))) ||
            caps.RaytracingTier < D3D12_RAYTRACING_TIER_1_1)
            return false;
        const auto rrSupport = api->supports(api->selected, adapter);
        if (!api->okay(rrSupport)) {
            if (rrSupport == sl::Result::eErrorDriverOutOfDate) state = Status::driverUnsupported;
            return false;
        }
        if (!api->resolve(api->queryRr, "slDLSSDGetOptimalSettings", api->selected) ||
            !api->resolve(api->configureRr, "slDLSSDSetOptions", api->selected) ||
            !api->resolve(api->getStateRr, "slDLSSDGetState", api->selected))
            return false;
    }
    sl::FeatureRequirements requirements{};
    if (!api->okay(api->requirements(api->selected, requirements)) || !requirements.maxNumViewports)
        return false;
    api->maxViews = std::min(4U, requirements.maxNumViewports);
    api->bound = true;
    state = Status::deviceReady;
    return true;
}

bool Session::attach(ComPtr<IDXGISwapChain3>& swap) {
    if (state != Status::deviceReady || !swap)
        return false;
    // The proxy owns the existing reference. Streamline observes Present exactly once,
    // including across resize, and can retire its per-frame allocations.
    void* presentation = swap.Detach();
    const bool upgraded = api->okay(api->upgrade(&presentation));
    swap.Attach(static_cast<IDXGISwapChain3*>(presentation));
    state = upgraded && swap ? Status::attached : Status::proxyFailed;
    api->attached = state == Status::attached;
    if (api->attached) api->presentation = swap;
    return state == Status::attached;
}

bool Session::configure(UINT width, UINT height, Quality quality) {
    if (!api || !api->attached || api->shutDown || api->failed || api->disabled) return false;
    if (std::any_of(api->views.begin(), api->views.end(), [](const auto& v) { return v.state.key != 0; })) {
        state = Status::busy;
        return false;
    }
    sl::DLSSOptions options{};
    if (!makeOptions(options, width, height, quality, false)) {
        state = Status::configurationFailed;
        return false;
    }
    sl::Extent input{};
    auto rr = api->rrOptions;
    if (api->rr()) {
        rr.mode = options.mode;
        rr.outputWidth = width;
        rr.outputHeight = height;
        rr.colorBuffersHDR = sl::eTrue;
        rr.normalRoughnessMode = sl::DLSSDNormalRoughnessMode::ePacked;
        rr.qualityPreset = sl::DLSSDPreset::ePresetF;
        sl::DLSSDOptimalSettings sizes{};
        if (!api->okay(api->queryRr(rr, sizes))) { state = Status::configurationFailed; return false; }
        input = {0, 0, sizes.optimalRenderWidth, sizes.optimalRenderHeight};
    } else {
        sl::DLSSOptimalSettings sizes{};
        if (!api->okay(api->query(options, sizes))) { state = Status::configurationFailed; return false; }
        input = {0, 0, sizes.optimalRenderWidth, sizes.optimalRenderHeight};
    }
    if (!input.width || !input.height || input.width > width || input.height > height) {
        state = Status::configurationFailed;
        return false;
    }
    // Validation precedes retirement. configure() requires an idle GPU; a bad size or mode never destroys the last usable
    // settings.
    if (api->evaluated) {
        if (!api->okay(api->release(api->selected, api->viewport))) {
            state = Status::evaluationFailed;
            api->fail(state);
            return false;
        }
        api->evaluated = false;
    }
    if (!api->okay(api->configure(api->viewport, options))) { state = Status::configurationFailed; return false; }
    sl::DLSSState srMemory{};
    if (api->rr()) {
        // RR options require the frame's camera matrices. Preserve its legacy
        // order; the RR estimate is queried after the first valid evaluation.
        api->legacyEstimate = 0;
    } else {
        if (!api->okay(api->getState(api->viewport, srMemory))) { state = Status::configurationFailed; return false; }
        api->legacyEstimate = srMemory.estimatedVRAMUsageInBytes;
    }
    if (api->legacyEstimate > api->config.memoryLimit) { state = Status::memoryRefused; return false; }
    api->rrOptions = rr;
    api->input = input;
    api->output = {0, 0, width, height};
    state = Status::active;
    api->first = true;
    return true;
}

bool Session::rayReconstruction() const {
    return active() && api->rr();
}

void Session::resetHistory() {
    if (api)
        api->first = true;
}

std::array<UINT, 2> Session::renderSize() const {
    if (!active())
        return {};
    return {api->input.width, api->input.height};
}

bool Session::evaluate(ID3D12GraphicsCommandList& list, const Camera& frame, const Images& images) {
    if (!active())
        return false;
    if (!api->checkDevice()) { state = Status::deviceLost; return false; }
    api->clearMemoryRefusal();
    detail::Matrices matrices;
    if (!detail::cameraMatrices(matrices, frame, api->input.width, api->input.height) ||
        !validImages(images, api->input, api->output, api->rr())) {
        state = Status::invalidFrame;
        return false;
    }
    const auto& guides = images.guides;
    constexpr auto texture = sl::ResourceType::eTex2d;
    constexpr auto readable = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    constexpr auto valid = sl::ResourceLifecycle::eValidUntilPresent;
    sl::Resource color(texture, &images.color, readable);
    sl::Resource motion(texture, &images.velocity, readable);
    sl::Resource z(texture, &images.depth, readable);
    sl::Resource result(texture, &images.output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    sl::Resource diffuse(texture, guides.diffuse, readable);
    sl::Resource specular(texture, guides.specular, readable);
    sl::Resource normal(texture, guides.normalRoughness, readable);
    sl::Resource distance(texture, guides.hitDistance, readable);
    sl::Resource opaque(texture, guides.beforeTransparency, readable);
    const std::array tags{
        sl::ResourceTag{&color, sl::kBufferTypeScalingInputColor, valid, &api->input},
        sl::ResourceTag{&z, sl::kBufferTypeDepth, valid, &api->input},
        sl::ResourceTag{&motion, sl::kBufferTypeMotionVectors, valid, &api->input},
        sl::ResourceTag{&result, sl::kBufferTypeScalingOutputColor, valid, &api->output},
        sl::ResourceTag{&diffuse, sl::kBufferTypeAlbedo, valid, &api->input},
        sl::ResourceTag{&specular, sl::kBufferTypeSpecularAlbedo, valid, &api->input},
        sl::ResourceTag{&normal, sl::kBufferTypeNormalRoughness, valid, &api->input},
        sl::ResourceTag{&distance, sl::kBufferTypeSpecularHitDistance, valid, &api->input},
        sl::ResourceTag{&opaque, sl::kBufferTypeColorBeforeTransparency, valid, &api->input}};
    sl::FrameToken* token = nullptr;
    const auto values = camera(frame, matrices, api->first, api->rr() ? &api->rrOptions : nullptr);
    const auto count = api->rr() ? static_cast<uint32_t>(tags.size()) : 4U;
    const sl::BaseStructure* inputs[] = {&api->viewport};
    const auto index = api->index++;
    // RR replaces the SR dispatch. Update both camera transforms every frame
    // so the plugin can reconstruct reflection motion from hit distances.
    const bool ready = (!api->rr() || api->configureRr(api->viewport, api->rrOptions) == OK) &&
                       api->next(token, &index) == OK && token &&
                       api->constants(values, *token, api->viewport) == OK &&
                       api->tag(*token, api->viewport, tags.data(), count, &list) == OK;
    if (ready)
        api->evaluated = true;
    if (!ready || api->evaluate(api->selected, *token, inputs, 1, &list) != OK) {
        state = api->memoryRefused() ? Status::memoryRefused : Status::evaluationFailed;
        api->fail(state);
        return false;
    }
    sl::DLSSState srMemory{};
    sl::DLSSDState rrMemory{};
    const bool memoryOkay = api->rr()
        ? api->okay(api->getStateRr(api->viewport, rrMemory))
        : api->okay(api->getState(api->viewport, srMemory));
    api->legacyEstimate = api->rr() ? rrMemory.estimatedVRAMUsageInBytes : srMemory.estimatedVRAMUsageInBytes;
    if (!memoryOkay || api->legacyEstimate > api->config.memoryLimit) {
        state = memoryOkay ? Status::memoryRefused : Status::evaluationFailed;
        api->fail(state);
        return false;
    }
    api->first = false;
    return true;
}

Support Session::support(UINT width, UINT height, Quality quality) const {
    Support answer;
    if (!api || !api->bound || !api->device || !api->query || api->shutDown || api->failed || api->rr()) {
        answer.status = api && api->failed ? api->failure : state;
        return answer;
    }
    if (!api->checkDevice()) { answer.status = Status::deviceLost; return answer; }
    answer.maxViews = api->maxViews;
    sl::DLSSOptions options{};
    sl::DLSSOptimalSettings sizes{};
    if (!makeOptions(options, width, height, quality, true) || !api->okay(api->query(options, sizes)) ||
        !detail::validExtent(sizes.optimalRenderWidth, sizes.optimalRenderHeight) ||
        sizes.optimalRenderWidth > width || sizes.optimalRenderHeight > height) {
        answer.status = api->failure == Status::deviceLost ? Status::deviceLost : Status::configurationFailed;
        return answer;
    }
    answer.status = Status::deviceReady;
    answer.render = {sizes.optimalRenderWidth, sizes.optimalRenderHeight};
    answer.minimum = {sizes.renderWidthMin, sizes.renderHeightMin};
    answer.maximum = {sizes.renderWidthMax, sizes.renderHeightMax};
    return answer;
}

bool Session::prepare(View key, UINT width, UINT height, Quality quality) {
    if (!api || api->shutDown || api->disabled) return false;
    if (api->failed) { state = api->failure; return false; }
    if (!api->checkDevice()) { state = Status::deviceLost; return false; }
    if (!key) { state = Status::invalidView; return false; }
    if (!api->attached || api->rr() || api->input.width) { state = Status::busy; return false; }
    const auto size = support(width, height, quality);
    if (size.status != Status::deviceReady) { state = size.status; return false; }
    auto* slot = api->find(key);
    if (slot && (slot->state.pending || slot->fence > api->completedFence)) {
        state = Status::framePending;
        return false;
    }
    if (!slot) for (uint32_t i = 0; i < api->maxViews; ++i)
        if (!api->views[i].state.key) { slot = &api->views[i]; break; }
    if (!slot) { state = Status::viewLimit; return false; }
    // Streamline caches constants by viewport even after slFreeResources.
    // Keep one live and one candidate ID per slot so edits cannot grow that cache.
    const auto firstId = 1u + 2u * static_cast<uint32_t>(slot - api->views.data());
    Api::ViewData candidate;
    candidate.viewport = sl::ViewportHandle(slot->viewport == firstId ? firstId + 1u : firstId);
    if (!makeOptions(candidate.options, width, height, quality, true)) {
        state = Status::configurationFailed; return false;
    }
    candidate.input = {0, 0, size.render[0], size.render[1]};
    candidate.output = {0, 0, width, height};
    // Validate options, state and budget on candidate before retiring the old
    // viewport so failed replacement remains transactional and never leaks estimate bytes.
    sl::DLSSState memory{};
    if (!api->okay(api->configure(candidate.viewport, candidate.options)) ||
        !api->okay(api->getState(candidate.viewport, memory))) {
        (void)api->release(sl::kFeatureDLSS, candidate.viewport);
        state = Status::configurationFailed; return false;
    }
    candidate.estimate = memory.estimatedVRAMUsageInBytes;
    const auto retained = api->estimates() - slot->estimate;
    if (candidate.estimate > api->config.memoryLimit || retained > api->config.memoryLimit - candidate.estimate) {
        (void)api->release(sl::kFeatureDLSS, candidate.viewport);
        state = Status::memoryRefused; return false;
    }
    if (slot->evaluated) {
        if (!api->okay(api->release(sl::kFeatureDLSS, slot->viewport))) {
            (void)api->release(sl::kFeatureDLSS, candidate.viewport);
            state = Status::evaluationFailed; api->fail(state); return false;
        }
        slot->evaluated = false;
        slot->estimate = 0;
        slot->state.reset = true;
        slot->state.historyFrames = 0;
    }
    vendor::Mode mode = vendor::Mode::quality;
    switch (quality) {
    case Quality::dlaa: mode = vendor::Mode::native; break;
    case Quality::quality: break;
    case Quality::balanced: mode = vendor::Mode::balanced; break;
    case Quality::performance: mode = vendor::Mode::performance; break;
    case Quality::ultraPerformance: mode = vendor::Mode::ultraPerformance; break;
    }
    candidate.state.prepared(key, {{width, height}, mode}, {size.render[0], size.render[1]});
    *slot = candidate;
    state = Status::active;
    return true;
}

std::array<UINT, 2> Session::renderSize(View key) const {
    if (!api) return {};
    const auto* view = api->find(key);
    return view ? std::array<UINT, 2>{view->input.width, view->input.height} : std::array<UINT, 2>{};
}

bool Session::evaluate(View key, uint64_t serial, ID3D12GraphicsCommandList& list,
                       const Camera& frame, const NormalizedImages& input) {
    if (!api || api->shutDown || api->disabled) return false;
    if (api->failed) { state = api->failure; return false; }
    if (!api->checkDevice()) { state = Status::deviceLost; return false; }
    auto* view = api->find(key);
    if (!view) { state = Status::invalidView; return false; }
    if (!view->state.accepts(serial)) { state = Status::framePending; return false; }
    detail::Matrices matrices;
    api->frameError = nullptr;
    if (!detail::cameraMatrices(matrices, frame, view->input.width, view->input.height)) {
        api->frameError = "DLSS Camera matrices, screen extent, eye, jitter or clipping planes are invalid";
        state = Status::invalidFrame;
        return false;
    }
    api->frameError = normalizedError(input, view->input, view->output);
    if (api->frameError) { state = Status::invalidFrame; return false; }
    ComPtr<IUnknown> listDevice;
    if (FAILED(list.GetDevice(IID_PPV_ARGS(&listDevice))) || listDevice.Get() != api->deviceIdentity.Get()) {
        api->frameError = "DLSS command list belongs to another device";
        state = Status::invalidFrame; return false;
    }
    const std::array resources{&input.images.color, &input.images.depth, &input.images.velocity,
                               &input.images.output, &input.exposure, input.biasHint};
    for (auto* resource : resources) if (resource) {
        ComPtr<IUnknown> device;
        if (FAILED(resource->GetDevice(IID_PPV_ARGS(&device))) || device.Get() != api->deviceIdentity.Get()) {
            api->frameError = "DLSS Images resource belongs to another device";
            state = Status::invalidFrame; return false;
        }
    }
    view->state.reset |= frame.reset;
    const bool reset = view->state.reset || (view->state.hasFrame && serial - view->state.lastFrame != 1);
    auto values = camera(frame, matrices, reset, nullptr);
    const auto coordinates = vendor::dlssPolicy::coordinates(
        {view->input.width, view->input.height}, {frame.jitter.x, frame.jitter.y},
        input.depthInverted ? vendor::Depth::reversed : vendor::Depth::standard);
    const auto projected = vendor::dlssPolicy::streamlineJitter(input.pixelSampleJitter.value_or(coordinates.jitterOffset));
    values.jitterOffset = {projected[0], projected[1]};
    values.mvecScale = {coordinates.motionScale[0], coordinates.motionScale[1]};
    values.motionVectorsJittered = sl::eFalse;
    values.depthInverted = coordinates.depthInverted ? sl::eTrue : sl::eFalse;
    constexpr auto texture = sl::ResourceType::eTex2d;
    constexpr auto read = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    // Output alpha and thin-foreground inputs are written after evaluate and before Present.
    constexpr auto untilEvaluate = sl::ResourceLifecycle::eValidUntilEvaluate;
    sl::Resource color(texture, &input.images.color, read), depth(texture, &input.images.depth, read),
        motion(texture, &input.images.velocity, read), exposure(texture, &input.exposure, read),
        output(texture, &input.images.output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS),
        bias(texture, input.biasHint, read);
    const sl::Extent depthRect{.top = input.depthY, .left = input.depthX,
                               .width = view->input.width, .height = view->input.height};
    const sl::Extent exposureRect{0, 0, 1, 1};
    const std::array tags{
        sl::ResourceTag{&color, sl::kBufferTypeScalingInputColor, untilEvaluate, &view->input},
        sl::ResourceTag{&depth, sl::kBufferTypeDepth, untilEvaluate, &depthRect},
        sl::ResourceTag{&motion, sl::kBufferTypeMotionVectors, untilEvaluate, &view->input},
        sl::ResourceTag{&exposure, sl::kBufferTypeExposure, untilEvaluate, &exposureRect},
        sl::ResourceTag{&output, sl::kBufferTypeScalingOutputColor, untilEvaluate, &view->output},
        sl::ResourceTag{&bias, sl::kBufferTypeBiasCurrentColorHint, untilEvaluate, &view->input}};
    constexpr size_t inputCount = tags.size() + 1;
    const uint32_t tagCount = input.biasHint ? static_cast<uint32_t>(tags.size()) : 5U;
    view->options.preExposure = input.preExposure;
    view->options.exposureScale = input.exposureScale;
    struct Calls {
        Api& api;
        Api::ViewData& view;
        ID3D12GraphicsCommandList& list;
        const sl::Constants& values;
        const sl::ResourceTag* resources;
        uint32_t count;
        bool options() { return api.okay(api.configure(view.viewport, view.options)); }
        bool token(uint32_t index) {
            if (!api.okay(api.next(api.sharedToken, &index)) || !api.sharedToken) return false;
            ++api.tokenCount;
            return true;
        }
        bool constants() { return api.okay(api.constants(values, *api.sharedToken, view.viewport)); }
        // All these tags expire at evaluation. Global tagging can keep old
        // images alive after a resize or until another frame replaces them.
        std::array<const sl::BaseStructure*, inputCount> inputs{};
        bool tags() {
            inputs[0] = &view.viewport;
            for (uint32_t i = 0; i < count; ++i) inputs[i + 1] = &resources[i];
            return true;
        }
        bool evaluate() {
            return api.okay(api.evaluate(sl::kFeatureDLSS, *api.sharedToken, inputs.data(), count + 1, &list));
        }
    } calls{*api, *view, list, values, tags.data(), tagCount};
    api->clearMemoryRefusal();
    const auto result = vendor::dlssPolicy::encode(calls, api->tokens, serial);
    view->evaluated |= result.touchedResources;
    if (!result) {
        if (result.failed == vendor::dlssPolicy::Step::frame) { state = Status::invalidFrame; return false; }
        state = api->memoryRefused() ? Status::memoryRefused : Status::evaluationFailed;
        api->fail(state); // One failure per device generation, no per-tick retry.
        view->state.reset = true;
        return false;
    }
    sl::DLSSState memory{};
    if (!api->okay(api->getState(view->viewport, memory))) {
        state = Status::evaluationFailed; api->fail(state); return false;
    }
    view->estimate = memory.estimatedVRAMUsageInBytes;
    if (api->estimates() > api->config.memoryLimit) {
        state = Status::memoryRefused; api->fail(state); return false;
    }
    (void)view->state.encoded(serial);
    state = Status::active;
    return true;
}

void Session::submitted(View key, uint64_t fence) {
    if (!api) return;
    if (auto* view = api->find(key); view && view->state.submitted()) view->fence = fence;
}
void Session::discarded(View key) {
    if (!api) return;
    if (auto* view = api->find(key)) (void)view->state.discarded();
}
void Session::collect(uint64_t fence) {
    if (api) api->completedFence = std::max(api->completedFence, fence);
}
bool Session::release(View key, uint64_t fence) {
    if (!api) return false;
    collect(fence);
    auto* view = api->find(key);
    if (!view) { state = Status::invalidView; return false; }
    if (view->state.pending || view->fence > api->completedFence) { state = Status::framePending; return false; }
    if (view->evaluated && !api->okay(api->release(sl::kFeatureDLSS, view->viewport))) {
        state = Status::evaluationFailed; api->fail(state); return false;
    }
    *view = {};
    return true;
}
void Session::resetHistory(View key) {
    if (api) if (auto* view = api->find(key)) view->state.reset = true;
}
uint64_t Session::bytes(View key) const {
    if (!api) return 0;
    if (!key) return api->legacyEstimate;
    const auto* view = api->find(key);
    return view ? view->estimate : 0;
}
uint64_t Session::allocatedBytes() const {
    if (!api) return 0;
    std::lock_guard lock(api->memoryMutex);
    return api->budget.bytes();
}
uint64_t Session::frameTokenCount() const { return api ? api->tokenCount : 0; }
int32_t Session::nativeResult() const { return api ? api->native : 0; }
Status Session::status() const {
    if (api && !api->shutDown) (void)api->checkDevice();
    return api && api->failure == Status::deviceLost ? Status::deviceLost : state;
}
void Session::shutdown() {
    state = !api || api->shutdownRuntime() ? Status::shutdown : Status::evaluationFailed;
}
bool Session::shutdownQuarantined() const { return api && api->quarantined; }

#else
namespace raysynapse::gpu::d3d12::upscale {
struct Session::Api {};
Session::Session(const Config& config) {
    if (config.mode != Mode::disabled)
        state = Status::notBuilt;
}
bool Session::compiled() {
    return false;
}
bool Session::bind(ID3D12Device&) {
    return false;
}
bool Session::attach(ComPtr<IDXGISwapChain3>&) {
    return false;
}
bool Session::configure(UINT, UINT, Quality) {
    return false;
}
bool Session::rayReconstruction() const {
    return false;
}
void Session::resetHistory() {}
std::array<UINT, 2> Session::renderSize() const {
    return {};
}
bool Session::evaluate(ID3D12GraphicsCommandList&, const Camera&, const Images&) {
    return false;
}
Support Session::support(UINT, UINT, Quality) const { Support result; result.status = state; return result; }
bool Session::prepare(View, UINT, UINT, Quality) { return false; }
std::array<UINT, 2> Session::renderSize(View) const { return {}; }
bool Session::evaluate(View, uint64_t, ID3D12GraphicsCommandList&, const Camera&, const NormalizedImages&) { return false; }
void Session::submitted(View, uint64_t) {}
void Session::discarded(View) {}
void Session::collect(uint64_t) {}
bool Session::release(View, uint64_t) { return false; }
void Session::resetHistory(View) {}
uint64_t Session::bytes(View) const { return 0; }
uint64_t Session::allocatedBytes() const { return 0; }
uint64_t Session::frameTokenCount() const { return 0; }
int32_t Session::nativeResult() const { return 0; }
Status Session::status() const { return state; }
void Session::shutdown() { state = Status::shutdown; }
bool Session::shutdownQuarantined() const { return false; }

#endif

std::string_view Session::detail() const {
#ifdef RAYSYNAPSE_ENABLE_STREAMLINE
    if (status() == Status::invalidFrame && api && api->frameError) return api->frameError;
#endif
    switch (status()) {
    case Status::disabled: return "DLSS is disabled";
    case Status::notBuilt: return "RAYSYNAPSE_ENABLE_STREAMLINE is off";
    case Status::invalidIdentity: return "DLSS Config projectId/engineVersion or applicationId is invalid";
    case Status::invalidRuntime: return "DLSS runtime files or cached NVIDIA signature are invalid";
    case Status::busy: return "DLSS requires one process session and one presentation chain";
    case Status::initializationFailed: return "Streamline initialization failed";
    case Status::driverUnsupported: return "DLSS requires a newer NVIDIA graphics driver";
    case Status::deviceUnsupported: return "DLSS is unavailable on the bound device";
    case Status::proxyFailed: return "Streamline could not proxy the presentation chain";
    case Status::configurationFailed: return "DLSS output size or quality could not be prepared";
    case Status::invalidFrame: return "DLSS frame camera, resource, rectangle or exposure is invalid";
    case Status::evaluationFailed: return "DLSS native operation failed; retain the last picture and inspect nativeResult";
    case Status::viewLimit: return "DLSS supports at most four views or the lower reported device limit";
    case Status::invalidView: return "DLSS view generation is zero or unknown";
    case Status::framePending: return "DLSS view has an unsubmitted list, stale frame, or an incomplete fence";
    case Status::memoryRefused: return "DLSS memory admission or driver estimate exceeds the configured budget";
    case Status::deviceLost: return "DLSS D3D12 device was removed; stop all dispatch and use host device recovery";
    case Status::shutdown: return "Streamline was shut down; release native proxies before destroying Session";
    default: return {};
    }
}

void Session::disable() {
#ifdef RAYSYNAPSE_ENABLE_STREAMLINE
    if (api) api->disabled = true;
#endif
    state = Status::disabled;
}
Session::~Session() {
#ifdef RAYSYNAPSE_ENABLE_STREAMLINE
    if (api && !api->shutdownRuntime() && api->initialized)
        (void)api.release(); // Runtime may still call back; deliberately retain it until process exit.
#endif
}
} // namespace raysynapse::gpu::d3d12::upscale
