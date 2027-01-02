// CPU behaviour of provider selection; no graphics, DLLs or file discovery.
#include "plan.hpp"
#include <array>
#include <cstdio>
#include <stdexcept>
#include <string>

using namespace raysynapse::gpu;
using namespace raysynapse::gpu::upscaling;
namespace {
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
UpscaleAvailability available(UpscaleActive provider) {
    UpscaleAvailability result;
    result.available=true; result.reason=UpscaleReason::none; result.provider=provider; result.providerVersion="fixture";
    for (auto& mode:result.modes) mode={true,UpscaleReason::none,160,96,65536};
    return result;
}
void run() {
    PlanInput input; input.request=Upscale{UpscaleMode::quality,UpscaleTechnique::automatic}; input.output={240,144};
    for(auto& path:input.temporal) path={true,true,true,UpscaleReason::none};
    UpscaleSupport support{available(UpscaleActive::dlss),available(UpscaleActive::fsr31Runtime),available(UpscaleActive::fsr31),available(UpscaleActive::temporal)};
    require(choose(input,support).active==UpscaleActive::dlss,"Automatic must prefer DLSS");
    support.dlss.available=false; support.dlss.reason=UpscaleReason::hardwareUnsupported;
    require(choose(input,support).active==UpscaleActive::fsr31Runtime,"Automatic must try AMD second");
    support.fsrRuntime.available=false; support.fsrRuntime.reason=UpscaleReason::filesMissing;
    require(choose(input,support).active==UpscaleActive::fsr31,"Automatic must try built-in FSR third");
    support.fsr.available=false; support.fsr.reason=UpscaleReason::programMissing;
    require(choose(input,support).active==UpscaleActive::temporal,"Automatic must try existing temporal fourth");
    for(auto& path:input.temporal) path.history=false;
    auto choice=choose(input,support);
    require(choice.active==UpscaleActive::single && !choice.history && !choice.jitter,"Spatial is the final history-free fallback");
    require(choice.rejectionCount==4 && choice.rejected[0].technique==UpscaleTechnique::dlss &&
            choice.rejected[1].technique==UpscaleTechnique::fsrRuntime && choice.rejected[2].technique==UpscaleTechnique::fsr &&
            choice.rejected[3].technique==UpscaleTechnique::temporal,"Refusal list must preserve provider order");

    constexpr std::array reasons{
        UpscaleReason::notPrepared,UpscaleReason::notBuilt,UpscaleReason::backendUnavailable,UpscaleReason::filesMissing,
        UpscaleReason::signatureRejected,UpscaleReason::versionRejected,UpscaleReason::identityMissing,UpscaleReason::startupTooLate,
        UpscaleReason::driverUnsupported,UpscaleReason::hardwareUnsupported,UpscaleReason::providerUnknown,UpscaleReason::viewLimit,
        UpscaleReason::sessionMismatch,UpscaleReason::noPresentChain,UpscaleReason::programMissing,UpscaleReason::limits,
        UpscaleReason::viewSizeUnsupported,UpscaleReason::memoryBudget,UpscaleReason::memoryRefused,UpscaleReason::evaluationFailed,
        UpscaleReason::projectionUnsupported,UpscaleReason::jitterDisabled,UpscaleReason::samplingUnsupported,
        UpscaleReason::combinationUnsupported,UpscaleReason::thinForegroundUnsupported,UpscaleReason::requiresNativeSize,
        UpscaleReason::inspection,UpscaleReason::historyUnavailable};
    support.fsr=available(UpscaleActive::fsr31);
    for (const auto reason:reasons) {
        const bool structural=reason==UpscaleReason::notBuilt || reason==UpscaleReason::backendUnavailable ||
                              reason==UpscaleReason::notPrepared;
        for (unsigned index=0;index<2;++index) {
            support.dlss=available(UpscaleActive::dlss); support.fsrRuntime=available(UpscaleActive::fsr31Runtime);
            auto& provider=index ? support.fsrRuntime : support.dlss;
            input.request->technique=index ? UpscaleTechnique::fsrRuntime : UpscaleTechnique::dlss;
            provider.available=false; provider.reason=reason; provider.detail="Affected runtime.dll or setting";
            choice=choose(input,support);
            require(choice.draw && choice.reason==reason && choice.rejected[0].reason==reason,"Named refusal must survive explicit fallback selection");
            const auto detail=choiceDetail(input,choice,support);
            if (reason==UpscaleReason::memoryBudget)
                require(detail.find("budget")!=std::string::npos,"Memory budget fallback must explain the budget");
            else
                require(detail==provider.detail,"First provider refusal must retain its detail");
        }
        // Automatic skips structural and unconfigured vendor reasons cleanly,
        // while preserving every runtime refusal reason and detail.
        support.dlss=available(UpscaleActive::dlss); support.fsrRuntime=available(UpscaleActive::fsr31Runtime);
        input.request->technique=UpscaleTechnique::automatic;
        support.dlss.available=false; support.dlss.reason=reason; support.dlss.detail="Affected runtime.dll or setting";
        choice=choose(input,support);
        if (structural) {
            require(choice.draw && choice.active==UpscaleActive::fsr31Runtime && choice.reason==UpscaleReason::none && choice.rejectionCount==0,
                    "Automatic must skip structural or unconfigured vendor unavailability silently");
        } else {
            require(choice.draw && choice.active==UpscaleActive::fsr31Runtime && choice.reason==reason && choice.rejected[0].reason==reason,
                    "Automatic must preserve runtime provider refusals");
        }
    }
    support.dlss.available=false; support.dlss.reason=UpscaleReason::notPrepared;
    support.fsrRuntime.available=false; support.fsrRuntime.reason=UpscaleReason::notPrepared;
    support.fsr.available=false; support.fsr.reason=UpscaleReason::notPrepared;
    input.temporal[1].history=true;
    input.request->technique=UpscaleTechnique::automatic;
    choice=choose(input,support);
    require(choice.active==UpscaleActive::temporal && choice.reason==UpscaleReason::notPrepared &&
            choice.rejectionCount==1 && choice.rejected[0].technique==UpscaleTechnique::fsr,
            "Automatic must keep notPrepared for built-in FSR while skipping unconfigured vendors");
    input.temporal[1].history=false;
    support.fsr=available(UpscaleActive::fsr31);
    input.request->technique=UpscaleTechnique::automatic;
    support.dlss=available(UpscaleActive::dlss); support.fsrRuntime=available(UpscaleActive::fsr31Runtime);
    input.refused[0]=UpscaleReason::evaluationFailed;
    require(choose(input,support).active==UpscaleActive::fsr31Runtime,"Latched DLSS failure must bypass advertised eligibility");
    input.refused[1]=UpscaleReason::memoryRefused;
    require(choose(input,support).active==UpscaleActive::fsr31,"Latched AMD failure must bypass advertised eligibility");
    input.refused={};
    support.dlss.available=false; support.dlss.reason=UpscaleReason::hardwareUnsupported;
    support.fsrRuntime.provider=UpscaleActive::off; support.fsrRuntime.reason=UpscaleReason::providerSelected;
    choice=choose(input,support);
    require(choice.providerPending && !choice.draw && choice.active==UpscaleActive::off && choice.history && choice.jitter &&
            choice.render==Extent{160,96} && choice.estimatedBytes==65536,"Unknown AMD identity must prepare before drawing");
    require(choice.reason==UpscaleReason::hardwareUnsupported && choice.rejectionCount==1,"Pending AMD must retain earlier DLSS refusal only");
    support.fsrRuntime.reason=UpscaleReason::none;
    choice=choose(input,support);
    require(!choice.providerPending && choice.active==UpscaleActive::fsr31 && choice.rejected[1].reason==UpscaleReason::providerUnknown,
            "An unknown provider without the explicit selection contract must refuse");
    support.fsrRuntime.reason=UpscaleReason::providerSelected;
    input.availableBytes=1;
    choice=choose(input,support);
    require(!choice.providerPending && choice.rejected[1].reason==UpscaleReason::memoryBudget,"Pending identity must still pass memory admission");
    input.availableBytes=combinedBudget;
    input.deviceLost=true;
    choice=choose(input,support);
    require(!choice.draw && !choice.providerPending && choice.reason==UpscaleReason::deviceLost,"Lost devices must schedule no fallback");
    input.deviceLost=false;
    input.request->technique=UpscaleTechnique::fsr;
    require(choose(input,support).active==UpscaleActive::fsr31 && choose(input,support).rejectionCount==0,"Explicit built-in FSR must skip vendors");
    input.request->mode=UpscaleMode::off;
    choice=choose(input,support);
    require(choice.restoreOffProfile && choice.rejectionCount==0 && !choice.providerPending,"Off must not choose a vendor");
    input.request.reset();
    require(choose(input,support).restoreOffProfile,"Absent must restore the ordinary path");
}
}
int main() try { run(); std::puts("vendor selection: all contracts passed"); return 0; }
catch(const std::exception& e) { std::fprintf(stderr,"FAILED: %s\n",e.what()); return 1; }
