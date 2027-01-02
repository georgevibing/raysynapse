#pragma once

#include "../upscaling.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace raysynapse::gpu::upscaling {

// Pure CPU planning: no device, global state, clock or filesystem. Only the
// owned support/detail strings allocate; numeric selection does not.
struct Extent {
    unsigned width = 0, height = 0;
    bool operator==(const Extent&) const = default;
};
// Host validation ceiling, not an FSR limit. Actual enabled-device limits and
// the view budget determine which sizes can draw.
inline constexpr unsigned minRenderEdge = 64, maxOutputEdge = 16384;
inline constexpr std::uint64_t mib = 1024 * 1024;
// Memory for one upscaled view and for all of them together where the driver does not report free memory. See
// UpscalePolicy::replacementRoom for the other devices.
inline constexpr std::uint64_t viewBudget = 768 * mib, combinedBudget = 1024 * mib;

void validate(Upscale request); // Invalid enum -> invalid_argument; never changes caller state.
// Empty means both dimensions zero. A partially empty or >16384 view is invalid.
// off returns output. Tiny positive results clamp to one for the spatial route.
[[nodiscard]] Extent renderSize(Extent output, UpscaleMode mode);
[[nodiscard]] bool fsrSize(Extent render, Extent output) noexcept;
[[nodiscard]] unsigned jitterPhaseCount(unsigned renderWidth, unsigned outputWidth);
// AMD's stored phase count moves by one towards target; reset/zero initializes.
[[nodiscard]] unsigned advancePhaseCount(unsigned current, unsigned target, bool reset);
// Pixel offsets: Halton(2,3)-0.5. index is this view's frame sequence, not a clock.
[[nodiscard]] std::array<float, 2> jitter(std::uint64_t index, unsigned phaseCount);
// AMD SPD stops after twelve reductions even for a larger input.
[[nodiscard]] unsigned reductionMipCount(Extent render);
[[nodiscard]] float detailBias(unsigned renderWidth, unsigned outputWidth);
[[nodiscard]] float frameSeconds(float milliseconds); // Finite milliseconds, clamped to [0,1] seconds.

struct Memory {
    std::uint64_t internalBytes = 0, bridgeBytes = 0, totalBytes = 0;
};
// Logical payload, not driver-private/aligned allocation size. Includes both
// histories, packed byte locks, 1KiB small state, one D-sized RG8 mask and result.
// Snapshot is 8R, only for blended/composited content. vendorMotionCopy adds 4R
// only for a native vendor refusing the existing RGBA16F motion format.
[[nodiscard]] Memory memory(Extent render, Extent output, UpscaleFormatTier tier,
                            bool compositeSnapshot = true, bool vendorMotionCopy = false);

struct Limits {
    unsigned sampledTextures = 16, storageTextures = 4, storageBuffers = 8;
    unsigned uniformBuffers = 12, samplers = 16, bindGroups = 4;
    unsigned invocations = 256, workgroupSizeX = 256, workgroupStorage = 16384;
    unsigned textureDimension2D = 8192;
    std::uint64_t storageBindingBytes = 128 * mib, bufferBytes = 256 * mib;
};
struct LimitFailure {
    std::string_view name;
    std::uint64_t enabled = 0, required = 0;
    std::string_view unit;
};
[[nodiscard]] std::optional<LimitFailure> portableLimit(Extent render, Extent output, UpscaleFormatTier tier,
                                                       const Limits& limits) noexcept;
[[nodiscard]] std::string limitDetail(const LimitFailure& limit, Extent render, Extent output);
[[nodiscard]] std::string portableDetail(Extent render, Extent output, UpscaleFormatTier tier, const Limits& limits);
[[nodiscard]] std::string budgetDetail(std::string_view owner, std::uint64_t required, std::uint64_t available);
// Uses actual enabled-device limits/tier, not adapter advertisement. Does not
// allocate or infer vendor support from the platform/GPU name.
[[nodiscard]] UpscaleReason portableReason(Extent render, Extent output, UpscaleFormatTier tier,
                                           const Limits& limits) noexcept;
// The same for every mode. One that needs more than `budget` bytes is unavailable.
[[nodiscard]] UpscaleAvailability portableSupport(Extent output, UpscaleFormatTier tier,
                                                 const Limits& limits, bool prepared = true,
                                                 bool compositeSnapshot = true, std::uint64_t budget = viewBudget);

// The scene sizes of the temporal technique, in the order of TemporalScale from
// native on. Pipeline draws at these sizes, and support reports the same ones.
enum class TemporalSize { native, percent67, percent50 };
struct TemporalPath {
    bool prepared = false, compatible = false, history = false;
    UpscaleReason reason = UpscaleReason::historyUnavailable;
};
[[nodiscard]] Extent temporalSize(Extent output, TemporalSize scale);
// The size that choose() tries first for a mode.
[[nodiscard]] TemporalSize temporalFor(UpscaleMode mode);
[[nodiscard]] UpscaleAvailability temporalSupport(Extent output, UpscaleReason reason = UpscaleReason::none);
// All modes of a technique that this backend, build or setup does not offer.
void decline(UpscaleAvailability& technique, UpscaleReason reason, std::string detail = {});

struct PlanInput {
    std::optional<Upscale> request{};
    Extent output{};
    UpscaleFormatTier tier = UpscaleFormatTier::wide;
    Limits limits{};
    unsigned requestedSamples = 1, offSamples = 1; // Caller-normalized prepared profiles.
    bool photometric = true;
    bool jitterEnabled = true, temporalSampling = true;
    bool allowSuperResolution = true, allowTemporal = true, requiresNativeSize = false;
    bool deviceLost = false, compositeSnapshot = true;
    UpscaleReason combinationReason = UpscaleReason::combinationUnsupported;
    const char* combinationDetail = nullptr; // Static explanation of the effect needing the stock path.
    bool spatialNeedsDepth = false; // Later passes need output-size RGB and physical depth on a fallback too.
    std::array<TemporalPath, 3> temporal{};
    // A real allocation/dispatch failure overrides eligibility for this device
    // generation. Indices DLSS, AMD runtime, portable. No retry loop is implied.
    std::array<UpscaleReason, 3> refused{};
    // Memory that the view may use, with what it releases first. An allocation within it can still be refused.
    std::uint64_t availableBytes = viewBudget;
};

struct Rejection {
    UpscaleTechnique technique = UpscaleTechnique::automatic;
    UpscaleReason reason = UpscaleReason::none;
};
struct Choice {
    UpscaleActive active = UpscaleActive::off;
    UpscaleReason reason = UpscaleReason::none; // First refusal / frame-combination reason.
    Extent render{}, output{};
    unsigned sceneSamples = 1, requestedSamples = 1;
    UpscaleFormatTier formatTier = UpscaleFormatTier::none;
    bool draw = false, history = false, jitter = false, restoreOffProfile = false;
    bool providerPending = false; // AMD selects its actual provider only when a view context exists.
    TemporalSize temporal = TemporalSize::native;
    std::uint64_t estimatedBytes = 0;
    std::array<Rejection, 4> rejected{};
    unsigned rejectionCount = 0;
};
// All-technique support is queried separately and is never mutated by selection.
// Automatic skips backendUnavailable/notBuilt providers and unconfigured vendor
// slots (notPrepared) without recording a fallback refusal. Explicit requests
// retain those reasons; all real failures remain.
// No hardware refusal throws. Bad caller enums/dimensions/profile counts throw
// invalid_argument before producing a choice. Empty output schedules no work.
[[nodiscard]] Choice choose(const PlanInput& input, const UpscaleSupport& support);
// Whether an enabled request can use restored temporal detail. Existing history
// is not required, but a prepared compatible path at an allowed size is.
[[nodiscard]] bool canRestoreTemporal(const PlanInput& input) noexcept;
// Describes a named frame combination or the first provider refusal, never a
// later fallback's failure. Empty when the caller owns an unnamed stock reason.
[[nodiscard]] std::string choiceDetail(const PlanInput& input, const Choice& choice, const UpscaleSupport& support);

// Readiness is not pending work: an idle part may have no inputs and never
// become ready. Only the route wanted by the current request can wait for it.
enum class PreparationUse { idle, spatial, superResolution };
struct PreparationWork {
    bool enabled = false; // Request present and mode != off.
    PreparationUse use = PreparationUse::idle;
    bool partPending = false, cameraPending = false;
    // Real replacement jobs, also possible while restoring the off profile.
    // Clear these on completion, cancellation or terminal refusal.
    bool historyPending = false, rasterPending = false, targetsPending = false;
};
[[nodiscard]] constexpr bool isPreparing(const PreparationWork& work) noexcept {
    return work.historyPending || work.rasterPending || work.targetsPending ||
        (work.enabled && ((work.use != PreparationUse::idle && work.partPending) ||
                          (work.use == PreparationUse::superResolution && work.cameraPending)));
}

// While a requested mode or provider is preparing (notPrepared, never a terminal
// refusal), keep the currently drawing technique running at full rate, or start
// on prepared temporal reconstruction / off without jumping through a third technique.
enum class PendingAction { keepOff, keepTemporal, keepFsr, keepSingle, hold };
struct PendingTransition {
    bool hasPicture = false;
    UpscaleActive current = UpscaleActive::off;
    UpscaleActive target = UpscaleActive::off;
    bool currentAvailable = false;
    bool temporalPrepared = false;
    bool temporalHistoryReady = false;
    bool offHistoryReady = false;
    bool cameraWaiting = false; // A newly encountered camera compiles while FSR was active.
    bool spatialReady = false;
};
struct PendingDecision {
    PendingAction action = PendingAction::hold;
    bool preparing = true;
    bool heldLastPicture = false;
    UpscaleReason reason = UpscaleReason::notPrepared;
};
[[nodiscard]] PendingDecision choosePending(const PendingTransition& transition) noexcept;

// Compared only when a candidate is committed, so a failed replacement cannot
// destroy a good history. Frames count this view's draws, not window Presents.
struct HistoryStamp {
    UpscaleActive active = UpscaleActive::off;
    UpscaleMode mode = UpscaleMode::off;
    Extent render{}, output{};
    std::uint64_t device = 0, view = 0, provider = 0, frame = 0;
    double seconds = 0;
    bool valid = false, cut = false, skipped = false;
};
[[nodiscard]] bool needsReset(const HistoryStamp& previous, const HistoryStamp& next) noexcept;

} // namespace raysynapse::gpu::upscaling
