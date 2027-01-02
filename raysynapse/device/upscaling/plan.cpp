// Ratio/jitter helpers derived from AMD FidelityFX SDK 2.4.0 (7539ae8b).
// Copyright (C) 2026 Advanced Micro Devices, Inc.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

#include "plan.hpp"
#include "fsr31.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace raysynapse::gpu::upscaling {
namespace {
constexpr std::array ratios{1.f, 1.f, 1.5f, 1.7f, 2.f, 3.f};
constexpr unsigned maxPhaseCount = 8 * (maxOutputEdge / minRenderEdge) * (maxOutputEdge / minRenderEdge);

void validateOutput(Extent e) {
    if ((!e.width != !e.height) || e.width > maxOutputEdge || e.height > maxOutputEdge)
        throw std::invalid_argument("Upscale.output must be empty or 1 to 16384 pixels per axis");
}
void validatePair(Extent render, Extent output) {
    validateOutput(output);
    if (!render.width || !render.height || render.width > output.width || render.height > output.height)
        throw std::invalid_argument("Upscale.render must be nonempty and no larger than output");
}
void validateWidths(unsigned render, unsigned output) {
    if (!render || render > output || output > maxOutputEdge)
        throw std::invalid_argument("Upscale.renderWidth must be 1 to outputWidth (at most 16384)");
}
void validateTier(UpscaleFormatTier tier) {
    if (tier != UpscaleFormatTier::narrow && tier != UpscaleFormatTier::wide)
        throw std::invalid_argument("Upscale.formatTier must be narrow or wide");
}
unsigned modeIndex(UpscaleMode mode) {
    const auto index = static_cast<unsigned>(mode);
    if (index >= ratios.size())
        throw std::invalid_argument("Upscale.mode is invalid");
    return index;
}
std::uint64_t area(Extent e) { return std::uint64_t(e.width) * e.height; }
float halton(unsigned i, unsigned base) {
    float f = 1, result = 0;
    // At most 32 digits of an unsigned index; AMD's arithmetic/order is unchanged.
    for (unsigned digit = 0; digit < 32 && i; ++digit) {
        f /= float(base);
        result += f * float(i % base);
        i /= base;
    }
    return result;
}
UpscaleReason unavailable(const UpscaleAvailability& a, unsigned mode) {
    if (!a.available)
        return a.reason == UpscaleReason::none ? UpscaleReason::hardwareUnsupported : a.reason;
    if (!a.modes[mode].available)
        return a.modes[mode].reason == UpscaleReason::none ? UpscaleReason::viewSizeUnsupported : a.modes[mode].reason;
    return UpscaleReason::none;
}
void reject(Choice& c, UpscaleTechnique technique, UpscaleReason reason) {
    if (c.reason == UpscaleReason::none)
        c.reason = reason;
    if (c.rejectionCount < c.rejected.size())
        c.rejected[c.rejectionCount++] = {technique, reason};
}
} // namespace

void validate(Upscale request) {
    (void)modeIndex(request.mode);
    switch (request.technique) {
    case UpscaleTechnique::automatic:
    case UpscaleTechnique::dlss:
    case UpscaleTechnique::fsrRuntime:
    case UpscaleTechnique::fsr:
    case UpscaleTechnique::temporal: return;
    }
    throw std::invalid_argument("Upscale.technique is invalid");
}

Extent renderSize(Extent output, UpscaleMode mode) {
    validateOutput(output);
    const auto ratio = ratios[modeIndex(mode)];
    if (!output.width)
        return {};
    // AMD fsr3/internal/ffx_fsr3upscaler.cpp:1351–1393: FP32 division + truncation.
    // The one-pixel minimum applies to very small views, which use the spatial fallback.
    return {std::max(1u, unsigned(float(output.width) / ratio)),
            std::max(1u, unsigned(float(output.height) / ratio))};
}
bool fsrSize(Extent render, Extent output) noexcept {
    return render.width >= minRenderEdge && render.height >= minRenderEdge &&
           output.width >= render.width && output.height >= render.height &&
           output.width <= maxOutputEdge && output.height <= maxOutputEdge;
}
unsigned jitterPhaseCount(unsigned renderWidth, unsigned outputWidth) {
    validateWidths(renderWidth, outputWidth);
    if (renderWidth < minRenderEdge)
        throw std::invalid_argument("Upscale.jitter renderWidth must be at least 64 pixels");
    // AMD ffx_fsr3upscaler.cpp:1396–1400; floor, not the guide's ceil.
    const float ratio = float(outputWidth) / float(renderWidth);
    return unsigned(8.f * std::pow(ratio, 2.f));
}
unsigned advancePhaseCount(unsigned current, unsigned target, bool reset) {
    if (!target || target > maxPhaseCount || current > maxPhaseCount)
        throw std::invalid_argument("Upscale.jitterPhaseCount is outside its supported range");
    // AMD ffx_fsr3upscaler.cpp:1012–1024. This is the history constant; the
    // caller's Halton sequence uses the current target length, as AMD's helper does.
    if (reset || !current)
        return target;
    return current < target ? current + 1 : current > target ? current - 1 : current;
}
std::array<float, 2> jitter(std::uint64_t index, unsigned phaseCount) {
    if (!phaseCount || phaseCount > maxPhaseCount)
        throw std::invalid_argument("Upscale.jitterPhaseCount must be 1 to 524288");
    const auto i = unsigned(index % phaseCount) + 1;
    return {halton(i, 2) - .5f, halton(i, 3) - .5f};
}
unsigned reductionMipCount(Extent render) {
    validatePair(render, render);
    // AMD gpu/spd/ffx_spd.h:67–69: min(floor(log2(max axis)), 12).
    return unsigned(std::min(int(std::bit_width(std::max(render.width, render.height))) - 1, 12));
}
float detailBias(unsigned renderWidth, unsigned outputWidth) {
    validateWidths(renderWidth, outputWidth);
    // AMD docs/techniques/super-resolution-upscaler.md:285–291, camera textures only.
    return std::log2(float(renderWidth) / float(outputWidth)) - 1.f;
}
float frameSeconds(float milliseconds) {
    if (!std::isfinite(milliseconds))
        throw std::invalid_argument("Upscale.frameTimeMilliseconds must be finite");
    return std::clamp(milliseconds / 1000.f, 0.f, 1.f);
}

Memory memory(Extent render, Extent output, UpscaleFormatTier tier, bool snapshot, bool motionCopy) {
    validatePair(render, output);
    validateTier(tier);
    // All products are uint64_t; the validated <=16384 axes keep sums below 2^36.
    // AMD resources: ffx_fsr3upscaler.cpp:518–577. Differences: 3 live shading
    // mips, separate SPD summary, atomic depth buffer, packed byte locks.
    const auto r = area(render), d = area(output);
    const auto q = [render](unsigned n) {
        return std::uint64_t(std::max(1u, render.width / n)) * std::max(1u, render.height / n);
    };
    const bool narrow = tier == UpscaleFormatTier::narrow;
    Memory result;
    result.internalBytes = (narrow ? 40 : 68) * r + (narrow ? 7 : 20) * q(2) +
                           (narrow ? 4 : 8) * (q(4) + q(8) + q(64)) + 16 * d + 4 * ((d + 3) / 4) + 1024;
    // Borrow existing scene motion; the RG8 mask keeps the scene attachment's
    // full D extent so reactive/transparency sampling shares its coordinates.
    result.bridgeBytes = 8 * r + (snapshot ? 8 * r : 0) + (motionCopy ? 4 * r : 0) + 10 * d;
    result.totalBytes = result.internalBytes + result.bridgeBytes;
    return result;
}
std::optional<LimitFailure> portableLimit(Extent render, Extent output, UpscaleFormatTier tier, const Limits& l) noexcept {
    if (tier != UpscaleFormatTier::narrow && tier != UpscaleFormatTier::wide)
        return LimitFailure{"portable FSR format tier", 0, 1, " supported tier (narrow or wide)"};
    const auto buffer = 4 * std::max(area(render), (area(output) + 3) / 4);
    const LimitFailure checks[]{
        {"maxSampledTexturesPerShaderStage", l.sampledTextures, 8, ""},
        {"maxStorageTexturesPerShaderStage", l.storageTextures, 4, ""},
        {"maxStorageBuffersPerShaderStage", l.storageBuffers, 2, ""},
        {"maxUniformBuffersPerShaderStage", l.uniformBuffers, 2, ""},
        {"maxSamplersPerShaderStage", l.samplers, 1, ""},
        {"maxBindGroups", l.bindGroups, 3, ""},
        {"maxComputeInvocationsPerWorkgroup", l.invocations, 256, ""},
        {"maxComputeWorkgroupSizeX", l.workgroupSizeX, 256, ""},
        {"maxComputeWorkgroupStorageSize", l.workgroupStorage, 4096, " bytes"},
        {"maxTextureDimension2D", l.textureDimension2D, std::max(output.width, output.height), " pixels"},
        {"maxStorageBufferBindingSize", l.storageBindingBytes, buffer, " bytes"},
        {"maxBufferSize", l.bufferBytes, buffer, " bytes"}};
    for (const auto& limit : checks)
        if (limit.enabled < limit.required) return limit;
    return std::nullopt;
}
std::string limitDetail(const LimitFailure& limit, Extent render, Extent output) {
    return "Render " + std::to_string(render.width) + "x" + std::to_string(render.height) +
           ", output " + std::to_string(output.width) + "x" + std::to_string(output.height) + ": " +
           std::string(limit.name) + " is " + std::to_string(limit.enabled) + std::string(limit.unit) +
           "; requires " + std::to_string(limit.required) + std::string(limit.unit);
}
std::string portableDetail(Extent render, Extent output, UpscaleFormatTier tier, const Limits& limits) {
    const auto failed = portableLimit(render, output, tier, limits);
    return failed ? limitDetail(*failed, render, output) : std::string{};
}
std::string budgetDetail(std::string_view owner, std::uint64_t required, std::uint64_t available) {
    return std::string(owner) + " requires " + std::to_string(required) +
           " bytes; the available memory budget is " + std::to_string(available) + " bytes";
}
UpscaleReason portableReason(Extent render, Extent output, UpscaleFormatTier tier, const Limits& l) noexcept {
    if (!fsrSize(render, output))
        return UpscaleReason::viewSizeUnsupported;
    return portableLimit(render, output, tier, l) ? UpscaleReason::limits : UpscaleReason::none;
}
UpscaleAvailability portableSupport(Extent output, UpscaleFormatTier tier, const Limits& limits,
                                     bool prepared, bool snapshot, std::uint64_t budget) {
    validateOutput(output);
    UpscaleAvailability a;
    a.provider = UpscaleActive::fsr31;
    a.providerVersion = fsr31::version;
    if (!prepared)
        return a;
    if (tier != UpscaleFormatTier::none)
        validateTier(tier); // none is a hardware refusal, an unknown enum is a caller error.
    a.reason = UpscaleReason::viewSizeUnsupported;
    a.modes[0] = {true, UpscaleReason::none, output.width, output.height, 0};
    for (unsigned i = 1; i < a.modes.size(); ++i) {
        const auto render = renderSize(output, static_cast<UpscaleMode>(i));
        auto& m = a.modes[i];
        m.width = render.width;
        m.height = render.height;
        m.reason = portableReason(render, output, tier, limits);
        if (m.reason == UpscaleReason::none) {
            m.estimatedBytes = memory(render, output, tier, snapshot).totalBytes;
            if (m.estimatedBytes > budget)
                m.reason = UpscaleReason::memoryBudget;
        }
        m.available = m.reason == UpscaleReason::none;
        a.available |= m.available;
        if (!a.available && i == 1)
            a.reason = m.reason;
    }
    if (a.available)
        a.reason = UpscaleReason::none;
    else if (a.reason == UpscaleReason::limits)
        a.detail = portableDetail(output, output, tier, limits);
    else if (a.reason == UpscaleReason::memoryBudget)
        a.detail = budgetDetail("FSR native", a.modes[1].estimatedBytes, budget);
    return a;
}

Extent temporalSize(Extent output, TemporalSize scale) {
    validateOutput(output);
    unsigned percent;
    switch (scale) {
    case TemporalSize::native: percent = 100; break;
    case TemporalSize::percent67: percent = 67; break;
    case TemporalSize::percent50: percent = 50; break;
    default: throw std::invalid_argument("Upscale.temporalSize is invalid");
    }
    // Rounded up like detail::temporalViewport, unlike FSR.
    return {unsigned((std::uint64_t(output.width) * percent + 99) / 100),
            unsigned((std::uint64_t(output.height) * percent + 99) / 100)};
}

TemporalSize temporalFor(UpscaleMode mode) {
    const auto index = modeIndex(mode);
    return index <= modeIndex(UpscaleMode::native)     ? TemporalSize::native
           : index <= modeIndex(UpscaleMode::balanced) ? TemporalSize::percent67
                                                       : TemporalSize::percent50;
}
UpscaleAvailability temporalSupport(Extent output, UpscaleReason reason) {
    UpscaleAvailability a;
    a.provider = UpscaleActive::temporal;
    a.available = reason == UpscaleReason::none;
    a.reason = reason;
    for (unsigned i = 0; i < a.modes.size(); ++i) {
        const auto size = temporalSize(output, temporalFor(static_cast<UpscaleMode>(i)));
        a.modes[i] = {a.available, reason, size.width, size.height, 0};
    }
    return a;
}
void decline(UpscaleAvailability& technique, UpscaleReason reason, std::string detail) {
    technique.available = false;
    technique.reason = reason;
    technique.detail = std::move(detail);
    for (auto& mode : technique.modes)
        mode.reason = reason;
}

Choice choose(const PlanInput& in, const UpscaleSupport& support) {
    validateOutput(in.output);
    if (in.request)
        validate(*in.request);
    if ((in.requestedSamples != 1 && in.requestedSamples != 4) || (in.offSamples != 1 && in.offSamples != 4))
        throw std::invalid_argument("Upscale.sceneSamples must be 1 or 4");
    Choice c;
    c.output = in.output;
    c.requestedSamples = in.requestedSamples;
    c.sceneSamples = in.offSamples;
    if (in.deviceLost) {
        c.reason = UpscaleReason::deviceLost;
        return c;
    }
    if (!in.output.width)
        return c;
    c.draw = true;
    if (!in.request || in.request->mode == UpscaleMode::off) {
        c.restoreOffProfile = true;
        c.render = in.output; // Saved off profile may supply its own temporal viewport at integration.
        return c;
    }
    if (!in.photometric) {
        c.active = UpscaleActive::single;
        c.render = in.output;
        c.reason = UpscaleReason::combinationUnsupported;
        return c;
    }
    const auto wish = *in.request;
    const auto mode = modeIndex(wish.mode);
    const auto asked = renderSize(in.output, wish.mode);
    c.render = asked;
    c.sceneSamples = 1;
    if (in.requiresNativeSize) {
        c.render = in.output;
        c.active = UpscaleActive::single;
        c.reason = UpscaleReason::requiresNativeSize;
        return c;
    }
    const unsigned start = wish.technique == UpscaleTechnique::fsrRuntime ? 1 :
                           wish.technique == UpscaleTechnique::fsr ? 2 :
                           wish.technique == UpscaleTechnique::temporal ? 3 : 0;
    const bool canSR = in.allowSuperResolution && in.jitterEnabled && in.temporalSampling;
    if (!in.temporalSampling)
        c.reason = UpscaleReason::samplingUnsupported;
    else if (!in.jitterEnabled)
        c.reason = UpscaleReason::jitterDisabled;
    else if (!in.allowSuperResolution && start != 3)
        c.reason = in.combinationReason;

    constexpr std::array techniques{UpscaleTechnique::dlss, UpscaleTechnique::fsrRuntime, UpscaleTechnique::fsr};
    const std::array available{&support.dlss, &support.fsrRuntime, &support.fsr};
    for (unsigned i = start; canSR && i < techniques.size(); ++i) {
        const auto& a = *available[i];
        auto reason = in.refused[i] == UpscaleReason::none ? unavailable(a, mode) : in.refused[i];
        Extent render{a.modes[mode].width, a.modes[mode].height};
        auto bytes = a.modes[mode].estimatedBytes;
        const bool providerPending = i == 1 && a.provider == UpscaleActive::off &&
                                     a.reason == UpscaleReason::providerSelected;
        if (reason == UpscaleReason::none) {
            if (!render.width || !render.height || render.width > in.output.width || render.height > in.output.height)
                reason = UpscaleReason::viewSizeUnsupported;
            else if ((i == 0 && a.provider != UpscaleActive::dlss) ||
                     (i == 1 && !providerPending && a.provider != UpscaleActive::fsr4 && a.provider != UpscaleActive::fsr31Runtime) ||
                     (i == 2 && a.provider != UpscaleActive::fsr31))
                reason = UpscaleReason::providerUnknown;
        }
        if (i == 2 && reason == UpscaleReason::none) {
            render = asked;
            reason = portableReason(render, in.output, in.tier, in.limits);
            if (reason == UpscaleReason::none) {
                bytes = memory(render, in.output, in.tier, in.compositeSnapshot).totalBytes;
            }
        }
        if (reason == UpscaleReason::none && bytes > in.availableBytes)
            reason = UpscaleReason::memoryBudget;
        if (reason != UpscaleReason::none) {
            if (wish.technique != UpscaleTechnique::automatic ||
                (reason != UpscaleReason::backendUnavailable && reason != UpscaleReason::notBuilt &&
                 !(i < 2 && reason == UpscaleReason::notPrepared)))
                reject(c, techniques[i], reason);
            continue;
        }
        c.active = a.provider;
        c.providerPending = providerPending;
        c.draw = !providerPending;
        c.render = render;
        c.history = c.jitter = true;
        c.formatTier = i == 2 ? in.tier : UpscaleFormatTier::none;
        c.estimatedBytes = bytes;
        return c;
    }

    // Small fixed list, with reduced alternatives before native. Native is not
    // attempted for a reduced wish: memory refusal must not silently increase
    // scene shading to full size. The last spatial route always keeps `asked`.
    const auto first = unsigned(temporalFor(wish.mode));
    const auto order = first ? std::array{first, 3 - first, 3u} : std::array{0u, 1u, 2u};
    UpscaleReason temporalRefusal = UpscaleReason::historyUnavailable;
    bool rejectedTemporalSize = false;
    if (in.allowTemporal && in.temporalSampling && in.jitterEnabled) {
        for (auto index : order) {
            if (index >= in.temporal.size())
                continue;
            const auto& p = in.temporal[index];
            if (p.prepared && p.compatible && p.history) {
                if (rejectedTemporalSize)
                    reject(c, UpscaleTechnique::temporal, temporalRefusal);
                c.active = UpscaleActive::temporal;
                c.temporal = static_cast<TemporalSize>(index);
                c.render = temporalSize(in.output, c.temporal);
                c.history = c.jitter = true;
                return c;
            }
            if (!rejectedTemporalSize && p.reason != UpscaleReason::none)
                temporalRefusal = p.reason;
            rejectedTemporalSize = true;
        }
    } else {
        temporalRefusal = !in.temporalSampling ? UpscaleReason::samplingUnsupported :
                          !in.jitterEnabled ? UpscaleReason::jitterDisabled : in.combinationReason;
    }
    reject(c, UpscaleTechnique::temporal, temporalRefusal);
    c.active = UpscaleActive::single;
    c.render = asked;
    // Zero jitter/feedback must be selected BEFORE scene preparation.
    c.history = c.jitter = false;
    return c;
}

bool canRestoreTemporal(const PlanInput& in) noexcept {
    if (!in.request || in.request->mode == UpscaleMode::off || in.requiresNativeSize ||
        !in.allowTemporal || !in.temporalSampling || !in.jitterEnabled)
        return false;
    const unsigned first = in.request->mode == UpscaleMode::native ? 0 : 1;
    return std::any_of(in.temporal.begin() + first, in.temporal.end(),
                       [](const TemporalPath& path) { return path.prepared && path.compatible; });
}

std::string choiceDetail(const PlanInput& in, const Choice& choice, const UpscaleSupport& support) {
    if (choice.reason == UpscaleReason::none || !in.request || in.request->mode == UpscaleMode::off)
        return {};
    if (!in.photometric && choice.reason == UpscaleReason::combinationUnsupported)
        return "Turn on Quality::photometric to use upscaling; this view keeps its existing renderer.";
    if (!in.allowSuperResolution && in.combinationDetail &&
        (choice.reason == in.combinationReason || choice.reason == UpscaleReason::requiresNativeSize))
        return in.combinationDetail;
    if (in.spatialNeedsDepth && choice.reason == UpscaleReason::requiresNativeSize)
        return "Rain, snow, outlines, debug drawing, layered focus and marked thin lines need full-size colour and physical depth when FSR cannot draw; this view keeps the existing resolve.";
    auto technique = in.request->technique;
    if (choice.rejectionCount) {
        if (choice.rejected[0].reason != choice.reason) return {};
        technique = choice.rejected[0].technique;
    }
    const unsigned index = technique == UpscaleTechnique::dlss ? 0 :
                           technique == UpscaleTechnique::fsrRuntime ? 1 :
                           technique == UpscaleTechnique::fsr ? 2 : 3;
    if (index == 3) return {};
    const std::array providers{&support.dlss, &support.fsrRuntime, &support.fsr};
    const auto& provider = *providers[index];
    const auto reason = choice.reason;
    if (in.refused[index] == reason && provider.reason == reason && !provider.detail.empty())
        return provider.detail;
    const auto render = renderSize(in.output, in.request->mode);
    if (index == 2 && reason == UpscaleReason::limits)
        return portableDetail(render, in.output, in.tier, in.limits);
    if (reason == UpscaleReason::memoryBudget) {
        auto required = provider.modes[modeIndex(in.request->mode)].estimatedBytes;
        if (index == 2 && portableReason(render, in.output, in.tier, in.limits) == UpscaleReason::none)
            required = memory(render, in.output, in.tier, in.compositeSnapshot).totalBytes;
        return budgetDetail(index == 0 ? "DLSS" : index == 1 ? "AMD runtime" : "FSR",
                            required, in.availableBytes);
    }
    if (provider.reason == reason && !provider.detail.empty()) return provider.detail;
    const std::string name = index == 0 ? "DLSS" : index == 1 ? "AMD runtime" : "FSR";
    switch (reason) {
    case UpscaleReason::backendUnavailable: return name + " is unavailable on this backend";
    case UpscaleReason::notBuilt: return name + " is not linked into this build";
    case UpscaleReason::notPrepared: return name + " preparation is not ready";
    case UpscaleReason::filesMissing: return name + " runtime files are missing";
    case UpscaleReason::memoryRefused: return "The graphics driver refused " + name + " resources";
    default: return {};
    }
}

bool needsReset(const HistoryStamp& a, const HistoryStamp& b) noexcept {
    return !a.valid || !b.valid || b.cut || b.skipped || a.active != b.active || a.mode != b.mode ||
           a.render != b.render || a.output != b.output || a.device != b.device || a.view != b.view ||
           a.provider != b.provider || a.frame == std::numeric_limits<std::uint64_t>::max() ||
           b.frame != a.frame + 1 || !std::isfinite(a.seconds) || !std::isfinite(b.seconds) || b.seconds < a.seconds;
}

PendingDecision choosePending(const PendingTransition& in) noexcept {
    PendingDecision decision;
    if (in.hasPicture) {
        if (in.currentAvailable) {
            switch (in.current) {
            case UpscaleActive::off: decision.action = PendingAction::keepOff; return decision;
            case UpscaleActive::temporal: decision.action = PendingAction::keepTemporal; return decision;
            case UpscaleActive::fsr31:
            case UpscaleActive::dlss:
            case UpscaleActive::fsr4:
            case UpscaleActive::fsr31Runtime: decision.action = PendingAction::keepFsr; return decision;
            case UpscaleActive::stock:
            case UpscaleActive::single: decision.action = PendingAction::keepSingle; return decision;
            }
        }
        if (in.cameraWaiting) {
            if (in.spatialReady) { decision.action = PendingAction::keepSingle; return decision; }
            if (in.temporalPrepared && in.temporalHistoryReady) { decision.action = PendingAction::keepTemporal; return decision; }
            if (in.offHistoryReady) { decision.action = PendingAction::keepOff; return decision; }
        }
        decision.action = PendingAction::hold;
        decision.heldLastPicture = true;
        return decision;
    }
    // No completed picture yet: draw prepared temporal reconstruction if available,
    // otherwise the off path, without jumping through a third technique.
    const bool srTarget = in.target == UpscaleActive::fsr31 || in.target == UpscaleActive::dlss ||
                          in.target == UpscaleActive::fsr4 || in.target == UpscaleActive::fsr31Runtime;
    if (srTarget) {
        if (in.temporalPrepared) {
            decision.action = in.temporalHistoryReady ? PendingAction::keepTemporal : PendingAction::hold;
            return decision;
        }
        decision.action = in.offHistoryReady ? PendingAction::keepOff : PendingAction::hold;
        return decision;
    }
    if (in.target == UpscaleActive::temporal) {
        decision.action = in.temporalHistoryReady ? PendingAction::keepTemporal : PendingAction::hold;
        return decision;
    }
    if (in.target == UpscaleActive::off) {
        decision.action = in.offHistoryReady ? PendingAction::keepOff : PendingAction::hold;
        return decision;
    }
    if (in.target == UpscaleActive::single && in.spatialReady) {
        decision.action = PendingAction::keepSingle;
        return decision;
    }
    decision.action = in.offHistoryReady ? PendingAction::keepOff : PendingAction::hold;
    return decision;
}

} // namespace raysynapse::gpu::upscaling
