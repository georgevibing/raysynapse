#include "dlss.hpp"
#include "vendor-state.hpp"
#include "dlss-policy.hpp"

#if defined(_WIN32) && defined(RAYSYNAPSE_ENABLE_STREAMLINE)
#include "upscale.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <cstring>
#include <limits>

namespace raysynapse::gpu::d3d12::upscale::vendor {
namespace {
Reason reasonFor(Status status) {
    switch (status) {
    case Status::notBuilt: return Reason::notBuilt;
    case Status::invalidIdentity: return Reason::identityMissing;
    case Status::invalidRuntime: return Reason::signatureRejected;
    case Status::busy: return Reason::sessionMismatch;
    case Status::initializationFailed: return Reason::programMissing;
    case Status::driverUnsupported: return Reason::driverUnsupported;
    case Status::deviceUnsupported: return Reason::hardwareUnsupported;
    case Status::proxyFailed: return Reason::noPresentChain;
    case Status::configurationFailed: return Reason::viewSizeUnsupported;
    case Status::invalidFrame: return Reason::combinationUnsupported;
    case Status::evaluationFailed: return Reason::evaluationFailed;
    case Status::deviceLost: return Reason::deviceLost;
    case Status::viewLimit: return Reason::viewLimit;
    case Status::invalidView: case Status::framePending: return Reason::sessionMismatch;
    case Status::memoryRefused: return Reason::memoryRefused;
    case Status::disabled: case Status::initialized: case Status::shutdown: return Reason::notPrepared;
    default: return Reason::none;
    }
}
Quality qualityFor(Mode mode) {
    switch (mode) {
    case Mode::native: return Quality::dlaa;
    case Mode::balanced: return Quality::balanced;
    case Mode::performance: return Quality::performance;
    case Mode::ultraPerformance: return Quality::ultraPerformance;
    default: return Quality::quality;
    }
}
}
struct Dlss::Impl {
    // Declaration order makes Session unload before verification leases close.
    vendor::detail::RuntimeLease lease;
    std::unique_ptr<Session> session;
    logic::Views<4> views;
    Reason reason = Reason::notPrepared;
    std::string detail, version;
    bool sync() {
        if (!session) return false;
        reason = reasonFor(session->status());
        detail = session->detail();
        if (reason != Reason::none && session->nativeResult())
            detail += " (native " + std::to_string(session->nativeResult()) + ")";
        return reason == Reason::none;
    }
};
Dlss::Dlss(const DlssConfig& config) : impl(std::make_unique<Impl>()) {
    constexpr std::array<std::string_view, 4> files{
        "sl.interposer.dll", "sl.common.dll", "sl.dlss.dll", "nvngx_dlss.dll"};
    impl->reason = impl->lease.verify(config.runtime, files, impl->detail);
    if (impl->reason != Reason::none) return;
    Config request;
    request.mode = upscale::Mode::superResolution;
    request.runtime = config.runtime.directory;
    request.projectId = config.projectId;
    request.engineVersion = config.engineVersion;
    if (config.applicationId) request.applicationId = config.applicationId;
    request.memoryLimit = config.memory.limit;
    request.memory = {config.memory.user, config.memory.reserve, config.memory.release};
    impl->session = std::make_unique<Session>(request);
    for (const auto& file : config.runtime.files)
        if (file.name == "nvngx_dlss.dll") impl->version = file.version;
    impl->sync();
}
Dlss::~Dlss() {
    if (impl->session) {
        impl->session->shutdown();
        if (impl->session->shutdownQuarantined())
            (void)impl.release(); // Keep manifest leases and callback state with the failed runtime.
    }
}
bool Dlss::bind(ID3D12Device& device) {
    if (!impl->session) return false;
    const bool success = impl->session->bind(device);
    impl->sync();
    return success;
}
bool Dlss::attach(IDXGISwapChain3*& chain) {
    if (!impl->session) return false;
    ComPtr<IDXGISwapChain3> owned;
    owned.Attach(chain);
    const bool success = impl->session->attach(owned);
    chain = owned.Detach();
    impl->sync();
    return success;
}
Support Dlss::query(Size output) {
    Support answer;
    answer.provider = UpscaleActive::dlss;
    answer.providerVersion = impl->version;
    answer.reason = impl->reason;
    answer.detail = impl->detail;
    if (!impl->session) {
        for (auto& mode : answer.modes) mode.reason = answer.reason;
        return answer;
    }
    for (std::size_t i = 1; i < answer.modes.size(); ++i) {
        const auto result = impl->session->support(output.width, output.height, qualityFor(static_cast<Mode>(i)));
        auto& mode = answer.modes[i];
        mode.available = result.status == Status::deviceReady;
        mode.reason = mode.available ? Reason::none : reasonFor(result.status);
        mode.width = result.render[0]; mode.height = result.render[1]; mode.estimatedBytes = result.bytes;
        answer.available |= mode.available;
        if (!mode.available) answer.reason = mode.reason;
    }
    if (answer.available) {
        answer.reason = Reason::none;
        answer.detail.clear();
        answer.modes[0] = {true, Reason::none, output.width, output.height, 0};
    } else if (answer.detail.empty()) {
        answer.detail = impl->session->detail();
        if (answer.detail.empty()) answer.detail = "DLSS output size or quality is unsupported";
    }
    return answer;
}
bool Dlss::prepare(View key, const Settings& settings) {
    if (!impl->session) return false;
    const auto status = impl->session->status();
    if (status == Status::deviceLost || status == Status::disabled || status == Status::shutdown) {
        impl->sync(); return false;
    }
    if (!logic::validSettings(settings)) {
        impl->reason = Reason::viewSizeUnsupported;
        impl->detail = "DLSS Settings output, mode or depth is invalid";
        return false;
    }
    auto* slot = impl->views.candidate(key);
    if (!slot) {
        impl->reason = key ? Reason::viewLimit : Reason::sessionMismatch;
        impl->detail = "DLSS requires a nonzero view generation and at most four views";
        return false;
    }
    if (slot->pending) {
        impl->reason = Reason::historyUnavailable;
        impl->detail = "DLSS view has an encoded list awaiting submitted/discarded";
        return false;
    }
    if (status != Status::evaluationFailed && status != Status::memoryRefused &&
        dlssPolicy::unchanged(slot, settings)) {
        impl->reason = Reason::none;
        impl->detail.clear();
        return true;
    }
    // Adapter's prepare precondition is GPU idle for this view. The Session's
    // lower-level fence API remains available to hosts that need explicit fences.
    impl->session->collect(std::numeric_limits<std::uint64_t>::max());
    if (!impl->session->prepare(key, settings.output.width, settings.output.height, qualityFor(settings.mode))) {
        impl->sync(); return false;
    }
    const auto size = impl->session->renderSize(key);
    slot->prepared(key, settings, {size[0], size[1]});
    return impl->sync();
}
bool Dlss::encode(View key, ID3D12GraphicsCommandList& list, const Frame& frame) {
    if (!impl->session) return false;
    if (impl->session->status() == Status::deviceLost) { impl->sync(); return false; }
    auto* slot = impl->views.find(key);
    if (!slot || !slot->accepts(frame.presentedFrame) ||
        !logic::validFrame(frame, slot->render, slot->settings.output)) {
        impl->reason = Reason::combinationUnsupported;
        impl->detail = "DLSS Frame view, sequence, camera or resource is invalid";
        return false;
    }
    slot->reset |= frame.reset;
    Camera camera{};
    std::memcpy(&camera.viewProjection[0][0], frame.viewProjection.data(), sizeof(float) * 16);
    std::memcpy(&camera.previousVP[0][0], frame.previousViewProjection.data(), sizeof(float) * 16);
    camera.eye = {frame.eye[0], frame.eye[1], frame.eye[2]};
    camera.jitter = {float(frame.jitter[0]), float(frame.jitter[1]),
                     float(frame.jitter[0] - frame.previousJitter[0]),
                     float(frame.jitter[1] - frame.previousJitter[1])};
    camera.screen = {float(frame.render.width), float(frame.render.height)};
    camera.nearClip = frame.nearClip; camera.farClip = frame.farClip; camera.reset = frame.reset || slot->reset;
    const auto& i = frame.images;
    NormalizedImages images{{*i.color, *i.depth, *i.motion, *i.output}, *i.exposure, 0, 0,
                            slot->settings.depth == Depth::reversed, frame.preExposure,
                            dlssPolicy::exposureScale(frame.preExposure)};
    images.pixelSampleJitter = dlssPolicy::coordinates(frame.render, frame.jitter, slot->settings.depth).jitterOffset;
    images.biasHint = i.biasHint;
    if (!impl->session->evaluate(key, frame.presentedFrame, list, camera, images)) {
        impl->sync(); return false;
    }
    (void)slot->encoded(frame.presentedFrame);
    return impl->sync();
}
void Dlss::submitted(View key) {
    if (auto* view = impl->views.find(key); view && view->submitted()) impl->session->submitted(key, 0);
}
void Dlss::discarded(View key) {
    if (auto* view = impl->views.find(key); view && view->discarded()) impl->session->discarded(key);
}
void Dlss::reset(View key) {
    if (auto* view = impl->views.find(key)) { view->reset = true; impl->session->resetHistory(key); }
}
void Dlss::release(View key) {
    if (auto* view = impl->views.find(key)) {
        if (impl->session->release(key, std::numeric_limits<std::uint64_t>::max())) *view = {};
        impl->sync();
    }
}
Selection Dlss::selected(View key) const {
    if (const auto* view = impl->views.find(key))
        return {UpscaleActive::dlss, impl->version, view->settings, view->render};
    return {};
}
std::uint64_t Dlss::bytes() const {
    if (!impl->session) return 0;
    std::uint64_t total = 0;
    for (const auto& view : impl->views.slots) {
        const auto bytes = impl->session->bytes(view.key);
        if (bytes > std::numeric_limits<std::uint64_t>::max() - total)
            return std::numeric_limits<std::uint64_t>::max();
        total += bytes;
    }
    return std::max(total, impl->session->allocatedBytes());
}
Reason Dlss::reason() const { return impl->reason; }
std::string_view Dlss::detail() const { return impl->detail; }
void Dlss::shutdown() {
    if (impl->session) {
        impl->session->shutdown();
        impl->sync();
    }
    impl->views = {};
    if (impl->reason != Reason::evaluationFailed && impl->reason != Reason::deviceLost) {
        impl->reason = Reason::notPrepared;
        impl->detail = "Streamline stopped; destroy native proxies before the adapter";
    }
}
} // namespace raysynapse::gpu::d3d12::upscale::vendor
#else
namespace raysynapse::gpu::d3d12::upscale::vendor {
struct Dlss::Impl {};
Dlss::Dlss(const DlssConfig&) : impl(std::make_unique<Impl>()) {}
Dlss::~Dlss() = default;
bool Dlss::bind(ID3D12Device&) { return false; }
bool Dlss::attach(IDXGISwapChain3*&) { return false; }
Support Dlss::query(Size) {
    Support answer;
    answer.reason = Reason::notBuilt;
    answer.detail = detail();
    answer.provider = UpscaleActive::dlss;
    for (auto& mode : answer.modes) mode.reason = Reason::notBuilt;
    return answer;
}
bool Dlss::prepare(View, const Settings&) { return false; }
bool Dlss::encode(View, ID3D12GraphicsCommandList&, const Frame&) { return false; }
void Dlss::submitted(View) {}
void Dlss::discarded(View) {}
void Dlss::reset(View) {}
void Dlss::release(View) {}
Selection Dlss::selected(View) const { return {}; }
std::uint64_t Dlss::bytes() const { return 0; }
Reason Dlss::reason() const { return Reason::notBuilt; }
std::string_view Dlss::detail() const { return "DLSS requires Windows and RAYSYNAPSE_ENABLE_STREAMLINE"; }
void Dlss::shutdown() {}
} // namespace raysynapse::gpu::d3d12::upscale::vendor
#endif
