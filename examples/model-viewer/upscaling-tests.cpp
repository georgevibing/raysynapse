#include "../starter/template/host/upscaling.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace raysynapse::gpu;
using namespace host::upscaling;
void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}
void wording() {
    UpscaleState state;
    state.requested = {UpscaleMode::quality, UpscaleTechnique::automatic};
    state.active = UpscaleActive::fsr31;
    state.width = 1280; state.height = 720; state.outputWidth = 1920; state.outputHeight = 1080;
    state.reason = UpscaleReason::backendUnavailable;
    state.detail = "Missing shader /private/shaders/temporal-resolve-ps.wgsl";
    const std::string actual = "Built-in FSR 3.1, 1280 x 720 to 1920 x 1080";
    check(summary(state) == actual, "Automatic must report what draws without impossible-provider reasons or detail");
    state.requested.technique = UpscaleTechnique::fsr;
    check(summary(state) == actual, "A fulfilled explicit request must not show a fallback reason");
    state.requested.technique = UpscaleTechnique::dlss;
    check(summary(state) == actual + ". NVIDIA DLSS is not available here: This rendering backend cannot run that technique",
          "An explicit fallback must name the requested technique after the actual picture");
    state.active = UpscaleActive::temporal;
    state.reason = UpscaleReason::memoryRefused;
    check(summary(state).find("Temporal reconstruction, 1280 x 720 to 1920 x 1080. NVIDIA DLSS is not available here:") == 0,
          "Actual technique must stay separate from the requested technique");
    check(summary(state).find(state.detail) == std::string::npos, "Developer details must stay out of player summaries");
    state.requested.mode = UpscaleMode::off;
    state.heldLastPicture = state.preparing = true;
    check(summary(state) == "Off", "Off must not report a fallback or stale technique");
}
void menuSupport() {
    // Include all public choices here so this check also covers optional runtime-enabled menus.
    constexpr std::array all{UpscaleTechnique::automatic, UpscaleTechnique::dlss, UpscaleTechnique::fsrRuntime,
                             UpscaleTechnique::fsr, UpscaleTechnique::temporal};
    UpscaleSupport support;
    support.dlss.reason = UpscaleReason::backendUnavailable;
    support.fsrRuntime.reason = UpscaleReason::notBuilt;
    check(techniqueMask(support, all) == 25u, "Unavailable backends and unbuilt techniques must never be offered");
    support.fsr.reason = UpscaleReason::backendUnavailable;
    support.temporal.reason = UpscaleReason::notBuilt;
    check(techniqueMask(support, all) == 1u, "Filtering must apply to every support record, not platform names");
    support.dlss.reason = UpscaleReason::memoryBudget;
    check(techniqueMask(support, all) == 3u, "A temporary refusal must not remove a supported choice");
    support.dlss.reason = UpscaleReason::notBuilt;
    support.fsrRuntime.reason = UpscaleReason::backendUnavailable;
    check(techniqueMask(support, all) == 1u, "Each runtime must honor either permanent refusal");
    support = UpscaleSupport{};
    support.dlss.reason = UpscaleReason::notPrepared;
    support.fsrRuntime.reason = UpscaleReason::notPrepared;
    support.fsr.reason = UpscaleReason::notPrepared;
    support.temporal.reason = UpscaleReason::none;
    check(techniqueMask(support, all) == 25u, "Unconfigured vendor runtimes stay hidden while browser FSR stays offered");
}
}
int main() {
    try { wording(); menuSupport(); std::cout << "upscaling-tests passed\n"; }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
