#include "transport-owner.hpp"
#include "amd.hpp"
#include "dlss.hpp"
#include "runtime-json.hpp"
#include "../../device.hpp"
#include "../../upscaling/plan.hpp"
#include <algorithm>
#include <atomic>
#include <limits>
#include <mutex>
#include <stdexcept>

namespace raysynapse::gpu::d3d12::upscale::vendor {
namespace {
#ifdef RAYSYNAPSE_UPSCALE_TESTING
thread_local const TestFactory* testFactory = nullptr;
#endif
bool uuid(std::string_view value) {
    if (value.size() != 36) return false;
    bool nonzero = false;
    for (std::size_t i = 0; i < value.size(); ++i) {
        const char c = value[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (c != '-') return false; }
        else {
            if (!(('0' <= c && c <= '9') || ('a' <= c && c <= 'f') || ('A' <= c && c <= 'F'))) return false;
            nonzero |= c != '0';
        }
    }
    return nonzero;
}
void pathSyntax(const std::filesystem::path& path, const char* field) {
    if (path.empty()) return;
    const auto& text = path.native();
    if (!path.is_absolute() || text.find(typename std::filesystem::path::value_type{}) != text.npos)
        throw std::invalid_argument(field);
    for (auto c : text)
        if (static_cast<std::uint32_t>(c) < 32 || c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*')
            throw std::invalid_argument(field);
    for (const auto& part : path)
        if (part == "..") throw std::invalid_argument(field);
}
void unavailable(Support& result, bool nvidia, Reason reason, std::string_view detail) {
    result.available = false;
    result.provider = nvidia ? UpscaleActive::dlss : UpscaleActive::fsr31Runtime;
    result.reason = reason; result.detail = detail;
    for (auto& mode : result.modes) { mode.available = false; mode.reason = reason; }
}
}
#ifdef RAYSYNAPSE_UPSCALE_TESTING
void installTestFactory(const TestFactory* factory) { testFactory = factory; }
#endif
struct TransportOwner::Impl {
    struct Admission {
        std::mutex mutex;
        std::atomic<std::uint64_t> limit{upscaling::combinedBudget};
        std::uint64_t live = 0;
        static bool reserve(void* user, std::uint64_t bytes) noexcept {
            auto& state = *static_cast<Admission*>(user);
            try {
                const std::lock_guard lock(state.mutex);
                const auto cap = state.limit.load(std::memory_order_relaxed);
                if (state.live > cap || bytes > cap - state.live) return false;
                state.live += bytes; return true;
            } catch (...) { return false; }
        }
        static void release(void* user, std::uint64_t bytes) noexcept {
            auto& state = *static_cast<Admission*>(user);
            const std::lock_guard lock(state.mutex);
            state.live = bytes <= state.live ? state.live - bytes : 0;
        }
        Memory callbacks() { return {this, reserve, release, UINT64_MAX}; } // reserve() applies `limit`.
    };
    // Native shutdown failures retain this callback state along with the runtime.
    std::unique_ptr<Admission> admission = std::make_unique<Admission>();
    gpu::VendorUpscaling config;
    struct Provider {
        std::unique_ptr<Adapter> adapter;
        Support support;
        Size queried{};
        bool failed = false, bound = false;
    } nvidia, amd;
    std::uint64_t serial = 1;
    bool attached = false, stopped = false, frameUsed = false, dlssFrameUsed = false;
    // Bounded strictly within sl::MAX_FRAMES_IN_FLIGHT (6): hold offscreen DLSS at 4
    // unpresented tokens so window presentation can always acquire a token and retire all.
    unsigned unpresentedDlssTokens = 0;
    static constexpr unsigned maxUnpresentedOffscreenDlss = 4;
    static constexpr unsigned maxUnpresentedWindowDlss = 6;
#ifdef RAYSYNAPSE_UPSCALE_TESTING
    TestFactory test{};
    void event(TestEvent kind) const { if (test.event) test.event(test.user, kind); }
#endif
    explicit Impl(const gpu::VendorUpscaling& value) : config(value) {}
    Provider& provider(bool nv) { return nv ? nvidia : amd; }
    const Provider& provider(bool nv) const { return nv ? nvidia : amd; }
    void fail(bool nv, Reason reason, std::string_view detail) {
        auto& entry = provider(nv); entry.failed = true;
        unavailable(entry.support, nv, reason, detail);
    }
    void observe(bool nv, Reason fallback) {
        auto& entry = provider(nv);
        const auto reason = entry.adapter->reason();
        if (reason != Reason::none && reason != Reason::notPrepared)
            fail(nv, reason, entry.adapter->detail());
        else if (fallback != Reason::none)
            fail(nv, fallback, entry.adapter->detail());
    }
};
void TransportOwner::validate(const gpu::VendorUpscaling& config) {
    pathSyntax(config.nvidiaRuntime, "Config.vendorUpscaling.nvidiaRuntime must be an absolute path without NUL or '..'");
    pathSyntax(config.amdRuntime, "Config.vendorUpscaling.amdRuntime must be an absolute path without NUL or '..'");
    if (config.engineVersion.find('\0') != std::string::npos)
        throw std::invalid_argument("Config.vendorUpscaling.engineVersion must contain no NUL");
    if (!config.projectId.empty() && !uuid(config.projectId))
        throw std::invalid_argument("Config.vendorUpscaling.projectId must be a nonzero UUID");
    if (!config.nvidiaRuntime.empty() && !config.applicationId) {
        if (!uuid(config.projectId)) throw std::invalid_argument("Config.vendorUpscaling.projectId must be a nonzero UUID");
        if (config.engineVersion.empty())
            throw std::invalid_argument("Config.vendorUpscaling.engineVersion must be nonempty and contain no NUL");
    }
}
TransportOwner::TransportOwner(const gpu::VendorUpscaling& config, bool knownGraphicsStarted) : impl(std::make_unique<Impl>(config)) {
    validate(config);
#if defined(RAYSYNAPSE_ENABLE_STREAMLINE)
    unavailable(impl->nvidia.support, true, Reason::notPrepared, "Config.vendorUpscaling.nvidiaRuntime is empty");
#else
    unavailable(impl->nvidia.support, true, Reason::notBuilt, "DLSS requires RAYSYNAPSE_ENABLE_STREAMLINE");
#endif
#if defined(RAYSYNAPSE_ENABLE_FSR_SIGNED)
    unavailable(impl->amd.support, false, Reason::notPrepared, "Config.vendorUpscaling.amdRuntime is empty");
#else
    unavailable(impl->amd.support, false, Reason::notBuilt, "AMD signed upscaling requires RAYSYNAPSE_ENABLE_FSR_SIGNED");
#endif
#ifdef RAYSYNAPSE_UPSCALE_TESTING
    if (testFactory) {
        impl->test = *testFactory;
        unavailable(impl->nvidia.support, true, Reason::notPrepared, "Config.vendorUpscaling.nvidiaRuntime is empty");
        unavailable(impl->amd.support, false, Reason::notPrepared, "Config.vendorUpscaling.amdRuntime is empty");
    }
    impl->event(TestEvent::beforeGraphics);
    if (impl->test.create && !config.nvidiaRuntime.empty()) {
        impl->nvidia.adapter = impl->test.create(impl->test.user, true);
        if (!impl->nvidia.adapter) impl->fail(true, Reason::notBuilt, "Diagnostic vendor factory returned no DLSS adapter");
        return;
    }
#endif
    if (config.nvidiaRuntime.empty()) return;
#if defined(RAYSYNAPSE_ENABLE_STREAMLINE)
    if (knownGraphicsStarted) { impl->fail(true, Reason::startupTooLate, "DLSS requested after another Context started graphics"); return; }
    const auto runtime = readRuntime(config.nvidiaRuntime, "nvidia");
    if (!runtime) { impl->fail(true, runtime.reason, runtime.detail); return; }
    impl->nvidia.adapter = std::make_unique<Dlss>(DlssConfig{runtime.runtime, config.projectId, config.engineVersion, config.applicationId, impl->admission->callbacks()});
    impl->observe(true, Reason::none);
#else
    (void)knownGraphicsStarted;
    impl->fail(true, Reason::notBuilt, "DLSS requires RAYSYNAPSE_ENABLE_STREAMLINE");
#endif
}
TransportOwner::~TransportOwner() {
    stop();
#ifdef RAYSYNAPSE_UPSCALE_TESTING
    impl->event(TestEvent::destroyed);
#endif
}
void TransportOwner::bind(ID3D12Device& device) {
    (void)device;
#ifdef RAYSYNAPSE_UPSCALE_TESTING
    impl->event(TestEvent::deviceReady);
#endif
    if (impl->nvidia.adapter && !impl->nvidia.failed) {
        bool success = false;
#ifdef RAYSYNAPSE_UPSCALE_TESTING
        if (impl->test.create) success = !impl->test.bind || impl->test.bind(impl->test.user, *impl->nvidia.adapter, device);
        else
#endif
            success = static_cast<Dlss&>(*impl->nvidia.adapter).bind(device);
        impl->nvidia.bound = success;
        impl->observe(true, success ? Reason::none : Reason::hardwareUnsupported);
    }
    if (impl->config.amdRuntime.empty()) return;
#ifdef RAYSYNAPSE_UPSCALE_TESTING
    if (impl->test.create) {
        impl->amd.adapter = impl->test.create(impl->test.user, false);
        if (!impl->amd.adapter) { impl->fail(false, Reason::notBuilt, "Diagnostic vendor factory returned no AMD adapter"); return; }
        const bool success = !impl->test.bind || impl->test.bind(impl->test.user, *impl->amd.adapter, device);
        impl->amd.bound = success; impl->observe(false, success ? Reason::none : Reason::hardwareUnsupported);
        return;
    }
#endif
#if defined(RAYSYNAPSE_ENABLE_FSR_SIGNED)
    const auto runtime = readRuntime(impl->config.amdRuntime, "amd");
    if (!runtime) { impl->fail(false, runtime.reason, runtime.detail); return; }
    impl->amd.adapter = std::make_unique<Amd>(AmdConfig{&device, runtime.runtime, impl->admission->callbacks()});
    impl->observe(false, Reason::none); impl->amd.bound = !impl->amd.failed;
#else
    impl->fail(false, Reason::notBuilt, "AMD signed upscaling requires RAYSYNAPSE_ENABLE_FSR_SIGNED");
#endif
}
void TransportOwner::attach(IDXGISwapChain3*& chain) {
    if (!chain || !impl->nvidia.adapter || impl->nvidia.failed || !impl->nvidia.bound) return;
    bool success = false;
#ifdef RAYSYNAPSE_UPSCALE_TESTING
    if (impl->test.create) success = !impl->test.attach || impl->test.attach(impl->test.user, *impl->nvidia.adapter, chain);
    else
#endif
        success = static_cast<Dlss&>(*impl->nvidia.adapter).attach(chain);
    impl->attached = success;
    impl->observe(true, success ? Reason::none : Reason::noPresentChain);
#ifdef RAYSYNAPSE_UPSCALE_TESTING
    if (success) impl->event(TestEvent::chainAttached);
#endif
}
Adapter* TransportOwner::dlss() const { return !impl->stopped && !impl->nvidia.failed && impl->attached ? impl->nvidia.adapter.get() : nullptr; }
Adapter* TransportOwner::amd() const { return !impl->stopped && !impl->amd.failed ? impl->amd.adapter.get() : nullptr; }
const Support& TransportOwner::query(bool nvidia, Size output) {
    auto& entry = impl->provider(nvidia);
    if (entry.failed || !entry.adapter || impl->stopped) return entry.support;
    if (nvidia && !impl->attached) {
        unavailable(entry.support, true, Reason::noPresentChain, "DLSS needs its bound presentation chain");
        return entry.support;
    }
    if (entry.queried != output) { entry.support = entry.adapter->query(output); entry.queried = output; }
    return entry.support;
}
const Support* TransportOwner::refusal(bool nvidia) const {
    const auto& entry = impl->provider(nvidia);
    return entry.failed ? &entry.support : nullptr;
}
void TransportOwner::refused(bool nvidia, Reason reason, std::string_view detail) { impl->fail(nvidia, reason, detail); }
std::uint64_t TransportOwner::presentedFrame() const { return impl->serial; }
bool TransportOwner::canAcquireDlssToken(bool willPresent) const {
    const unsigned cap = willPresent ? Impl::maxUnpresentedWindowDlss : Impl::maxUnpresentedOffscreenDlss;
    return impl->dlssFrameUsed || impl->unpresentedDlssTokens < cap;
}
void TransportOwner::markFrameUsed(bool nvidia) {
    impl->frameUsed = true;
    if (nvidia && !impl->dlssFrameUsed) {
        impl->dlssFrameUsed = true;
        if (impl->unpresentedDlssTokens < std::numeric_limits<unsigned>::max())
            ++impl->unpresentedDlssTokens;
    }
}
void TransportOwner::advanceFrame() {
    if (!impl->frameUsed) return;
    impl->frameUsed = false;
    impl->dlssFrameUsed = false;
    if (impl->serial != std::numeric_limits<std::uint64_t>::max()) ++impl->serial;
    else {
        impl->fail(true, Reason::limits, "Presented-frame serial exhausted");
        impl->fail(false, Reason::limits, "Presented-frame serial exhausted");
    }
}
void TransportOwner::presented() {
    impl->frameUsed = false;
    impl->dlssFrameUsed = false;
    impl->unpresentedDlssTokens = 0;
    if (impl->serial != std::numeric_limits<std::uint64_t>::max()) ++impl->serial;
    else {
        impl->fail(true, Reason::limits, "Presented-frame serial exhausted");
        impl->fail(false, Reason::limits, "Presented-frame serial exhausted");
    }
#ifdef RAYSYNAPSE_UPSCALE_TESTING
    impl->event(TestEvent::presented);
#endif
}
std::uint64_t TransportOwner::bytes(bool nvidia) const {
    const auto& entry = impl->provider(nvidia); return entry.adapter ? entry.adapter->bytes() : 0;
}
bool TransportOwner::requested(bool nvidia) const {
    return !(nvidia ? impl->config.nvidiaRuntime : impl->config.amdRuntime).empty();
}
void TransportOwner::memoryLimit(std::uint64_t bytes) {
    if (!impl->admission) return;
    const std::lock_guard lock(impl->admission->mutex);
    impl->admission->limit.store(bytes, std::memory_order_relaxed);
}
void TransportOwner::constrainMemoryLimit(std::uint64_t bytes) {
    if (!impl->admission) return;
    const std::lock_guard lock(impl->admission->mutex);
    const auto current = impl->admission->limit.load(std::memory_order_relaxed);
    impl->admission->limit.store(std::min(bytes, current), std::memory_order_relaxed);
}
void TransportOwner::stop() noexcept {
    if (impl->stopped) return;
    impl->stopped = true;
    bool quarantine = false;
    for (bool nv : {true, false}) if (auto& entry = impl->provider(nv); entry.adapter) {
        try {
            entry.adapter->shutdown();
            quarantine |= entry.adapter->reason() == Reason::evaluationFailed || entry.adapter->reason() == Reason::deviceLost;
        } catch (...) { quarantine = true; }
    }
    if (quarantine) (void)impl->admission.release();
#ifdef RAYSYNAPSE_UPSCALE_TESTING
    impl->event(TestEvent::shutdown);
#endif
}
} // namespace raysynapse::gpu::d3d12::upscale::vendor
