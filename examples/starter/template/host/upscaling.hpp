#pragma once
// Player-facing wording shared by the starter and the model viewer. The renderer owns selection.
#include <raysynapse/device/upscaling.hpp>

#include <array>
#include <string>
#include <string_view>
#include <span>

namespace host::upscaling {
inline constexpr std::array modes{"Off", "Native anti-aliasing", "Quality", "Balanced", "Performance", "Ultra Performance"};
inline constexpr std::array techniques{"Automatic", "NVIDIA DLSS", "AMD runtime", "Built-in FSR", "Temporal reconstruction"};
// Only choices shipped in this player belong here. Their visibility still comes from support.
inline constexpr std::array menuTechniques{raysynapse::gpu::UpscaleTechnique::automatic,
    raysynapse::gpu::UpscaleTechnique::dlss, raysynapse::gpu::UpscaleTechnique::fsrRuntime,
    raysynapse::gpu::UpscaleTechnique::fsr, raysynapse::gpu::UpscaleTechnique::temporal};
inline bool offered(raysynapse::gpu::UpscaleTechnique choice, const raysynapse::gpu::UpscaleSupport& support) {
    using enum raysynapse::gpu::UpscaleTechnique;
    const raysynapse::gpu::UpscaleAvailability* entry = nullptr;
    switch (choice) {
    case automatic: return true;
    case dlss: entry = &support.dlss; break;
    case fsrRuntime: entry = &support.fsrRuntime; break;
    case fsr: entry = &support.fsr; break;
    case temporal: entry = &support.temporal; break;
    }
    if (!entry || entry->reason == raysynapse::gpu::UpscaleReason::backendUnavailable ||
        entry->reason == raysynapse::gpu::UpscaleReason::notBuilt)
        return false;
    if ((choice == dlss || choice == fsrRuntime) && entry->reason == raysynapse::gpu::UpscaleReason::notPrepared)
        return false;
    return true;
}
inline unsigned techniqueMask(const raysynapse::gpu::UpscaleSupport& support,
                              std::span<const raysynapse::gpu::UpscaleTechnique> choices = menuTechniques) {
    unsigned mask = 0;
    for (auto choice : choices) if (offered(choice, support)) mask |= 1u << unsigned(choice);
    return mask;
}
inline constexpr auto changeFailed = "Could not change upscaling. Choose another mode or reload the player.";
inline const char* active(raysynapse::gpu::UpscaleActive value) {
    using enum raysynapse::gpu::UpscaleActive;
    switch (value) {
    case off: return "Off";
    case dlss: return "NVIDIA DLSS";
    case fsr4: return "AMD FSR 4";
    case fsr31Runtime: return "AMD FSR 3.1 runtime";
    case fsr31: return "Built-in FSR 3.1";
    case temporal: return "Temporal reconstruction";
    case stock: return "Original rendering";
    case single: return "Spatial enlargement";
    }
    return "Unknown technique";
}
inline const char* reason(raysynapse::gpu::UpscaleReason value) {
    using enum raysynapse::gpu::UpscaleReason;
    switch (value) {
    case none: return "No fallback needed";
    case notPrepared: return "Upscaling was not prepared";
    case notBuilt: return "This build has no support for that technique";
    case backendUnavailable: return "This rendering backend cannot run that technique";
    case filesMissing: return "The game's runtime files are missing";
    case signatureRejected: return "A runtime file's signature was rejected";
    case versionRejected: return "A runtime file's version was rejected";
    case identityMissing: return "The game's NVIDIA identity is missing";
    case startupTooLate: return "NVIDIA support needed to start before graphics";
    case driverUnsupported: return "The graphics driver cannot run that technique";
    case hardwareUnsupported: return "The graphics card cannot run that technique";
    case providerUnknown: return "The runtime reported an unknown technique";
    case providerSelected: return "The runtime selected its supported technique";
    case viewLimit: return "That technique has no free view slot";
    case sessionMismatch: return "That technique belongs to another graphics session";
    case noPresentChain: return "That technique needs a window presentation chain";
    case programMissing: return "An upscaling shader is missing";
    case limits: return "The graphics device has insufficient limits";
    case viewSizeUnsupported: return "That technique cannot draw this picture size";
    case memoryBudget: return "That technique exceeds the memory budget";
    case memoryRefused: return "The graphics device refused memory";
    case evaluationFailed: return "That technique failed while drawing";
    case deviceLost: return "The graphics device was lost";
    case projectionUnsupported: return "That technique needs a perspective camera";
    case jitterDisabled: return "The camera has temporal sampling disabled";
    case samplingUnsupported: return "This sampling mode cannot use that technique";
    case combinationUnsupported: return "These effects need another rendering technique";
    case thinForegroundUnsupported: return "Thin foreground needs another rendering technique";
    case requiresNativeSize: return "This view needs full resolution";
    case inspection: return "Inspection needs the original rendering path";
    case historyUnavailable: return "Previous frames are unavailable";
    }
    return "Unknown fallback reason";
}
inline bool matches(raysynapse::gpu::UpscaleTechnique requested, raysynapse::gpu::UpscaleActive actual) {
    using enum raysynapse::gpu::UpscaleTechnique;
    using A = raysynapse::gpu::UpscaleActive;
    switch (requested) {
    case automatic: return true;
    case dlss: return actual == A::dlss;
    case fsrRuntime: return actual == A::fsr4 || actual == A::fsr31Runtime;
    case fsr: return actual == A::fsr31;
    case temporal: return actual == A::temporal;
    }
    return false;
}
inline std::string summary(const raysynapse::gpu::UpscaleState& state) {
    if (state.requested.mode == raysynapse::gpu::UpscaleMode::off) return "Off";
    std::string text = active(state.active);
    if (state.width && state.height && state.outputWidth && state.outputHeight)
        text += ", " + std::to_string(state.width) + " x " + std::to_string(state.height) + " to " +
                std::to_string(state.outputWidth) + " x " + std::to_string(state.outputHeight);
    if (!matches(state.requested.technique, state.active) && state.reason != raysynapse::gpu::UpscaleReason::none &&
        unsigned(state.requested.technique) < techniques.size()) {
        text += ". ";
        text += techniques[unsigned(state.requested.technique)];
        text += " is not available here: ";
        text += reason(state.reason);
    }
    if (state.heldLastPicture) text += ". Keeping the last picture while the change finishes";
    else if (state.preparing) text += ". Preparing the change";
    return text;
}
} // namespace host::upscaling
