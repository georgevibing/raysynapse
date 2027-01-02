#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace raysynapse::gpu {

// Render resolution per axis: output / 1, 1.5, 1.7, 2 or 3, rounded down.
// Native is temporal anti-aliasing at output size. Off restores the saved
// temporalScale/profile; it is not native anti-aliasing. A vendor may recommend
// different dimensions, which are reported in UpscaleState.
enum class UpscaleMode { off, native, quality, balanced, performance, ultraPerformance };

// Automatic tries DLSS, AMD's runtime, built-in FSR, existing temporal resolve,
// then spatial enlargement. An explicit choice starts at that tier and falls
// back through the remaining tiers. fsr and temporal never evaluate vendors.
enum class UpscaleTechnique { automatic, dlss, fsrRuntime, fsr, temporal };

// Copied settings for one view. The containing optional is absent by default:
// no programs, queries or GPU resources are prepared. A present value with off
// prepares menu changes, without active SR histories. Pipeline setters
// reject invalid enums before changing the request, naming Upscale.mode or
// Upscale.technique in std::invalid_argument. Hardware refusals choose a fallback.
// Stage raysynapse_stage_upscaling for the optional programs; this header prepares nothing.
struct Upscale {
    UpscaleMode mode = UpscaleMode::off;
    UpscaleTechnique technique = UpscaleTechnique::automatic;
    bool operator==(const Upscale&) const = default;
};

// Actual renderer. fsr31Runtime is AMD's analytical program; fsr31 is the
// portable Slang port. stock is the saved stock resolve; single is history-free
// spatial enlargement at the reported dimensions. No frame generation is used.
enum class UpscaleActive { off, dlss, fsr4, fsr31Runtime, fsr31, temporal, stock, single };

// A capability refusal or a frame's fallback reason. Capability reasons live in
// support even when another provider draws. Frame-combination reasons do not
// overwrite a provider's hardware support. detail names the affected setting,
// file or native error; do not make a menu parse that text.
enum class UpscaleReason {
    none,
    notPrepared,
    notBuilt,
    backendUnavailable,
    filesMissing,
    signatureRejected,
    versionRejected,
    identityMissing,
    startupTooLate,
    driverUnsupported,
    hardwareUnsupported,
    providerUnknown,
    providerSelected,
    viewLimit,
    sessionMismatch,
    noPresentChain,
    programMissing,
    limits,
    viewSizeUnsupported,
    memoryBudget,
    memoryRefused,
    evaluationFailed,
    deviceLost,
    projectionUnsupported,
    jitterDisabled,
    samplingUnsupported,
    combinationUnsupported,
    thinForegroundUnsupported,
    requiresNativeSize,
    inspection,
    historyUnavailable,
};

// Built-in FSR storage formats. Narrow needs texture-formats-tier1 on WebGPU;
// wide uses core storage formats. none means no portable FSR allocation.
enum class UpscaleFormatTier { none, narrow, wide };

// One queried mode, indexed by UpscaleMode (including off) in availability.modes.
// Dimensions are pixels. estimatedBytes includes provider/bridge resources when
// known, zero means unreported. Eligibility never guarantees later allocation.
struct UpscaleModeSupport {
    bool available = false;
    UpscaleReason reason = UpscaleReason::notPrepared;
    unsigned width = 0, height = 0;
    std::uint64_t estimatedBytes = 0;
};

// Owned snapshot, valid after a later query or resize. All six modes are queried
// without switching/evaluating the provider, including while prepared-off.
// Refresh after a device/size/files generation changes or a real failure.
struct UpscaleAvailability {
    bool available = false;
    UpscaleReason reason = UpscaleReason::notPrepared;
    std::string detail;
    std::string providerVersion;
    UpscaleActive provider = UpscaleActive::off;
    std::array<UpscaleModeSupport, 6> modes{};
};

struct UpscaleSupport {
    UpscaleAvailability dlss, fsrRuntime, fsr, temporal;
};

// Owned value for the last completed draw of one view, never a borrowed GPU
// object. Before the first completed draw active is off and dimensions are zero.
// Each target generation has its own state/history/exposure; replacing targets
// invalidates removed target states. State reads perform no GPU synchronization.
// requested/support/preparing describe the current edit. When heldLastPicture is
// true, reason/detail describe the refused replacement; active and sizes still
// describe the retained completed picture.
struct UpscaleState {
    Upscale requested{};
    UpscaleActive active = UpscaleActive::off;
    UpscaleReason reason = UpscaleReason::none;
    std::string detail;
    UpscaleSupport support{};
    unsigned width = 0, height = 0;             // Actual scene viewport, in pixels.
    unsigned outputWidth = 0, outputHeight = 0; // Reconstructed picture before HUD.
    unsigned sceneSamples = 0, requestedSamples = 0;
    UpscaleFormatTier formatTier = UpscaleFormatTier::none;
    std::uint64_t historyFrames = 0; // Successfully submitted frames since reset.
    bool reset = false;            // Last completed draw started a fresh history.
    bool preparing = false;        // A replacement is not ready to draw yet.
    bool heldLastPicture = false;  // A completed picture was retained during a change.
    std::uint64_t gpuBytes = 0;     // Accounted live allocations; includes retiring ones.
    std::string providerVersion;   // Exact queried version, or built-in algorithm version.
};

} // namespace raysynapse::gpu
