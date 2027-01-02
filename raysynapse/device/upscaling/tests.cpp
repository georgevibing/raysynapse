// CPU contracts only; no graphics API, browser or device.
#include "plan.hpp"
#include "view.hpp"
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string_view>

using namespace raysynapse::gpu;
using namespace raysynapse::gpu::upscaling;
namespace {
unsigned failures = 0;
void check(bool good, const char* message) {
    if (!good) {
        ++failures;
        std::printf("FAILED: %s\n", message);
    }
}
template<class F> void invalid(F&& f, std::string_view field) {
    try {
        f();
        check(false, "wrong input was accepted");
    } catch (const std::invalid_argument& e) {
        check(std::string_view(e.what()).find(field) != std::string_view::npos, "error names the setting");
    } catch (...) {
        check(false, "wrong input used the wrong exception");
    }
}
bool near(float a, float b) { return std::abs(a - b) <= 1e-6f; }
constexpr std::array modes{UpscaleMode::native, UpscaleMode::quality, UpscaleMode::balanced,
                           UpscaleMode::performance, UpscaleMode::ultraPerformance};

void sizesAndJitter() {
    struct Sizes { Extent output; std::array<Extent, 5> render; };
    // Independent golden dimensions from the frozen design, including odd edges.
    constexpr Sizes sizes[]{
        {{1920,1080}, {{{1920,1080},{1280,720},{1129,635},{960,540},{640,360}}}},
        {{2560,1440}, {{{2560,1440},{1706,960},{1505,847},{1280,720},{853,480}}}},
        {{3840,2160}, {{{3840,2160},{2560,1440},{2258,1270},{1920,1080},{1280,720}}}},
        {{1919,1079}, {{{1919,1079},{1279,719},{1128,634},{959,539},{639,359}}}},
        {{2561,1441}, {{{2561,1441},{1707,960},{1506,847},{1280,720},{853,480}}}},
        {{5120,1440}, {{{5120,1440},{3413,960},{3011,847},{2560,720},{1706,480}}}},
        {{5120,2160}, {{{5120,2160},{3413,1440},{3011,1270},{2560,1080},{1706,720}}}},
        {{3440,1440}, {{{3440,1440},{2293,960},{2023,847},{1720,720},{1146,480}}}},
        {{7680,4320}, {{{7680,4320},{5120,2880},{4517,2541},{3840,2160},{2560,1440}}}},
    };
    for (const auto& row : sizes) {
        check(renderSize(row.output, UpscaleMode::off) == row.output, "off preserves output size");
        for (unsigned i = 0; i < modes.size(); ++i)
            check(renderSize(row.output, modes[i]) == row.render[i], "FSR floor dimensions");
    }
    // float division rounds the exact AMD result to an integer here. Computing
    // double(width)/float(1.7) and truncating instead would return 999,499.
    check(renderSize({1700,850}, UpscaleMode::balanced) == Extent{1000,500}, "AMD FP32 ratio arithmetic");
    for (const Extent edge : {Extent{64,64}, {65,67}, {127,127}, {128,129}}) {
        check(renderSize(edge, UpscaleMode::native) == edge, "SPD boundary dimensions unchanged");
        check(fsrSize(edge, edge), "SPD boundary accepted");
    }
    check(!fsrSize({63,64}, {128,128}), "undersized render falls back");
    check(fsrSize({64,64}, {5120,2160}), "wide output has no artificial FSR edge limit");
    check(!fsrSize({64,64}, {16385,16384}), "host output ceiling remains bounded");
    check(!fsrSize({128,64}, {64,64}), "downscaling is not FSR");
    check(renderSize({}, UpscaleMode::quality) == Extent{}, "minimized view is empty");
    check(renderSize({1,1}, UpscaleMode::ultraPerformance) == Extent{1,1}, "tiny spatial route remains nonempty");
    check(temporalSize({1920,1080}, TemporalSize::percent67) == Extent{1287,724}, "stock uses ceil 67%");
    check(temporalSize({1919,1079}, TemporalSize::percent50) == Extent{960,540}, "stock odd 50% uses ceil");

    constexpr std::array counts{8u,18u,23u,32u,72u};
    for (unsigned i = 0; i < modes.size(); ++i)
        check(jitterPhaseCount(sizes[0].render[i].width, 1920) == counts[i], "AMD jitter target count");
    check(jitterPhaseCount(64,16384) == 524288, "bounded maximum phase count");
    check(jitterPhaseCount(3413,5120) == 18, "wide quality phase count follows its ratio");
    check(reductionMipCount({64,64}) == 6 && reductionMipCount({65,67}) == 6 &&
          reductionMipCount({127,127}) == 6 && reductionMipCount({128,129}) == 7,
          "SPD floor log2 at tile boundaries");
    check(reductionMipCount({4096,2160}) == 12 && reductionMipCount({5120,2160}) == 12 &&
          reductionMipCount({7680,4320}) == 12 && reductionMipCount({16384,16384}) == 12,
          "AMD SPD caps at twelve reductions for every larger input");
    check(advancePhaseCount(0,18,false) == 18 && advancePhaseCount(8,18,true) == 18, "initialize phase count");
    check(advancePhaseCount(8,18,false) == 9 && advancePhaseCount(23,18,false) == 22, "phase changes one per frame");
    check(advancePhaseCount(18,18,false) == 18, "stable phase count");
    const auto first = jitter(0,18), second = jitter(1,18);
    check(near(first[0],0) && near(first[1],-1.f/6), "first Halton offset");
    check(near(second[0],-.25f) && near(second[1],1.f/6), "second Halton offset");
    check(jitter(18,18) == first && jitter(19,18) == second, "Halton wraps each view sequence");
    check(jitter(std::numeric_limits<std::uint64_t>::max(),18) == jitter(15,18), "large frame index does not overflow");
    for (unsigned i = 0; i < 72; ++i) {
        const auto p = jitter(i,72);
        check(p[0] >= -.5f && p[0] < .5f && p[1] >= -.5f && p[1] < .5f, "jitter stays in a pixel");
    }
    check(near(detailBias(1920,1920),-1) && near(detailBias(960,1920),-2), "native/performance texture bias");
    check(near(detailBias(1280,1920),-1.5849625f), "quality texture bias");
    check(frameSeconds(-10) == 0 && frameSeconds(2000) == 1 && near(frameSeconds(16),.016f), "AMD frame time clamp");
}

void preparationState() {
    // Background menu preparation and a part with no inputs cannot keep the
    // public state busy. In particular the off four-sample path never supplies
    // the single-sample part with inputs.
    struct IdleCase { PreparationWork work; const char* message; };
    constexpr IdleCase idle[]{
        {{}, "absent option has no pending replacement"},
        {{false, PreparationUse::superResolution, true, true},
         "absent option ignores stale part and camera readiness"},
        {{false, PreparationUse::spatial, true, false},
         "off single-sample menu preparation is not a pending replacement"},
        {{false, PreparationUse::superResolution, true, true},
         "off four-sample idle part does not prepare forever"},
        {{true, PreparationUse::idle, true, true},
         "temporal or refused fallback ignores an unused part and camera"},
        {{true, PreparationUse::spatial, false, true},
         "spatial fallback does not wait for an unused SR camera"},
    };
    for (const auto& test : idle) check(!isPreparing(test.work), test.message);
    for (const bool enabled : {false, true})
        for (const auto use : {PreparationUse::idle, PreparationUse::spatial, PreparationUse::superResolution})
            check(!isPreparing({enabled, use}), "every route is idle when no work is pending");

    PreparationWork work{true, PreparationUse::superResolution, true};
    check(isPreparing(work), "requested SR waits for its pending part");
    work.partPending = false;
    work.cameraPending = true;
    check(isPreparing(work), "requested SR waits for its camera replacement");
    work.enabled = false;
    check(!isPreparing(work), "turning off cancels the obsolete SR readiness wait");
    work.historyPending = true;
    check(isPreparing(work), "off still reports a pending stock-history restoration");
    work.historyPending = false;
    check(!isPreparing(work), "stock restoration completion or refusal ends preparation");
    work.rasterPending = true;
    check(isPreparing(work), "off still reports a pending raster replacement");
    work.rasterPending = false;
    work.targetsPending = true;
    check(isPreparing(work), "off still reports a pending target transaction");
    work.targetsPending = false;
    check(!isPreparing(work), "cancelled or refused replacement leaves no phantom job");
    work = {true, PreparationUse::spatial, true};
    check(isPreparing(work), "requested spatial fallback waits for its pending part");
    work.partPending = false;
    check(!isPreparing(work), "ready spatial fallback ends preparation");
    work = {true, PreparationUse::superResolution};
    check(!isPreparing(work), "ready SR ends preparation");
}

void memoryAndLimits() {
    struct Golden { Extent render, output; std::uint64_t narrowI, narrowP, wideI, wideP; };
    // Bytes (not MB), independently evaluated from the reviewed resource ledger.
    constexpr Golden cases[]{
        {{1280,720},{1920,1080},74017904,109499504,103106784,138588384},
        {{1706,960},{2560,1440},131559064,194627224,183251824,246319984},
        {{2560,1440},{3840,2160},296068544,437994944,412424064,554350464},
        {{3840,2160},{3840,2160},489896944,705551344,751696864,967351264},
        {{1279,719},{1919,1079},73876935,109296561,102893820,138313446},
        {{1506,847},{2561,1441},116388257,173701579,156642800,213956122},
    };
    for (const auto& g : cases) {
        const auto n = memory(g.render,g.output,UpscaleFormatTier::narrow);
        const auto w = memory(g.render,g.output,UpscaleFormatTier::wide);
        check(n.internalBytes == g.narrowI && n.totalBytes == g.narrowP, "narrow resource byte ledger");
        check(w.internalBytes == g.wideI && w.totalBytes == g.wideP, "wide resource byte ledger");
        check(n.bridgeBytes == w.bridgeBytes, "wide changes only internal formats");
        const auto noBlend = memory(g.render,g.output,UpscaleFormatTier::narrow,false);
        const auto vendor = memory(g.render,g.output,UpscaleFormatTier::narrow,true,true);
        const auto pixels = std::uint64_t(g.render.width) * g.render.height;
        check(n.totalBytes - noBlend.totalBytes == 8*pixels, "snapshot is optional 8R");
        check(vendor.totalBytes - n.totalBytes == 4*pixels, "refused vendor motion copy costs 4R only");
    }
    // Frozen qualification limits belong to this test, never production selection.
    check(cases[0].narrowP <= 110*mib, "1080Q stays within frozen 110 MiB cap");
    check(cases[2].narrowP <= 430*mib, "4KQ stays within frozen 430 MiB cap");
    check(cases[3].narrowP <= 710*mib, "4K native stays within frozen 710 MiB cap");
    check(cases[3].narrowP < 710*mib && cases[3].wideP > viewBudget, "4K narrow native fits; wide refuses");
    check(portableReason({4096,4096},{4096,4096},UpscaleFormatTier::wide,{}) == UpscaleReason::none,
          "maximum supported bindings fit core limits");
    Limits limited;
    limited.invocations = 128;
    check(portableReason({1280,720},{1920,1080},UpscaleFormatTier::wide,limited) == UpscaleReason::limits,
          "128 invocation adapter refuses");
    limited = {}; limited.storageTextures = 3;
    check(portableReason({1280,720},{1920,1080},UpscaleFormatTier::narrow,limited) == UpscaleReason::limits,
          "four storage outputs required");
    limited = {}; limited.sampledTextures = 7;
    check(portableReason({1280,720},{1920,1080},UpscaleFormatTier::wide,limited) == UpscaleReason::limits,
          "eight live sampled textures required");
    limited.sampledTextures = 8;
    check(portableReason({1280,720},{1920,1080},UpscaleFormatTier::wide,limited) == UpscaleReason::none,
          "unused accumulate luma binding does not consume a ninth sampled texture");
    limited = {}; limited.samplers = 1; limited.workgroupStorage = 4096;
    check(portableReason({1280,720},{1920,1080},UpscaleFormatTier::wide,limited) == UpscaleReason::none,
          "one sampler and four float[16][16] arrays are the actual requirement");
    limited = {}; limited.storageBindingBytes = 4*1280*720-1;
    check(portableReason({1280,720},{1920,1080},UpscaleFormatTier::wide,limited) == UpscaleReason::limits,
          "atomic depth binding size checked");
    limited = {}; limited.bufferBytes = 4*1280*720-1;
    check(portableReason({1280,720},{1920,1080},UpscaleFormatTier::wide,limited) == UpscaleReason::limits,
          "atomic depth maxBufferSize checked independently of binding size");
    limited.bufferBytes = 4*1280*720;
    check(portableReason({1280,720},{1920,1080},UpscaleFormatTier::wide,limited) == UpscaleReason::none,
          "exact buffer size is sufficient");
    limited = {}; limited.textureDimension2D = 4096;
    check(portableReason({3413,960},{5120,1440},UpscaleFormatTier::wide,limited) == UpscaleReason::limits,
          "enabled texture limit can refuse a wide monitor");
    limited.textureDimension2D = 5120;
    check(portableReason({3413,960},{5120,1440},UpscaleFormatTier::wide,limited) == UpscaleReason::none,
          "exact enabled texture limit admits a wide monitor");
    limited = {}; limited.textureDimension2D = 16384;
    check(portableReason({16384,16384},{16384,16384},UpscaleFormatTier::wide,limited) == UpscaleReason::limits,
          "large extent still needs a sufficient buffer binding");
    limited.storageBindingBytes = limited.bufferBytes = 1024*mib;
    check(portableReason({16384,16384},{16384,16384},UpscaleFormatTier::wide,limited) == UpscaleReason::none,
          "host ceiling has no additional algorithm size refusal");
    const auto support = portableSupport({3840,2160},UpscaleFormatTier::wide,{});
    check(support.available && !support.modes[1].available && support.modes[2].available,
          "menu checks all modes, wide native budget refusal doesn't hide quality");
    const auto absent = portableSupport({1920,1080},UpscaleFormatTier::wide,{},false);
    check(!absent.available && absent.reason == UpscaleReason::notPrepared, "absent prepares no support");
    const auto noFormats = portableSupport({1920,1080},UpscaleFormatTier::none,{});
    check(!noFormats.available && noFormats.reason == UpscaleReason::limits, "missing formats are a refusal, not an exception");

    struct Monitor { Extent output; bool narrowNative, wideNative; };
    constexpr Monitor monitors[]{
        {{5120,1440},true,false}, {{5120,2160},false,false}, {{3440,1440},true,true}
    };
    for (const auto& monitor : monitors) {
        for (const auto tier : {UpscaleFormatTier::narrow, UpscaleFormatTier::wide}) {
            const auto menu = portableSupport(monitor.output,tier,{});
            check(menu.available && menu.modes[0].available, "wide monitor menu and off are available");
            const bool native = tier == UpscaleFormatTier::narrow ? monitor.narrowNative : monitor.wideNative;
            for (unsigned i = 1; i < menu.modes.size(); ++i) {
                const bool admitted = i != unsigned(UpscaleMode::native) || native;
                check(menu.modes[i].available == admitted, "all wide monitor modes follow memory budget");
                check(menu.modes[i].reason == (admitted ? UpscaleReason::none : UpscaleReason::memoryBudget),
                      "wide monitor refusal reports memory, not an invented edge limit");
                PlanInput input; input.output = monitor.output; input.tier = tier;
                input.request = Upscale{static_cast<UpscaleMode>(i),UpscaleTechnique::fsr};
                UpscaleSupport supportForMonitor; supportForMonitor.fsr = menu;
                check(choose(input,supportForMonitor).active == (admitted ? UpscaleActive::fsr31 : UpscaleActive::single),
                      "wide monitor choice agrees with its all-mode menu");
            }
        }
    }
    for (const auto tier : {UpscaleFormatTier::narrow, UpscaleFormatTier::wide}) {
        const auto menu = portableSupport({7680,4320},tier,{});
        check(!menu.available && menu.modes[0].available, "8K off remains available");
        for (unsigned i = 1; i < menu.modes.size(); ++i) {
            const auto render = renderSize({7680,4320},static_cast<UpscaleMode>(i));
            check(portableReason(render,{7680,4320},tier,{}) == UpscaleReason::none,
                  "8K dimensions and buffers fit enabled default limits");
            check(!menu.modes[i].available && menu.modes[i].reason == UpscaleReason::memoryBudget &&
                  menu.modes[i].estimatedBytes > viewBudget,
                  "8K is refused by its calculated resource ledger for every mode");
            const auto needed = menu.modes[i].estimatedBytes;
            check(portableSupport({7680,4320},tier,{},true,true,needed).modes[i].available &&
                  !portableSupport({7680,4320},tier,{},true,true,needed - 1).modes[i].available,
                  "a device with room for a mode offers it at 8K");
        }
    }
}

UpscaleAvailability provider(UpscaleActive active, Extent render) {
    UpscaleAvailability a;
    a.available = true; a.reason = UpscaleReason::none; a.provider = active;
    for (auto& m : a.modes)
        m = {true,UpscaleReason::none,render.width,render.height,0};
    return a;
}
void automaticAvailability() {
    PlanInput input;
    input.output = {1920,1080}; input.tier = UpscaleFormatTier::narrow;
    input.request = Upscale{UpscaleMode::quality};
    UpscaleSupport support;
    support.fsr = portableSupport(input.output,input.tier,input.limits);
    constexpr std::array structural{UpscaleReason::backendUnavailable,UpscaleReason::notBuilt,UpscaleReason::notPrepared};
    for (const auto dlss : structural) for (const auto amd : structural) {
        support.dlss.reason = dlss; support.dlss.detail = "DLSS unavailable";
        support.fsrRuntime.reason = amd; support.fsrRuntime.detail = "AMD runtime unavailable";
        const auto choice = choose(input,support);
        check(choice.active == UpscaleActive::fsr31 && choice.reason == UpscaleReason::none &&
              choice.rejectionCount == 0 && choiceDetail(input,choice,support).empty(),
              "automatic best available FSR has no structural fallback warning");
        check(support.dlss.reason == dlss && support.dlss.detail == "DLSS unavailable" &&
              support.fsrRuntime.reason == amd && support.fsrRuntime.detail == "AMD runtime unavailable",
              "automatic selection preserves the complete capability snapshot");
        for (const auto technique : {UpscaleTechnique::dlss,UpscaleTechnique::fsrRuntime}) {
            input.request->technique = technique;
            const auto explicitChoice = choose(input,support);
            const bool nvidia = technique == UpscaleTechnique::dlss;
            check(explicitChoice.active == UpscaleActive::fsr31 && explicitChoice.reason == (nvidia ? dlss : amd) &&
                  explicitChoice.rejected[0].technique == technique &&
                  choiceDetail(input,explicitChoice,support) == (nvidia ? "DLSS unavailable" : "AMD runtime unavailable"),
                  "explicit provider request retains structural refusal and its detail");
        }
        input.request->technique = UpscaleTechnique::automatic;
    }
    for (const auto active : {UpscaleActive::fsr4,UpscaleActive::fsr31Runtime}) {
        support.fsrRuntime = provider(active,{1278,718});
        const auto choice = choose(input,support);
        check(choice.active == active && choice.render == Extent{1278,718} && choice.reason == UpscaleReason::none &&
              choiceDetail(input,choice,support).empty(), "automatic AMD success ignores an unavailable DLSS build");
    }
    for (const auto reason : structural) {
        support.fsrRuntime = provider(UpscaleActive::fsr4,{1280,720});
        auto& mode = support.fsrRuntime.modes[static_cast<unsigned>(UpscaleMode::quality)];
        mode.available = false; mode.reason = reason;
        auto choice = choose(input,support);
        check(choice.active == UpscaleActive::fsr31 && choice.reason == UpscaleReason::none && choice.rejectionCount == 0,
              "automatic also skips a structurally unavailable queried mode");
        input.request->technique = UpscaleTechnique::fsrRuntime;
        choice = choose(input,support);
        check(choice.reason == reason && choiceDetail(input,choice,support).contains("AMD runtime"),
              "explicit queried mode retains structural refusal");
        input.request->technique = UpscaleTechnique::automatic;
    }
    constexpr std::array realFailures{UpscaleReason::filesMissing,UpscaleReason::signatureRejected,
        UpscaleReason::versionRejected,UpscaleReason::identityMissing,UpscaleReason::startupTooLate,
        UpscaleReason::driverUnsupported,UpscaleReason::hardwareUnsupported,UpscaleReason::providerUnknown,
        UpscaleReason::viewLimit,UpscaleReason::sessionMismatch,UpscaleReason::noPresentChain,UpscaleReason::programMissing,
        UpscaleReason::limits,UpscaleReason::viewSizeUnsupported,UpscaleReason::memoryBudget,
        UpscaleReason::memoryRefused,UpscaleReason::evaluationFailed};
    for (const auto reason : realFailures) {
        support.fsrRuntime = {};
        support.fsrRuntime.reason = reason; support.fsrRuntime.detail = "AMD runtime refused";
        const auto choice = choose(input,support);
        check(choice.active == UpscaleActive::fsr31 && choice.reason == reason && choice.rejectionCount == 1 &&
              choice.rejected[0].technique == UpscaleTechnique::fsrRuntime &&
              choiceDetail(input,choice,support) == (reason == UpscaleReason::memoryBudget ?
                  budgetDetail("AMD runtime",0,viewBudget) : "AMD runtime refused"),
              "automatic preserves a real refusal after a structurally unavailable provider");
    }
    support.fsrRuntime = provider(UpscaleActive::fsr4,{1280,720});
    for (const auto reason : {UpscaleReason::memoryRefused,UpscaleReason::evaluationFailed}) {
        input.refused[1] = reason;
        const auto choice = choose(input,support);
        check(choice.active == UpscaleActive::fsr31 && choice.reason == reason && choice.rejectionCount == 1,
              "automatic preserves actual allocation and dispatch failures over eligibility");
    }
    input.refused = {};
    support.fsrRuntime = {}; support.fsrRuntime.reason = UpscaleReason::backendUnavailable;
    support.fsr = {}; support.fsr.reason = UpscaleReason::notPrepared;
    input.temporal[1] = {true,true,true,UpscaleReason::none};
    auto fsrPending = choose(input,support);
    check(fsrPending.active == UpscaleActive::temporal && fsrPending.reason == UpscaleReason::notPrepared &&
          fsrPending.rejectionCount == 1 && fsrPending.rejected[0].technique == UpscaleTechnique::fsr,
          "automatic preserves notPrepared for built-in FSR");
    support.fsr = {}; support.fsr.reason = UpscaleReason::notBuilt;
    auto choice = choose(input,support);
    check(choice.active == UpscaleActive::temporal && choice.reason == UpscaleReason::none &&
          choice.rejectionCount == 0 && choiceDetail(input,choice,support).empty(),
          "automatic best available temporal has no structural fallback warning");
    input.request->technique = UpscaleTechnique::fsr;
    choice = choose(input,support);
    check(choice.active == UpscaleActive::temporal && choice.reason == UpscaleReason::notBuilt &&
          choiceDetail(input,choice,support).contains("FSR"), "explicit portable request reports a missing build");
    input.request->technique = UpscaleTechnique::automatic;
    input.temporal = {};
    choice = choose(input,support);
    check(choice.active == UpscaleActive::single && choice.reason == UpscaleReason::historyUnavailable &&
          choice.rejectionCount == 1 && choice.rejected[0].technique == UpscaleTechnique::temporal,
          "automatic spatial fallback preserves the real temporal history refusal");
}
void photometricSelection() {
    PlanInput input;
    input.output = {1920,1080}; input.photometric = false;
    input.requestedSamples = input.offSamples = 4;
    UpscaleSupport support;
    support.dlss = provider(UpscaleActive::dlss,{1274,716});
    support.fsrRuntime = provider(UpscaleActive::fsr4,{1280,720});
    support.fsr = portableSupport(input.output,input.tier,input.limits);
    input.temporal[1] = {true,true,true,UpscaleReason::none};
    for (const auto technique : {UpscaleTechnique::automatic,UpscaleTechnique::dlss,UpscaleTechnique::fsrRuntime,
                                 UpscaleTechnique::fsr,UpscaleTechnique::temporal}) {
        for (const auto mode : modes) {
            input.request = Upscale{mode,technique};
            const auto choice = choose(input,support);
            check(choice.draw && choice.active == UpscaleActive::single && choice.render == input.output &&
                  choice.output == input.output && choice.sceneSamples == 4 && choice.requestedSamples == 4 &&
                  !choice.history && !choice.jitter && choice.estimatedBytes == 0 && choice.rejectionCount == 0 &&
                  choice.reason == UpscaleReason::combinationUnsupported &&
                  choiceDetail(input,choice,support) ==
                      "Turn on Quality::photometric to use upscaling; this view keeps its existing renderer.",
                  "nonphotometric requests preserve native rendering before choosing a provider or history");
        }
        input.request = Upscale{UpscaleMode::off,technique};
        const auto choice = choose(input,support);
        check(choice.active == UpscaleActive::off && choice.restoreOffProfile && choice.sceneSamples == 4 &&
              choice.reason == UpscaleReason::none && choiceDetail(input,choice,support).empty(),
              "nonphotometric off has no upscaling refusal");
    }
    input.request.reset();
    auto choice = choose(input,support);
    check(choice.active == UpscaleActive::off && choice.restoreOffProfile && choice.reason == UpscaleReason::none &&
          choiceDetail(input,choice,support).empty(), "absent nonphotometric option preserves the stock path");
    input.request = Upscale{UpscaleMode::quality};
    input.photometric = true;
    choice = choose(input,support);
    check(choice.active == UpscaleActive::dlss && choice.reason == UpscaleReason::none &&
          choiceDetail(input,choice,support).empty(), "photometric rendering restores ordinary provider selection");
}
void combinationDetails() {
    PlanInput input;
    input.output = {1920,1080}; input.request = Upscale{UpscaleMode::quality,UpscaleTechnique::fsr};
    input.allowSuperResolution = false;
    input.temporal[1] = {true,true,true,UpscaleReason::none};
    UpscaleSupport support;
    support.fsr = portableSupport(input.output,input.tier,input.limits);
    input.combinationDetail = "The cloud mask keeps this view on the existing renderer";
    auto choice = choose(input,support);
    check(choice.active == UpscaleActive::temporal && choice.reason == UpscaleReason::combinationUnsupported &&
          choiceDetail(input,choice,support) == input.combinationDetail,
          "a named combination detail survives a successful temporal fallback");
    input.requiresNativeSize = true;
    input.combinationDetail = "The atmosphere keeps this view at its output dimensions";
    choice = choose(input,support);
    check(choice.active == UpscaleActive::single && choice.render == input.output &&
          choice.reason == UpscaleReason::requiresNativeSize && choiceDetail(input,choice,support) == input.combinationDetail,
          "a distinct native-size combination keeps its own detail");
    input.photometric = false;
    choice = choose(input,support);
    check(choiceDetail(input,choice,support) ==
              "Turn on Quality::photometric to use upscaling; this view keeps its existing renderer.",
          "photometric requirement takes priority over an optional combination detail");
    input.photometric = true;
    input.request->mode = UpscaleMode::off;
    choice = choose(input,support);
    check(choice.reason == UpscaleReason::none && choiceDetail(input,choice,support).empty(),
          "off does not leak a saved combination detail");
    input.request->mode = UpscaleMode::quality;
    input.requiresNativeSize = false; input.allowSuperResolution = true;
    choice = choose(input,support);
    check(choice.active == UpscaleActive::fsr31 && choice.reason == UpscaleReason::none &&
          choiceDetail(input,choice,support).empty(), "successful FSR does not leak a saved combination detail");
    input.refused[2] = UpscaleReason::memoryRefused;
    choice = choose(input,support);
    check(choice.reason == UpscaleReason::memoryRefused && choiceDetail(input,choice,support) != input.combinationDetail,
          "an unrelated provider refusal does not inherit a combination detail");
    input.combinationDetail = nullptr;
    input.spatialNeedsDepth = input.requiresNativeSize = true;
    choice = choose(input,support);
    check(choice.reason == UpscaleReason::requiresNativeSize && choiceDetail(input,choice,support) ==
              "Rain, snow, outlines, debug drawing, layered focus and marked thin lines need full-size colour and physical depth when FSR cannot draw; this view keeps the existing resolve.",
          "weather names the physical-depth requirement of its native fallback");
    input.requiresNativeSize = input.allowSuperResolution = false;
    choice = choose(input,support);
    check(choice.reason == UpscaleReason::combinationUnsupported && choiceDetail(input,choice,support).empty(),
          "weather cannot take the blame for another effect's exclusion");
}
void refusalDetails() {
    constexpr Extent render{1280,720}, output{1920,1080};
    constexpr auto tier = UpscaleFormatTier::narrow;
    struct Count { unsigned Limits::*field; unsigned required; std::string_view name; };
    constexpr Count counts[]{
        {&Limits::sampledTextures,8,"maxSampledTexturesPerShaderStage"},
        {&Limits::storageTextures,4,"maxStorageTexturesPerShaderStage"},
        {&Limits::storageBuffers,2,"maxStorageBuffersPerShaderStage"},
        {&Limits::uniformBuffers,2,"maxUniformBuffersPerShaderStage"},
        {&Limits::samplers,1,"maxSamplersPerShaderStage"},
        {&Limits::bindGroups,3,"maxBindGroups"},
        {&Limits::invocations,256,"maxComputeInvocationsPerWorkgroup"},
        {&Limits::workgroupSizeX,256,"maxComputeWorkgroupSizeX"},
        {&Limits::workgroupStorage,4096,"maxComputeWorkgroupStorageSize"},
        {&Limits::textureDimension2D,1920,"maxTextureDimension2D"}};
    for (const auto& test : counts) {
        Limits limits;
        limits.*test.field = test.required - 1;
        const auto failed = portableLimit(render,output,tier,limits);
        check(failed && failed->name == test.name && failed->enabled == test.required - 1 &&
              failed->required == test.required, "limit detail identifies the actual enabled count and need");
        const auto detail = portableDetail(render,output,tier,limits);
        check(detail.contains(test.name) && detail.contains(std::to_string(test.required - 1)) &&
              detail.contains(std::to_string(test.required)) && detail.contains("1280x720") && detail.contains("1920x1080"),
              "limit text names both dimensions and exact values");
        limits.*test.field = test.required;
        check(portableReason(render,output,tier,limits) == UpscaleReason::none &&
              portableDetail(render,output,tier,limits).empty(), "exact enabled count recovers without stale detail");
    }
    for (const auto field : {&Limits::storageBindingBytes,&Limits::bufferBytes}) {
        Limits limits;
        limits.*field = 4ull * render.width * render.height - 1;
        const auto failed = portableLimit(render,output,tier,limits);
        check(failed && failed->name == (field == &Limits::storageBindingBytes ? "maxStorageBufferBindingSize" : "maxBufferSize") &&
              failed->enabled == 3686399 && failed->required == 3686400 && failed->unit == " bytes",
              "binding and allocation size failures stay distinct");
        ++(limits.*field);
        check(!portableLimit(render,output,tier,limits), "exact byte limit recovers");
    }
    const auto format = portableLimit(render,output,UpscaleFormatTier::none,{});
    check(format && format->name == "portable FSR format tier" && format->enabled == 0 && format->required == 1,
          "missing format tier has its own detail");

    PlanInput input; input.output = output; input.tier = tier;
    input.request = Upscale{UpscaleMode::quality,UpscaleTechnique::fsr};
    input.limits.storageBindingBytes = 1048576;
    input.temporal[1].reason = UpscaleReason::memoryBudget;
    UpscaleSupport support;
    support.dlss.reason = support.fsrRuntime.reason = UpscaleReason::backendUnavailable;
    support.fsr = portableSupport(output,tier,input.limits);
    auto choice = choose(input,support);
    auto detail = choiceDetail(input,choice,support);
    check(choice.reason == UpscaleReason::limits && detail.contains("maxStorageBufferBindingSize") &&
          detail.contains("1048576") && detail.contains("3686400") && !detail.contains("budget"),
          "first FSR limit is not described as the later fallback history budget");
    input.request->technique = UpscaleTechnique::automatic;
    choice = choose(input,support);
    detail = choiceDetail(input,choice,support);
    check(choice.reason == UpscaleReason::limits && detail.contains("maxStorageBufferBindingSize") &&
          !detail.contains("DLSS") && choice.rejected[0].technique == UpscaleTechnique::fsr,
          "automatic reports the real FSR limit after structurally unavailable vendors");
    input.request->technique = UpscaleTechnique::fsr;
    input.limits = {};
    support.fsr = portableSupport(output,tier,input.limits);
    input.availableBytes = 1;
    choice = choose(input,support);
    detail = choiceDetail(input,choice,support);
    check(choice.reason == UpscaleReason::memoryBudget && detail == budgetDetail("FSR",109499504,1),
          "provider budget detail reports its own required and available bytes");
    input.availableBytes = combinedBudget;
    choice = choose(input,support);
    check(choice.reason == UpscaleReason::none && choiceDetail(input,choice,support).empty(),
          "provider recovery clears the old refusal detail");
    input.refused[2] = UpscaleReason::memoryRefused;
    support.fsr.reason = UpscaleReason::memoryRefused;
    support.fsr.detail = "Driver refused FSR resources";
    choice = choose(input,support);
    check(choiceDetail(input,choice,support) == support.fsr.detail, "actual provider allocation fault keeps its source detail");
    input.refused = {};
    input.allowSuperResolution = false;
    input.combinationDetail = "Local bloom with marked thin foreground needs the stock resolve";
    for (const auto technique : {UpscaleTechnique::automatic, UpscaleTechnique::fsr}) {
        input.request->technique = technique;
        choice = choose(input,support);
        check(choice.reason == UpscaleReason::combinationUnsupported &&
              choiceDetail(input,choice,support) == input.combinationDetail,
              "effect refusal explains the combination for automatic and explicit requests");
    }
    input.requiresNativeSize = true;
    input.combinationReason = UpscaleReason::thinForegroundUnsupported;
    input.combinationDetail = "Marked thin solids with unmarked caps need the native-size stock depth test";
    choice = choose(input,support);
    check(choiceDetail(input,choice,support) == input.combinationDetail, "native-size foreground fallback retains its explanation");
    input.request->mode = UpscaleMode::off;
    choice = choose(input,support);
    check(choiceDetail(input,choice,support).empty(), "disabled upscaling does not report an inactive effect refusal");
}
void selectionAndRecovery() {
    PlanInput in;
    in.output = {1920,1080}; in.tier = UpscaleFormatTier::narrow;
    UpscaleSupport support;
    support.dlss.reason = UpscaleReason::filesMissing;
    support.fsrRuntime.reason = UpscaleReason::backendUnavailable;
    support.fsr = portableSupport(in.output,in.tier,in.limits);
    auto c = choose(in,support);
    check(c.draw && c.active == UpscaleActive::off && c.restoreOffProfile && !c.history, "absent restores saved profile");
    in.request = Upscale{};
    c = choose(in,support);
    check(c.active == UpscaleActive::off && c.estimatedBytes == 0, "prepared off has no active history allocation");
    in.request = Upscale{UpscaleMode::quality};
    c = choose(in,support);
    check(c.active == UpscaleActive::fsr31 && c.render == Extent{1280,720} && c.history && c.jitter,
          "automatic portable baseline with no files");
    check(c.reason == UpscaleReason::filesMissing && c.rejectionCount == 1 &&
          c.rejected[0].technique == UpscaleTechnique::dlss, "real fallback is not silent");
    in.request->technique = UpscaleTechnique::fsr;
    c = choose(in,support);
    check(c.active == UpscaleActive::fsr31 && c.reason == UpscaleReason::none && c.rejectionCount == 0,
          "explicit FSR never attempts vendors");
    support.dlss = provider(UpscaleActive::dlss,{1274,716});
    support.fsrRuntime = provider(UpscaleActive::fsr4,{1280,720});
    in.request->technique = UpscaleTechnique::automatic;
    check(choose(in,support).render == Extent{1274,716}, "DLSS queried dimensions win over nominal ratio");
    in.refused[0] = UpscaleReason::evaluationFailed;
    c = choose(in,support);
    check(c.active == UpscaleActive::fsr4 && c.reason == UpscaleReason::evaluationFailed, "failed vendor falls through once");
    support.fsrRuntime.provider = UpscaleActive::fsr31Runtime;
    check(choose(in,support).active == UpscaleActive::fsr31Runtime, "AMD analytical provider is distinct");
    support.fsrRuntime.provider = UpscaleActive::stock;
    c = choose(in,support);
    check(c.active == UpscaleActive::fsr31 && c.rejected[1].reason == UpscaleReason::providerUnknown,
          "unknown AMD provider does not become guessed FSR4");
    in.request->technique = UpscaleTechnique::fsr;
    in.requestedSamples = 4;
    check(choose(in,support).sceneSamples == 1 && choose(in,support).requestedSamples == 4,
          "four samples do not cancel the request");
    in.availableBytes = 1;
    in.temporal[1] = {true,true,true,UpscaleReason::none};
    c = choose(in,support);
    check(c.active == UpscaleActive::temporal && c.render == Extent{1287,724} && c.reason == UpscaleReason::memoryBudget,
          "budget refusal selects nearest stock temporal scale");
    in.temporal[1].compatible = false;
    in.temporal[2] = {true,true,true,UpscaleReason::none};
    check(choose(in,support).render == Extent{960,540}, "next compatible reduced scale precedes full size");
    in.temporal[2].history = false;
    in.temporal[0] = {true,true,true,UpscaleReason::none};
    in.request->mode = UpscaleMode::ultraPerformance;
    c = choose(in,support);
    check(c.active == UpscaleActive::single && c.render == Extent{640,360} && !c.history && !c.jitter,
          "final spatial fallback keeps requested 1/3 scale even with native history available");
    in.refused[2] = UpscaleReason::memoryRefused;
    in.availableBytes = combinedBudget;
    check(choose(in,support).reason == UpscaleReason::memoryRefused, "allocation refusal differs from estimate");
    in.refused[2] = UpscaleReason::none;
    check(choose(in,support).active == UpscaleActive::fsr31, "new generation can recover without changing wish");
    in.requiresNativeSize = true;
    c = choose(in,support);
    check(c.active == UpscaleActive::single && c.render == in.output && c.reason == UpscaleReason::requiresNativeSize,
          "only named size-sensitive combination forces native dimensions");
    in.requiresNativeSize = false; in.jitterEnabled = false;
    c = choose(in,support);
    check(c.active == UpscaleActive::single && c.reason == UpscaleReason::jitterDisabled, "no-jitter uses spatial route");
    in.jitterEnabled = true; in.temporalSampling = false;
    check(choose(in,support).reason == UpscaleReason::samplingUnsupported, "single sampling never uses temporal SR");
    in.temporalSampling = true; in.allowSuperResolution = false;
    in.combinationDetail = "Screen reflections need their previous colour and depth";
    in.combinationReason = UpscaleReason::combinationUnsupported;
    c = choose(in,support);
    check(choiceDetail(in,c,support) == in.combinationDetail, "effect fallback reports its name and missing input");
    auto enabled = in;
    enabled.allowSuperResolution = true;
    check(choiceDetail(enabled,choose(enabled,support),support).empty(), "successful FSR clears a prior effect explanation");
    in.combinationDetail = nullptr;
    in.combinationReason = UpscaleReason::projectionUnsupported;
    in.temporal[2] = {true,true,true,UpscaleReason::none};
    check(choose(in,support).active == UpscaleActive::temporal, "orthographic may use compatible stock temporal path");
    in.request->technique = UpscaleTechnique::temporal;
    check(choose(in,support).reason == UpscaleReason::none, "explicit temporal ignores an irrelevant SR-only refusal");
    in.request->mode = UpscaleMode::native;
    in.temporal[0] = {false,false,false,UpscaleReason::memoryRefused};
    in.temporal[1] = {true,true,true,UpscaleReason::none};
    c = choose(in,support);
    check(c.temporal == TemporalSize::percent67 && c.reason == UpscaleReason::memoryRefused && c.rejectionCount == 1,
          "native temporal falling to 67 percent reports its refusal");
    in.request->mode = UpscaleMode::quality;
    in.temporal[1] = {true,false,true,UpscaleReason::combinationUnsupported};
    c = choose(in,support);
    check(c.temporal == TemporalSize::percent50 && c.reason == UpscaleReason::combinationUnsupported && c.rejectionCount == 1,
          "67 percent temporal falling to 50 percent reports its refusal");
    in.request->technique = UpscaleTechnique::fsr;
    c = choose(in,support);
    check(c.reason == UpscaleReason::projectionUnsupported && c.rejected[0].reason == UpscaleReason::combinationUnsupported,
          "temporal size refusal preserves the earlier frame-combination reason");
    in.request->mode = UpscaleMode::ultraPerformance;
    in.request->technique = UpscaleTechnique::fsr;
    in.deviceLost = true;
    check(!choose(in,support).draw && choose(in,support).reason == UpscaleReason::deviceLost, "dead device schedules no fallback");
    in.deviceLost = false; in.output = {};
    check(!choose(in,support).draw, "minimized view schedules nothing");
    in.output = {100,100}; in.allowSuperResolution = true;
    in.temporal = {};
    support.fsr = portableSupport(in.output,in.tier,in.limits);
    c = choose(in,support);
    check(c.active == UpscaleActive::single && c.render == Extent{33,33}, "small requested picture survives FSR refusal");
}

void resetsAndErrors() {
    HistoryStamp a{.active=UpscaleActive::fsr31,.mode=UpscaleMode::quality,.render={1280,720},.output={1920,1080},
                   .device=1,.view=2,.provider=1,.frame=100,.seconds=4,.valid=true};
    auto b = a; ++b.frame; b.seconds += .016;
    check(!needsReset(a,b), "ordinary next view frame keeps history");
    const auto good = b;
    b.cut = true; check(needsReset(a,b), "cut requests the provider reset contract"); b = good;
    b.skipped = true; check(needsReset(a,b), "skipped target resets"); b = good;
    b.seconds = 3; check(needsReset(a,b), "rewind resets"); b = good;
    ++b.output.width; check(needsReset(a,b), "output change resets even if input rounds identically"); b = good;
    ++b.view; check(needsReset(a,b), "target generation prevents stale history reuse"); b = good;
    ++b.device; check(needsReset(a,b), "new device resets"); b = good;
    ++b.provider; check(needsReset(a,b), "provider generation resets"); b = good;
    b.mode = UpscaleMode::balanced; check(needsReset(a,b), "mode change resets"); b = good;
    ++b.frame; check(needsReset(a,b), "missing input frame resets");
    invalid([] { validate({static_cast<UpscaleMode>(99)}); }, "Upscale.mode");
    invalid([] { validate({UpscaleMode::quality,static_cast<UpscaleTechnique>(99)}); }, "Upscale.technique");
    invalid([] { (void)renderSize({0,1080},UpscaleMode::quality); }, "Upscale.output");
    invalid([] { (void)renderSize({16385,1},UpscaleMode::quality); }, "Upscale.output");
    invalid([] { (void)memory({0,0},{1920,1080},UpscaleFormatTier::wide); }, "Upscale.render");
    invalid([] { (void)memory({1921,1080},{1920,1080},UpscaleFormatTier::wide); }, "Upscale.render");
    invalid([] { (void)memory({64,64},{64,64},UpscaleFormatTier::none); }, "Upscale.formatTier");
    invalid([] { (void)jitter(0,0); }, "Upscale.jitterPhaseCount");
    invalid([] { (void)advancePhaseCount(1,524289,false); }, "Upscale.jitterPhaseCount");
    invalid([] { (void)reductionMipCount({0,0}); }, "Upscale.render");
    invalid([] { (void)jitterPhaseCount(63,128); }, "Upscale.jitter");
    invalid([] { (void)detailBias(0,1920); }, "Upscale.renderWidth");
    invalid([] { (void)frameSeconds(std::numeric_limits<float>::quiet_NaN()); }, "Upscale.frameTimeMilliseconds");
    invalid([] { (void)frameSeconds(std::numeric_limits<float>::infinity()); }, "Upscale.frameTimeMilliseconds");
    invalid([] { (void)temporalSize({64,64},static_cast<TemporalSize>(99)); }, "Upscale.temporalSize");
    PlanInput input; input.output = {1920,1080}; input.request = Upscale{UpscaleMode::quality};
    const auto saved = input.request;
    invalid([&] { auto bad = input; bad.request->mode = static_cast<UpscaleMode>(99); (void)choose(bad,{}); }, "Upscale.mode");
    check(input.request == saved && choose(input,{}).active == UpscaleActive::single, "wrong edit leaves last request usable");
    invalid([&] { auto bad = input; bad.requestedSamples = 2; (void)choose(bad,{}); }, "Upscale.sceneSamples");
}

void viewCommitAndRecovery() {
    View view, other;
    view.requested = {UpscaleMode::quality, UpscaleTechnique::fsr};
    Choice choice{.active=UpscaleActive::fsr31, .render={1280,720}, .output={1920,1080},
                  .sceneSamples=1, .requestedSamples=4, .formatTier=UpscaleFormatTier::wide,
                  .draw=true, .history=true, .jitter=true};
    auto next = stamp(view,choice,0,false,3);
    check(needsReset(view.previous,next) && view.state.active == UpscaleActive::off,
          "prepared view has no completed picture before submission");
    abandoned(view);
    check(!view.state.heldLastPicture && view.submitted == 0 && !view.previous.valid,
          "abandoned first encoding cannot invent a picture or history");
    completed(view,choice,next,true,18);
    check(view.state.active == UpscaleActive::fsr31 && view.state.width == 1280 &&
          view.state.outputWidth == 1920 && view.state.sceneSamples == 1 && view.state.requestedSamples == 4 &&
          view.state.historyFrames == 1 && view.state.reset && view.phaseCount == 18 && view.submitted == 1,
          "successful frame publishes actual dimensions, samples and history");
    next = stamp(view,choice,.016,false,3);
    check(!needsReset(view.previous,next), "next submitted frame of the same view keeps history");
    completed(view,choice,next,false,18);
    check(view.state.historyFrames == 2 && !view.state.reset && other.submitted == 0 && !other.previous.valid,
          "histories count per view without changing an independent target");
    const auto saved = view.previous;
    view.requested.mode = UpscaleMode::performance;
    view.state.requested = view.requested;
    view.reset = true;
    choice.render = {960,540};
    next = stamp(view,choice,.032,false,3);
    check(needsReset(saved,next) && view.state.width == 1280 && view.state.active == UpscaleActive::fsr31,
          "mode request preserves the completed picture until its replacement submits");
    abandoned(view);
    check(view.state.heldLastPicture && view.state.historyFrames == 2 && view.previous.frame == saved.frame &&
          view.previous.render == saved.render && view.submitted == 2,
          "failed replacement keeps the last picture and does not advance history");
    completed(view,choice,next,true,32);
    check(!view.state.heldLastPicture && view.state.historyFrames == 1 && view.state.width == 960,
          "recovery commits the new mode with fresh history");
    view.skipped = true;
    next = stamp(view,choice,.064,false,3);
    check(needsReset(view.previous,next), "skipping a target resets only its next draw");
    completed(view,choice,next,true,32);
    check(!view.skipped, "completed target clears its skip marker");
    next = stamp(view,choice,.080,false,4);
    check(needsReset(view.previous,next), "target replacement generation invalidates earlier history");
    choice.active = UpscaleActive::single;
    choice.history = choice.jitter = false;
    choice.reason = UpscaleReason::memoryRefused;
    next = stamp(view,choice,.080,false,3);
    completed(view,choice,next,true,0);
    check(view.state.active == UpscaleActive::single && view.state.reason == UpscaleReason::memoryRefused &&
          view.state.historyFrames == 0 && view.phaseCount == 0,
          "history refusal publishes the actual spatial route without claiming reused frames");
}
void temporalRestoration() {
    PlanInput input;
    check(!canRestoreTemporal(input), "absent request needs no restored temporal detail");
    input.request = Upscale{UpscaleMode::quality, UpscaleTechnique::fsr};
    check(!canRestoreTemporal(input), "unprepared temporal paths cannot use detail storage");
    input.temporal[0] = {true, true, false};
    check(!canRestoreTemporal(input), "a reduced request does not allocate native fallback detail");
    input.request->mode = UpscaleMode::native;
    check(canRestoreTemporal(input), "native fallback may restore missing history");
    input.request->mode = UpscaleMode::quality;
    input.temporal[1] = {true, true, false};
    check(canRestoreTemporal(input), "a compatible reduced path can restore missing history");
    input.temporal[1].compatible = false;
    check(!canRestoreTemporal(input), "incompatible paths do not block a stock RGB-depth fallback with extra buffers");
    input.temporal[1].compatible = true;
    for (auto flag : {&PlanInput::allowTemporal, &PlanInput::temporalSampling, &PlanInput::jitterEnabled}) {
        input.*flag = false;
        check(!canRestoreTemporal(input), "disabled temporal sampling needs no detail allocation");
        input.*flag = true;
    }
    input.requiresNativeSize = true;
    check(!canRestoreTemporal(input), "native-size thin cap fallback needs only the stock RGB-depth pair");
    input.requiresNativeSize = false;
    input.request->mode = UpscaleMode::off;
    check(!canRestoreTemporal(input), "off restoration belongs to the saved stock profile");
}
void pendingTransitions() {
    struct Row {
        const char* name;
        PendingTransition input;
        PendingAction action;
        bool held;
    };
    constexpr Row table[]{
        {"off drawing keeps off while FSR prepares (temporal prepared)",
         {true, UpscaleActive::off, UpscaleActive::fsr31, true, true, false, true}, PendingAction::keepOff, false},
        {"off drawing keeps off while FSR prepares (temporal unprepared)",
         {true, UpscaleActive::off, UpscaleActive::fsr31, true, false, false, true}, PendingAction::keepOff, false},
        {"temporal drawing keeps temporal while FSR prepares",
         {true, UpscaleActive::temporal, UpscaleActive::fsr31, true, true, true, true}, PendingAction::keepTemporal, false},
        {"FSR Quality keeps drawing while Performance allocates",
         {true, UpscaleActive::fsr31, UpscaleActive::fsr31, true, true, false, false}, PendingAction::keepFsr, false},
        {"FSR Performance keeps drawing while Off restores stock history",
         {true, UpscaleActive::fsr31, UpscaleActive::off, true, true, false, false}, PendingAction::keepFsr, false},
        {"FSR Quality keeps drawing while Temporal restores detail history",
         {true, UpscaleActive::fsr31, UpscaleActive::temporal, true, true, false, false}, PendingAction::keepFsr, false},
        {"off drawing keeps off while Temporal allocates detail history",
         {true, UpscaleActive::off, UpscaleActive::temporal, true, true, false, true}, PendingAction::keepOff, false},
        {"spatial drawing keeps spatial while FSR prepares",
         {true, UpscaleActive::single, UpscaleActive::fsr31, true, false, false, false}, PendingAction::keepSingle, false},
        {"start with FSR and prepared ready temporal draws temporal first",
         {false, UpscaleActive::off, UpscaleActive::fsr31, false, true, true, true}, PendingAction::keepTemporal, false},
        {"start with FSR and pending temporal detail waits instead of jumping through off",
         {false, UpscaleActive::off, UpscaleActive::fsr31, false, true, false, true}, PendingAction::hold, false},
        {"start with FSR and unprepared temporal draws off first",
         {false, UpscaleActive::off, UpscaleActive::fsr31, false, false, false, true}, PendingAction::keepOff, false},
        {"start with FSR and no ready off history waits without held picture",
         {false, UpscaleActive::off, UpscaleActive::fsr31, false, false, false, false}, PendingAction::hold, false},
        {"FSR retiring for tight budget holds rather than jumping to a third technique",
         {true, UpscaleActive::fsr31, UpscaleActive::fsr31, false, true, false, false}, PendingAction::hold, true},
        {"FSR encountering a later material camera draws spatial while compiling",
         {true, UpscaleActive::fsr31, UpscaleActive::fsr31, false, true, false, false, true, true}, PendingAction::keepSingle, false},
        {"FSR encountering a later camera on stock-only view holds until stock restores",
         {true, UpscaleActive::fsr31, UpscaleActive::fsr31, false, true, false, false, true, false}, PendingAction::hold, true},
        {"FSR encountering a later camera with stock history draws off while compiling",
         {true, UpscaleActive::fsr31, UpscaleActive::fsr31, false, false, false, true, true, false}, PendingAction::keepOff, false},
        {"start with temporal waits for its own history without drawing off",
         {false, UpscaleActive::off, UpscaleActive::temporal, false, true, false, true}, PendingAction::hold, false},
        {"start with off draws off when ready",
         {false, UpscaleActive::off, UpscaleActive::off, false, false, false, true}, PendingAction::keepOff, false},
    };
    for (const auto& row : table) {
        const auto got = choosePending(row.input);
        check(got.action == row.action && got.preparing && got.heldLastPicture == row.held &&
                  got.reason == UpscaleReason::notPrepared, row.name);
    }
    // Verify multi-step sequences never jump through a third technique.
    const auto activeFor = [](PendingAction a) {
        return a == PendingAction::keepOff ? UpscaleActive::off
             : a == PendingAction::keepTemporal ? UpscaleActive::temporal
             : a == PendingAction::keepFsr ? UpscaleActive::fsr31 : UpscaleActive::single;
    };
    // Sequence 1: Off -> Quality (preparing) -> FSR (only Off and FSR).
    const auto offToFsr = choosePending({true, UpscaleActive::off, UpscaleActive::fsr31, true, true, true, true});
    check(activeFor(offToFsr.action) == UpscaleActive::off, "Off to FSR never jumps through temporal");
    // Sequence 2: Start(Quality, temporal prepared) -> Temporal -> FSR (never draws Off).
    const auto startTemp0 = choosePending({false, UpscaleActive::off, UpscaleActive::fsr31, false, true, false, true});
    const auto startTemp1 = choosePending({false, UpscaleActive::off, UpscaleActive::fsr31, false, true, true, true});
    const auto startTemp2 = choosePending({true, UpscaleActive::temporal, UpscaleActive::fsr31, true, true, true, true});
    check(startTemp0.action == PendingAction::hold && !startTemp0.heldLastPicture &&
          activeFor(startTemp1.action) == UpscaleActive::temporal &&
          activeFor(startTemp2.action) == UpscaleActive::temporal,
          "start with mode and prepared temporal goes directly Temporal -> FSR");
    // Sequence 3: Start(Quality, temporal unprepared) -> Off -> FSR (never draws Temporal or Spatial).
    const auto startOff0 = choosePending({false, UpscaleActive::off, UpscaleActive::fsr31, false, false, false, true});
    const auto startOff1 = choosePending({true, UpscaleActive::off, UpscaleActive::fsr31, true, false, false, true});
    check(activeFor(startOff0.action) == UpscaleActive::off && activeFor(startOff1.action) == UpscaleActive::off,
          "start with mode without temporal goes directly Off -> FSR");
    // Sequence 4: Quality -> Performance -> Off -> Temporal -> Quality.
    check(choosePending({true, UpscaleActive::fsr31, UpscaleActive::fsr31, true, true, false, false}).action == PendingAction::keepFsr &&
          choosePending({true, UpscaleActive::fsr31, UpscaleActive::off, true, true, false, false}).action == PendingAction::keepFsr &&
          choosePending({true, UpscaleActive::off, UpscaleActive::temporal, true, true, false, true}).action == PendingAction::keepOff &&
          choosePending({true, UpscaleActive::temporal, UpscaleActive::fsr31, true, true, true, true}).action == PendingAction::keepTemporal,
          "Quality -> Performance -> Off -> Temporal -> Quality keeps prior technique at every pending step");
}
} // namespace

int main() {
    sizesAndJitter();
    preparationState();
    temporalRestoration();
    pendingTransitions();
    memoryAndLimits();
    automaticAvailability();
    photometricSelection();
    combinationDetails();
    refusalDetails();
    selectionAndRecovery();
    resetsAndErrors();
    viewCommitAndRecovery();
    std::printf("upscaling plan: %u failure(s)\n", failures);
    return failures ? 1 : 0;
}
