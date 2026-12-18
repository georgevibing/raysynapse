#include "quality-plan.hpp"
#include <string_view>
#include <iostream>

namespace {
using namespace model_viewer;
using enum QualityPreset;
using enum QualityFallback;

void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

void reject(auto call) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Bad input accepted");
}

void controls() {
    const auto base = resolveQualityPlan({});
    check(base.requested == balanced && base.effective == balanced &&
              base.extent == RenderExtent{1280, 720} && base.maxRenderEdge == 1440 &&
              base.shadowResolution == 1024 && base.sceneSamples == 1 && !base.photometric && !base.stage &&
              !base.fallback() && !base.viewportClamped(),
          "Default control");
    for (auto preset : {performance, balanced, high, cinematic, reference})
        check(parseQualityPreset(qualityPresetName(preset)) == preset, "Preset round trip");
    check(parseQualityPreset("cinematic") == cinematic && !parseQualityPreset("") &&
              !parseQualityPreset("ultra"),
          "Preset parsing");
    check(presetFromQualityTier(-1) == performance && presetFromQualityTier(1) == balanced &&
              presetFromQualityTier(9) == high,
          "Legacy tiers");
    for (bool stage : {false, true}) {
        for (bool four : {false, true}) {
            const auto ref = resolveQualityPlan({reference, {1920, 1080}, stage, {2048, 2048, four}});
            check(ref.requested == reference && !ref.runnable() && !ref.fallback() && !ref.effective &&
                      ref.reason == offlineReferenceOnly && ref.sceneSamples == 0 &&
                      ref.extent == RenderExtent{0, 0},
                  "Reference must never substitute a player preset");
        }
    }
}

void limits() {
    QualitySession session;
    const auto before = session.plan();
    reject([&] { (void)session.resize(0, 720); });
    reject([&] { (void)session.resize(1280, 0); });
    reject([&] { (void)session.setCapabilities({0, 1024, true}); });
    reject([&] { (void)session.setCapabilities({1024, 0, true}); });
    reject([&] { (void)session.select(static_cast<QualityPreset>(99)); });
    check(session.plan() == before, "Invalid input changed state");
    const auto blocked = session.setCapabilities({2048, 31, true});
    check(!blocked.plan.runnable() && blocked.plan.reason == shadowMinimum && !blocked.resetHistory,
          "Device cannot allocate minimum shadow map");
    const auto tiny = session.setCapabilities({640, 32, true});
    check(tiny.rebuildPipeline && tiny.plan.effective == performance &&
              tiny.plan.extent == RenderExtent{640, 360} && tiny.plan.shadowResolution == 32 &&
              tiny.plan.fallback() && tiny.plan.reason == deviceLimits,
          "Low cap");
    const auto small = resolveQualityPlan({high, {800, 600}, false, {960, 2048, false}});
    check(small.effective == high && !small.fallback() && !small.viewportClamped(), "Small viewport fits");
    const auto cap = resolveQualityPlan({cinematic, {1080, 1920}, false, {1440, 1024, false}});
    check(cap.requested == cinematic && cap.effective == balanced && cap.extent == RenderExtent{810, 1440} &&
              cap.shadowResolution == 1024 && cap.reason == missing4xAndLimits && cap.sceneSamples == 1,
          "Multiple fallback reasons or portrait aspect lost");
}

void switches() {
    QualitySession s({cinematic, {1920, 1080}, false, {2048, 2048, true}});
    check(s.plan().sceneSamples == 4 && s.plan().photometric && !s.plan().fallback(), "Cinematic request");
    const auto down = s.select(performance);
    check(down.plan.extent == RenderExtent{960, 540} && down.plan.shadowResolution == 512 &&
              down.rebuildPipeline && down.resetHistory && !down.resizeOnly && down.plan.viewportClamped() &&
              !down.plan.fallback(),
          "Normal profile clamp differs from fallback");
    const auto same = s.resize(2560, 1440);
    check(!same.resetHistory && !same.resizeOnly && !same.rebuildPipeline, "No change after clamp");
    const auto up = s.select(cinematic);
    check(up.plan.extent == RenderExtent{2048, 1152} && up.plan.shadowResolution == 2048 &&
              up.rebuildPipeline,
          "Original viewport lost");
    const auto shrink = s.resize(1280, 720);
    check(shrink.resizeOnly && !shrink.rebuildPipeline && shrink.resetHistory, "Resize only");
    check(s.setStage(true).rebuildPipeline && s.setStage(false).rebuildPipeline, "Stage page change at 4x");
    const auto missing = s.setCapabilities({2048, 2048, false});
    check(missing.plan.effective == high && missing.plan.reason == missingPhotometric4x &&
              missing.plan.sceneSamples == 1 && missing.rebuildPipeline,
          "Missing MSAA");
    const auto stage = s.setStage(true);
    check(!stage.plan.runnable() && stage.plan.reason == stageRequires4x && !stage.rebuildPipeline &&
              !stage.resizeOnly && !stage.plan.fallback(),
          "Stage cannot use a 1x substitute");
    const auto restore = s.setCapabilities({2048, 2048, true});
    check(restore.rebuildPipeline && restore.plan.effective == cinematic && restore.plan.stage,
          "Capability recovery");
    const auto forced = s.select(balanced);
    check(forced.plan.effective == balanced && forced.plan.photometric && forced.plan.sceneSamples == 4 &&
              forced.plan.shadowResolution == 1024,
          "Stage sampling independent of budget");
    check(!s.select(reference).plan.runnable() && s.select(balanced).rebuildPipeline, "Reference recovery");
    check(s.setStage(false).plan == resolveQualityPlan({}), "Default control not restored");
}

void aliasesAndShaders() {
    check(parseQualityPreset("low") == performance && parseQualityPreset("Low") == performance,
          "Low alias");
    check(parseQualityPreset("standard") == balanced && parseQualityPreset("Standard") == balanced,
          "Standard alias");
    check(legacyQualityIndex(performance) == 0 && legacyQualityIndex(balanced) == 1 &&
              legacyQualityIndex(high) == 2 && legacyQualityIndex(cinematic) == 2,
          "Legacy index mapping");

    const auto exists = [](const char*) { return true; };
    for (bool web : {false, true}) {
        for (bool pages : {false, true}) {
            check(photometricPrograms(web, pages, exists), "Complete shader set rejected");
            const auto absent = [&](std::string_view missing) {
                return !photometricPrograms(web, pages, [&](std::string_view name) { return name != missing; });
            };
            check(absent(web ? "physical-resolve4-ps.wgsl" : "physical-resolve4-ps.dxil"), "Missing resolve");
            check(absent(web ? "physical-light-ps.wgsl" : "physical-light-ps.dxil"), "Missing light shader");
            check(absent("physical-scene-vs.dxil") == !web, "Native photometric vertex shader");
            check(absent(web ? "physical-scene-ps.wgsl" : "physical-scene-ps.dxil") == !pages,
                  "Non-page receiver");
            check(absent(web ? "physical-center-pages-ps.wgsl" : "physical-center-pages-ps.dxil") == pages &&
                      absent(web ? "page-vs.wgsl" : "page-vs.dxil") == pages &&
                      absent(web ? "page-ps.wgsl" : "page-ps.dxil") == pages,
                  "Stage shadow-page programs");
        }
    }
}

void transactionalRecovery() {
    QualitySession session({balanced, {1920, 1080}, false, {2048, 2048, true}});
    const auto initial = session.plan();
    check(initial.effective == balanced && initial.extent == RenderExtent{1440, 810} &&
              initial.shadowResolution == 1024 && initial.sceneSamples == 1,
          "Initial transactional baseline");

    // Reference is offline-only: blocked before any pipeline allocation is attempted.
    bool called = false;
    const auto blockedRef = tryCommitQuality(
        session, [](QualitySession& c) { return c.select(reference); },
        [&](const QualityTransition&) {
            called = true;
            return true;
        });
    check(!blockedRef.applied && blockedRef.blocked && !called && session.plan() == initial &&
              blockedRef.transition.plan.reason == offlineReferenceOnly,
          "Reference must block without invoking setup or mutating session");

    // Failed allocation (exception) preserves previous working selection.
    const auto failedAlloc = tryCommitQuality(
        session, [](QualitySession& c) { return c.select(cinematic); },
        [](const QualityTransition&) -> bool {
            throw std::runtime_error("Simulated 4x MSAA allocation failure");
        });
    check(!failedAlloc.applied && !failedAlloc.blocked && session.plan() == initial &&
              failedAlloc.error == "Simulated 4x MSAA allocation failure",
          "Throwing allocation must preserve previous selection");

    // Failed allocation (false return) preserves previous working selection.
    const auto rejectedAlloc = tryCommitQuality(
        session, [](QualitySession& c) { return c.select(high); },
        [](const QualityTransition&) { return false; });
    check(!rejectedAlloc.applied && !rejectedAlloc.blocked && session.plan() == initial,
          "Failed setup must preserve previous selection");

    // Successful Cinematic commit.
    const auto okCinematic = tryCommitQuality(
        session, [](QualitySession& c) { return c.select(cinematic); },
        [](const QualityTransition& t) {
            return t.rebuildPipeline && t.plan.effective == cinematic && t.plan.sceneSamples == 4 &&
                   t.plan.extent == RenderExtent{1920, 1080} && t.plan.shadowResolution == 2048;
        });
    check(okCinematic.applied && session.plan().effective == cinematic && session.plan().sceneSamples == 4,
          "Cinematic commit failed");

    // Deterministic fallback when 4x photometric shaders become unavailable.
    const auto fallbackHigh = tryCommitQuality(
        session, [](QualitySession& c) { return c.setCapabilities({2048, 2048, false}); },
        [](const QualityTransition& t) {
            return t.rebuildPipeline && t.plan.effective == high && t.plan.fallback() &&
                   t.plan.reason == missingPhotometric4x && t.plan.sceneSamples == 1;
        });
    check(fallbackHigh.applied && session.plan().effective == high &&
              session.plan().reason == missingPhotometric4x,
          "Deterministic fallback to High failed");

    // Stage without 4x is blocked and preserves active High selection.
    const auto beforeStage = session.plan();
    const auto blockedStage = tryCommitQuality(
        session, [](QualitySession& c) { return c.setStage(true); },
        [](const QualityTransition&) { return true; });
    check(!blockedStage.applied && blockedStage.blocked && session.plan() == beforeStage &&
              blockedStage.transition.plan.reason == stageRequires4x,
          "Stage without 4x must block and preserve active plan");

    // Restore 4x capability, enable stage, and verify stage stays at 4x even on Performance.
    const auto restored4x = tryCommitQuality(
        session,
        [](QualitySession& c) {
            (void)c.setCapabilities({2048, 2048, true});
            return c.setStage(true);
        },
        [](const QualityTransition& t) { return t.plan.stage && t.plan.sceneSamples == 4; });
    check(restored4x.applied && session.plan().stage && session.plan().sceneSamples == 4,
          "Stage restore with 4x failed");

    const auto stagePerf = tryCommitQuality(
        session, [](QualitySession& c) { return c.select(performance); },
        [](const QualityTransition& t) {
            return t.plan.effective == performance && t.plan.stage && t.plan.sceneSamples == 4 &&
                   t.plan.extent == RenderExtent{960, 540} && t.plan.shadowResolution == 512;
        });
    check(stagePerf.applied && session.plan().sceneSamples == 4 &&
              session.plan().extent == RenderExtent{960, 540},
          "Stage must remain 4x on Performance");

    // Raising back to Cinematic restores full 1920x1080 extent.
    const auto stageBack = tryCommitQuality(
        session, [](QualitySession& c) { return c.select(cinematic); },
        [](const QualityTransition& t) {
            return t.plan.effective == cinematic && t.plan.extent == RenderExtent{1920, 1080};
        });
    check(stageBack.applied && session.plan().extent == RenderExtent{1920, 1080},
          "Full viewport detail not restored after Performance");
}
} // namespace

int main() {
    try {
        controls();
        limits();
        switches();
        aliasesAndShaders();
        transactionalRecovery();
        std::cout << "quality-plan-tests passed\n";
    } catch (const std::exception& e) {
        std::cerr << "quality-plan-tests failed: " << e.what() << '\n';
        return 1;
    }
}
