#include "contract.hpp"

#ifdef ENGINE_ENABLE_STREAMLINE
#include <sl.h>
#include <sl_dlss_d.h>
#include <wintrust.h>
#include <softpub.h>
#include <atomic>
#include <bit>

namespace engine::gpu::d3d12::upscale {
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
    c.cameraAspectRatio = frame.screen.x / frame.screen.y;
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
} // namespace

struct Session::Api {
    ComPtr<ID3D12Device> device;
    HMODULE library{};
    PFun_slInit* init{};
    PFun_slShutdown* stop{};
    PFun_slSetD3DDevice* setDevice{};
    PFun_slIsFeatureSupported* supports{};
    PFun_slUpgradeInterface* upgrade{};
    PFun_slGetFeatureFunction* feature{};
    PFun_slDLSSGetOptimalSettings* query{};
    PFun_slDLSSSetOptions* configure{};
    PFun_slDLSSDGetOptimalSettings* queryRr{};
    PFun_slDLSSDSetOptions* configureRr{};
    sl::DLSSDOptions rrOptions{};
    sl::Feature selected = sl::kFeatureDLSS;
    PFun_slGetNewFrameToken* next{};
    PFun_slSetConstants* constants{};
    PFun_slSetTagForFrame* tag{};
    PFun_slEvaluateFeature* evaluate{};
    PFun_slFreeResources* release{};
    sl::ViewportHandle viewport{0U};
    sl::Extent input{}, output{};
    bool initialized{}, evaluated{}, first = true;
    uint32_t index{};

    bool ownsRuntime{};
    Config config;
    const wchar_t* plugin{};

    ~Api() {
        if (initialized) {
            if (evaluated)
                release(selected, viewport);
            stop();
            device.Reset();
        }
        if (library)
            FreeLibrary(library);
        if (ownsRuntime)
            owner.clear();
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
            !load(release, "slFreeResources"))
            return Status::initializationFailed;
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
        initialized = init(preferences, sl::kSDKVersion) == OK;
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
    auto luid = device.GetAdapterLuid();
    sl::AdapterInfo adapter{};
    adapter.deviceLUID = reinterpret_cast<uint8_t*>(&luid);
    adapter.deviceLUIDSizeInBytes = sizeof(luid);
    if (api->setDevice(&device) != OK || api->supports(sl::kFeatureDLSS, adapter) != OK ||
        !api->resolve(api->query, "slDLSSGetOptimalSettings") ||
        !api->resolve(api->configure, "slDLSSSetOptions"))
        return false;
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 caps{};
    if (api->rr() &&
        (FAILED(device.CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &caps, sizeof(caps))) ||
         caps.RaytracingTier < D3D12_RAYTRACING_TIER_1_1 || api->supports(api->selected, adapter) != OK ||
         !api->resolve(api->queryRr, "slDLSSDGetOptimalSettings", api->selected) ||
         !api->resolve(api->configureRr, "slDLSSDSetOptions", api->selected)))
        return false;
    state = Status::deviceReady;
    return true;
}

bool Session::attach(ComPtr<IDXGISwapChain3>& swap) {
    if (state != Status::deviceReady || !swap)
        return false;
    // The proxy owns the existing reference. Streamline observes Present exactly once,
    // including across resize, and can retire its per-frame allocations.
    void* presentation = swap.Detach();
    const auto result = api->upgrade(&presentation);
    swap.Attach(static_cast<IDXGISwapChain3*>(presentation));
    state = result == OK && swap ? Status::attached : Status::proxyFailed;
    return state == Status::attached;
}

bool Session::configure(UINT width, UINT height, Quality quality) {
    if (!api)
        return false;
    const bool attached = active() || state == Status::attached || state == Status::configurationFailed;
    // A scaled launch can resize after setting options but before submitting
    // the first frame. Only evaluation actually allocates the viewport.
    if (api->evaluated) {
        api->evaluated = false;
        if (api->release(api->selected, api->viewport) != OK) {
            state = Status::evaluationFailed;
            return false;
        }
    }
    if (!attached)
        return false;
    state = Status::configurationFailed;
    if (!detail::validExtent(width, height))
        return false;
    sl::DLSSOptions options{};
    switch (quality) {
    case Quality::quality:
        options.mode = sl::DLSSMode::eMaxQuality;
        break;
    case Quality::balanced:
        options.mode = sl::DLSSMode::eBalanced;
        break;
    case Quality::performance:
        options.mode = sl::DLSSMode::eMaxPerformance;
        break;
    case Quality::ultraPerformance:
        options.mode = sl::DLSSMode::eUltraPerformance;
        break;
    case Quality::dlaa:
        options.mode = sl::DLSSMode::eDLAA;
        break;
    default:
        return false;
    }
    options.outputWidth = width;
    options.outputHeight = height;
    options.colorBuffersHDR = sl::eTrue;
    options.useAutoExposure = sl::eTrue;
    if (api->rr()) {
        auto& rr = api->rrOptions;
        rr.mode = options.mode;
        rr.outputWidth = width;
        rr.outputHeight = height;
        rr.colorBuffersHDR = sl::eTrue;
        rr.normalRoughnessMode = sl::DLSSDNormalRoughnessMode::ePacked;
        rr.qualityPreset = sl::DLSSDPreset::ePresetF;
        sl::DLSSDOptimalSettings sizes{};
        if (api->queryRr(rr, sizes) != OK)
            return false;
        api->input = {0, 0, sizes.optimalRenderWidth, sizes.optimalRenderHeight};
    } else {
        sl::DLSSOptimalSettings sizes{};
        if (api->query(options, sizes) != OK)
            return false;
        api->input = {0, 0, sizes.optimalRenderWidth, sizes.optimalRenderHeight};
    }
    if (!api->input.width || !api->input.height || api->input.width > width || api->input.height > height ||
        api->configure(api->viewport, options) != OK)
        return false;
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
        state = Status::evaluationFailed;
        return false;
    }
    api->first = false;
    return true;
}

#else
namespace engine::gpu::d3d12::upscale {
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
#endif

void Session::disable() {
    state = Status::disabled;
}
Session::~Session() = default;
} // namespace engine::gpu::d3d12::upscale
