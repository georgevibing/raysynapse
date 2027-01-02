// SPDX-License-Identifier: MIT
#include "../../passes/temporal.hpp"
#include "../../passes/reflection.hpp"
#include "../../transport.hpp"
#include "../../passes/upscale-bridge.hpp"
#include "../../passes/fog.hpp"
#include "../../passes/occlusion.hpp"
#include "../../passes/view-constants.hpp"
#include "../../passes/reflection-trace.hpp"
#include "recorded.hpp"
#include <algorithm>
#include <cstdio>

namespace {
using namespace raysynapse::gpu::passes::temporal;

void check(bool good, const char* message) {
    if (!good)
        throw std::runtime_error(message);
}

void reflections() {
    using namespace raysynapse::gpu;
    passes::reflection::History state;
    Effects settings{.reflections = 1};
    const raysynapse::render::Perspective eye{};
    const glm::uvec2 size{307, 209};
    const auto attempt = [&](bool cut, float gain, glm::uvec2 extent) {
        return passes::reflection::prepare(state, passes::reflection::strength(settings), eye, gain, extent, cut, {});
    };
    auto first = attempt(false, 2, size);
    check(first.active && !first.usable && first.index == 0, "Cold trace read history");
    first.submitted(state);
    const auto discarded = attempt(false, 3, size);
    const auto retry = attempt(false, 4, size);
    const auto trace = retry.constants(state, eye, settings.screenReflections, {192, 128}, 6, true, false);
    const auto wet = retry.constants(state, eye, settings.screenReflections, {192, 128}, 6, true, true);
    check(trace.march.y > 0 && wet.march.y == -trace.march.y && wet.forward.w == trace.forward.w,
          "Wet reflections must switch march mode without advancing time");
    check(discarded.index == 1 && retry.usable && trace.forward.w == 1 && trace.eye.w == .5f &&
              trace.viewport == glm::uvec4(192, 128, 307, 209), "Refused trace advanced history");
    retry.submitted(state);
    check(state.frame == 2 && state.source.gain == 4, "Missing accepted reflection");
    // A cut only takes effect when the camera is submitted. The same
    // decision invalidates the sampled source and restarts the march.
    const auto expect = [&](bool fsr, bool reset, passes::reflection::Source live, bool cuts) {
        const auto candidate = attempt(passes::reflection::cut(false, fsr, reset, live), 5, size);
        check(candidate.usable == !cuts && candidate.index == (cuts ? 0u : 2u), "Wrong reflection continuity");
    };
    expect(false, true, {}, false);
    expect(true, true, {}, true);
    expect(false, false, {.valid = false}, true);
    expect(false, false, {.previous = false}, false);
    expect(true, false, {.previous = false}, true);
    expect(false, false, {.enlarged = true}, true);
    expect(false, false, {.wasEnlarged = true}, true);
    expect(true, false, {.wasEnlarged = true, .enlarged = true}, false);
    const auto cut = attempt(passes::reflection::cut(true, false, false), 5, size);
    check(!cut.usable && !cut.index && !attempt(false, 6, {308, 209}).usable, "Stale reflection after cut or resize");
    check(attempt(false, 6, size).index == 2, "Unsubmitted cut rewound history");
    cut.submitted(state);
    settings.measurement = Measurement::illuminance;
    auto meter = attempt(false, 7, size);
    check(!meter.active && !meter.usable, "Measurement read reflected colour");
    meter.submitted(state);
    settings.measurement = Measurement::none;
    const auto resumed = attempt(false, 8, size);
    check(!resumed.usable && resumed.index == 1, "Measurement consumed a reflection sample");
}

void sampling() {
    using namespace raysynapse::gpu;
    using raysynapse::render::ViewInput;
    auto scene = detail::temporalViewport(TemporalScale::percent67, 257, 129);
    check(scene.width == 173 && scene.height == 87, "Truncated odd scene size");

    ViewInput input{};
    scene.splitCoverage = true;
    detail::cameraJitter(input, scene, TemporalHistory::surface, 1, false);
    check(input.period == 256 && input.sobol && input.movingPeriod == ViewInput{}.period,
          "Lost regular pan cycle for split coverage");
    scene.splitCoverage = false;
    input = {};
    detail::cameraJitter(input, scene, TemporalHistory::surface, 1, true);
    check(input.period == 256 && !input.sobol && input.movingPeriod == ViewInput{}.period,
          "Changed solid foreground sampling");
    input = {};
    detail::cameraJitter(input, scene, TemporalHistory::surface, 1, false);
    check(input.period == 256 && input.sobol && !input.movingPeriod, "Plain surface sampling");
    input = {.period = 13, .movingPeriod = 5};
    detail::cameraJitter(input, scene, TemporalHistory::surface, 1, false);
    check(input.period == 13 && !input.sobol && input.movingPeriod == 5, "Custom cycle overwritten");
    input = {.jitterScale = .5f};
    detail::cameraJitter(input, scene, TemporalHistory::output, 4, false);
    check(input.jitterScale == .125f, "Four-sample jitter");
    input.sobol = true;
    detail::cameraJitter(input, scene, TemporalHistory::output, 4, false);
    check(input.jitterScale == .125f, "Scaled custom Sobol jitter");
    input = {};
    detail::cameraJitter(input, {}, TemporalHistory::surface, 4, false);
    check(input.period == ViewInput{}.period && input.jitterScale == 1 && !input.sobol, "Scaled stock jitter");

    check(detail::historyAge(9, TemporalTechnique::shared, true) == 0 &&
              detail::historyAge(9, TemporalTechnique::single, false) == 0 &&
              detail::historyAge(9, TemporalTechnique::stock, false) == 10 &&
              detail::historyAge(UINT32_MAX, TemporalTechnique::shared, false) == UINT32_MAX,
          "Temporal age did not reset or saturate");
}

void sharing() {
    using namespace raysynapse::gpu;
    using Shares = std::vector<std::uint64_t>;
    static_assert(targetBudget == 805306368 && windowBudget == 268435456);
    constexpr RenderTarget hd{1920, 1080}, uhd{3840, 2160}, tiny{64, 32};
    constexpr std::uint64_t binding = 1u << 27, small = 16588800, large = 82944000, page = 65536;
    const auto share = [&](std::vector<RenderTarget> views, std::uint64_t room, std::uint64_t left, Shares expected,
                           const char* message, std::uint64_t unit = 1, TemporalHistory tier = TemporalHistory::automatic) {
        check(shareTargets(views, room, tier, binding, unit) == expected && room == left, message);
    };
    // Room for two and a half. The last view goes without, not the first.
    share({hd, hd, hd}, 5 * small, small, {small, small, 0}, "An earlier view lost its history to a later one");
    share({hd, hd, hd}, 6 * small, 0, {small, small, small}, "The exact room did not serve three views");
    share({hd, hd, hd}, 6 * small - 1, 2 * small - 1, {small, small, 0}, "One missing byte still served three views");
    // A device that rounds each buffer up needs the rounded room.
    constexpr auto rounded = pairBytes(small, page);
    static_assert(rounded == 33292288 && pairBytes(small) == 2 * small && pairBytes(page, page) == 2 * page && !pairBytes(0, page));
    share({hd, hd, hd}, 5 * rounded / 2, rounded / 2, {small, small, 0}, "Rounded buffers changed the order", page);
    share({hd, hd, hd}, 3 * rounded, 0, {small, small, small}, "The exact rounded room did not serve three views", page);
    share({hd, hd, hd}, 3 * rounded - 1, rounded - 1, {small, small, 0}, "Rounding was not charged", page);
    // With 170 MiB two small pairs fit. A large first one would leave the second with nothing.
    share({hd, hd}, 170u << 20, (170u << 20) - 2 * rounded, {small, small}, "A surplus was spent before every view had its share", page);
    share({hd, hd}, 2 * (large + small), 0, {large, small}, "The first view did not get the surplus");
    share({hd, hd}, 2 * (large + small) - 1, 2 * large - 2 * small - 1, {small, small}, "The larger history overran the room");
    share({hd, hd}, 4 * large, 4 * large - 4 * small, {small, small}, "The smaller tier was not kept", 1, TemporalHistory::output);
    // A view that cannot fit leaves the room to the next. An empty one takes nothing.
    share({uhd, hd}, 4 * small, 2 * small, {0, small}, "A view too large for the room blocked a smaller one");
    share({{}, hd, {}, hd}, 4 * small, 0, {0, small, 0, small}, "A view without stock pictures was charged");
    share({}, 7, 7, {}, "An empty group was charged");
    share({uhd}, targetBudget, targetBudget - 8 * small, {4 * small}, "One binding exceeded its limit");

    // The limit of larger histories counts every history of the group. The small ones stay where they exceed it.
    const std::array two{hd, hd};
    Shares each{small, small};
    std::uint64_t spare = 10 * large;
    enlarge(two, each, spare, TemporalHistory::automatic, binding, 1, 2 * (large + small) - 1);
    check(each == Shares{small, small} && spare == 10 * large, "A larger history exceeded the limit of its group");
    enlarge(two, each, spare, TemporalHistory::automatic, binding, 1, 2 * (large + small));
    check(each == Shares{large, small} && spare == 8 * large + 2 * small, "The exact limit of a group did not hold a larger history");
    enlarge(two, each, spare, TemporalHistory::automatic, binding, 1, 0);
    check(each == Shares{large, small} && spare == 8 * large + 2 * small, "A limit took a history away");
    const auto alone = [&](std::uint64_t available, std::uint64_t larger) {
        return historyBytes(hd, TemporalHistory::automatic, binding, 1, available, larger);
    };
    check(alone(2 * large, 2 * large) == large && alone(2 * large, 2 * large - 1) == small && alone(2 * large - 1, UINT64_MAX) == small &&
              alone(2 * small, 0) == small && alone(2 * small - 1, UINT64_MAX) == 0,
          "A single view does not follow both limits");

    // An optional part that does not fit leaves every history and the room alone.
    std::uint64_t room = 2 * small + 100;
    const std::array views{hd, tiny};
    const auto kept = shareTargets(views, room, TemporalHistory::output, binding);
    check(kept == Shares{small, 0} && room == 100, "Wrong room for the mirrors");
    check(!take(room, 101) && room == 100, "A mirror that does not fit was charged");
    check(!take(room, 0) && room == 100, "An absent mirror was granted");
    check(take(room, 100) && !room && !take(room, 1), "The exact room did not hold a later mirror");
}

// The images of a target where the driver is not asked, as docs/display.md counts them.
static_assert(targetBytes({1920, 1080}, 1, false) == 40 * 1920 * 1080 && targetBytes({1920, 1080}, 4, false) == 100 * 1920 * 1080);
static_assert(targetBytes({1920, 1080}, 4, true) == 100 * 1920 * 1080 + raysynapse::gpu::detail::reflectionBytes(1920, 1080));

// What each effect takes from the view before, on every API.
void viewHistory() {
    using namespace raysynapse::gpu;
    using passes::view::History;
    const auto occlusion = [](bool cut) {
        AmbientOcclusion settings;
        settings.enabled = true;
        detail::OcclusionTrack track;
        const detail::OcclusionCamera camera{};
        detail::occlusionRecorded(track, settings, 64, 32, detail::occlusionStep(track, settings, 64, 32, true, false, camera, true));
        return detail::occlusionStep(track, settings, 64, 32, cut, false, camera, true);
    };
    const Fog medium{.extinction = .02f};
    const raysynapse::render::Perspective eye{.eye = {0, 1, 0}, .forward = {0, 0, -1}, .fovY = 1, .aspect = 2, .nearClip = .1f, .farClip = 100};
    const auto fog = [&](bool cut) {
        const passes::fog::Inputs in{{64, 32}, 8, 16, 1, cut, {}, 0};
        const auto first = passes::fog::prepare(medium, eye, {{}, {}, 0, 0, false, false}, in);
        return passes::fog::prepare(medium, eye, {{true, {64, 32}, first.basis, medium, 1}, first.grid, 1, 0, true, true}, in);
    };
    constexpr History steady, unseen{.drawn = false}, sharper{.picture = false};
    static_assert(steady.color() && !unseen.color() && !sharper.color());
    check(occlusion(steady.cutsOcclusion(false)).apply && fog(steady.cutsFog(false)).history, "A steady view lost its history");
    // New detail images for the resolve start the picture again. The air and the shade of corners go on.
    check(occlusion(sharper.cutsOcclusion(false)).apply && fog(sharper.cutsFog(false)).history, "A sharper picture restarted fog or occlusion");
    check(!occlusion(unseen.cutsOcclusion(false)).apply, "Occlusion read a view that nobody kept");
    for (const auto& last : {steady, unseen, sharper})
        check(!occlusion(last.cutsOcclusion(true)).apply && !fog(last.cutsFog(true)).history, "A cut kept a history");
}

void publication() {
    using raysynapse::gpu::detail::OutputTrack;
    OutputTrack track(2);
    ExposureFrame frame;
    for (unsigned i = 1; i <= 3; ++i) {
        const auto pre = frame.begin(track, 0, 2, i == 1, true);
        check(pre == 2 && frame.frames() == i && track.views[0].frames == i - 1,
              "Early exposure publication");
        frame.submitted(track);
    }
    track.read(0, {.gain = 6, .frame = 1});
    const auto control = track;
    {
        ExposureFrame prefix;
        check(prefix.begin(track, 0, 8, true, true) == 8 && prefix.frames() == 4, "Cut ignored");
        // The camera is still waiting. Only a scene prefix is sent.
    }
    check(track.views[0].cut == 1 && track.views[0].frames == 3 && track.views[0].used == 2,
          "Scene prefix consumed a picture");
    auto reference = control;
    const auto expected = reference.begin(0, 4, false, true);
    const auto scale = reference.historyScale(0, expected);
    check(frame.begin(track, 0, 4, false, true) == expected && expected == 6 && frame.scale == scale &&
              scale == 3 && frame.frames() == 4,
          "Retry differed from no-attempt exposure");
    frame.submitted(track);
    check(track.views[0].frames == 4 && track.views[0].used == 6 && track.views[1].frames == 0,
          "Publication crossed view slots");
    frame.begin(track, 1, 7, true, false);
    track.forget(1);
    frame.submitted(track);
    check(track.views[1].frames == 0 && track.views[1].generation == 1, "Retired generation published");
    check(frame.begin(track, 0, 5, true, false) == 5 && frame.frames() == 5, "Manual exposure");
    frame.submitted(track);
    check(track.views[0].cut == 5 && track.views[0].frames == 5 && track.views[0].used == 5, "Submitted cut");
}

void filters() {
    check(!Feedback::recoversEdges(7) && Feedback::recoversEdges(8) && Feedback::recoversEdges(11) &&
              !Feedback::recoversEdges(12), "Edge recovery mode boundaries");
    raysynapse::gpu::detail::Constants scene{};
    scene.finishBloom.w = 3;
    scene.spare[0].x = 1;
    for (bool split : {false, true}) {
        const auto layer = Feedback::foreground(scene, 641, 479, split);
        check(layer.finishBloom.w == 7 && scene.finishBloom.w == 3 && scene.spare[0].x == 1 &&
                  layer.spare[0].x == 0 && layer.reserved[2].z == 641 && layer.reserved[2].w == 479 &&
                  layer.reserved[3].w == (split ? -1.f : -2.f), "Foreground altered the base camera");
    }
    const auto mode = [](Feedback filter) {
        float bloom = 3, weight = .75f;
        glm::vec4 size{1, 2, 3, 4};
        filter.configure(bloom, weight, size, 641, 479);
        check(size == glm::vec4(1, 2, 641, 479), "Detail viewport");
        check(weight == (filter.resetDetail ? 0.f : .75f), "Detail reset");
        return bloom - 3;
    };
    check(mode({}) == 4 && mode({.recoverEdges = true}) == 8, "Stock filter");
    check(mode({.enhanced = true, .splitCoverage = true}) == 12, "Changed surfaces");
    check(mode({.enhanced = true, .splitCoverage = true, .unchangedSurfaces = true}) == 20, "Split history");
    check(mode({.enhanced = true,
                .splitCoverage = true,
                .unchangedSurfaces = true,
                .accumulate = true,
                .resetDetail = true}) == 28,
          "Accumulation");
}

void projection() {
    const auto last = Sample::from({0, 0}, 640, 360, 1, 2);
    const auto next = Sample::from({.5f / 640, -.25f / 360}, 640, 360, 1.25, 4);
    const auto frame = camera(next, last, {1, 2}, {2, 1}, 18, false, false);
    check(frame.jitter == std::array{.5f, -.25f} && frame.previousJitter == last.jitter &&
              frame.jitterPhaseCount == 18 && frame.deltaTime == .25f && frame.deltaPreExposure == 2,
          "Pixel jitter, time or exposure ratio");
    check(frame.deviceToViewDepth == std::array{2.f, -2.f, 2.f, 1.f} && !frame.invertedDepth && !frame.reset,
          "Forward depth");
    const auto reversed = camera(next, next, {1, 2}, {2, 1}, 8, true, true);
    check(reversed.invertedDepth && reversed.reset &&
              reversed.deviceToViewDepth == std::array{-1.f, 2.f, 2.f, 1.f} &&
              reversed.previousJitter == next.jitter && reversed.deltaTime == 0 &&
              reversed.deltaPreExposure == 1,
          "Reset or reversed depth");
    check(next.elapsed(4) == 1 && next.elapsed(0) == 0, "Delta time bounds");
}
template <class F> void reject(F attempt) {
    try {
        attempt();
    } catch (const std::logic_error&) {
        return;
    }
    throw std::runtime_error("Invalid upscale input accepted");
}

void bridge() {
    using namespace raysynapse::gpu::passes::bridge;
    using Active = raysynapse::gpu::UpscaleActive;
    const auto source = prepare({129, 65}, {256, 150}, true, false);
    check(source.fromFsr && !source.photometric && source.output == Extent{256, 150} &&
              groups(source.render) == Extent{17, 9},
          "Compose and snapshot grid");
    const auto spatial = prepare({64, 64}, {96, 96}, false, true);
    check(!spatial.fromFsr && spatial.photometric, "Spatial source");
    reject([] { (void)prepare({65, 64}, {64, 64}, true, true); });
    reject([] { (void)groups({0, 64}); });

    check(split(Active::dlss, false, false, true) == Split::biasHint, "DLSS bias mask");
    for (auto active : {Active::fsr4, Active::fsr31Runtime})
        check(split(active, true, true, false) == Split::reactiveAndComposition, "Signed FSR masks");
    reject([] { (void)split(Active::fsr31, true, true, false); });
    reject([] { (void)split(Active::fsr4, true, false, false); });
    reject([] { (void)split(Active::dlss, true, true, false); });
    reject([] { (void)split(Active::dlss, false, false, false); });

    const auto off = masks(false, true, true, true, true);
    check(!off.snapshot && !off.saveReflection && !off.composite && !off.volumes, "No reconstruction");
    const auto mirror = masks(true, false, false, false, true);
    check(mirror.snapshot && mirror.saveReflection && !mirror.composite, "Reflection-only snapshot");
    const auto all = masks(true, true, true, true, true);
    check(all.snapshot && all.saveReflection && all.composite && all.volumes, "Snapshot reuse");
    const auto bias = masks(true, true, true, true, true, true);
    check(!bias.snapshot && !bias.saveReflection && !bias.composite && bias.volumes,
          "Bias mask has no snapshot");
}

void maskOrder() {
    using namespace raysynapse::gpu::passes::bridge;
    std::string calls;
    const auto begin = [&](Masks& work) {
        work.begin(true, true, [&] { calls += 'r'; }, [&] { calls += 'c'; }, [&] { calls += 'p'; });
    };
    const auto finish = [&](Masks& work) {
        work.finish([&] { calls += 'm'; }, [&] { calls += 's'; }, [&] { calls += 'v'; });
    };
    auto active = masks(true, true, true, true, true);
    reject([&] { finish(active); });
    check(calls.empty(), "Composite ran before the snapshot");
    begin(active);
    reject([&] { begin(active); });
    finish(active);
    reject([&] { finish(active); });
    check(calls == "rcpmvs", "Reflection, clouds, picture, composite, volume and save order");

    calls.clear();
    auto interrupted = masks(true, true, false, false, true);
    begin(interrupted);
    reject([&] {
        interrupted.finish([] { throw std::logic_error("Failed composite"); },
                           [&] { calls += 's'; }, [] {});
    });
    reject([&] { finish(interrupted); });
    check(calls == "rcp", "Failed composite overwrote the snapshot");
    calls.clear();
    auto retry = masks(true, true, false, false, true);
    retry.begin(false, false, [&] { calls += 'r'; }, [&] { calls += 'c'; }, [&] { calls += 'p'; });
    finish(retry);
    check(calls == "pms", "Cold retry read the old reflection");

    calls.clear();
    auto none = masks(false, true, true, true, true);
    begin(none);
    finish(none);
    check(calls.empty(), "An inactive provider recorded masks");
    auto hint = masks(true, true, true, true, true, true);
    begin(hint);
    finish(hint);
    check(calls == "rcv", "Bias mask borrowed the composite picture");
}

void coverage() {
    using namespace raysynapse::gpu::passes::bridge;
    raysynapse::gpu::detail::VolumeFrame gas;
    gas.jobs.resize(5);
    for (auto& job : gas.jobs) {
        job.visible = true;
        job.rect = {{-1, 2}, {70, 20}};
    }
    gas.jobs[0].visible = false;
    gas.jobs[1].rect.low.y = 25;
    gas.jobs[3].view.sparks.x = 1;
    using Rect = std::array<unsigned, 4>;
    std::vector<Rect> seen;
    const auto mark = [&](Rect area) { seen.push_back(area); };
    reactive(gas, {64, 32}, Coverage::clear, mark);
    check(seen == std::vector<Rect>{{0, 2, 64, 18}, {0, 0, 64, 32}}, "Attachment clear coverage");
    seen.clear();
    reactive(gas, {64, 32}, Coverage::draw, mark);
    check(seen == std::vector<Rect>{{0, 2, 64, 18}, {0, 0, 64, 32}, {0, 2, 64, 18}}, "Coverage draw count");
}

void routes() {
    using namespace raysynapse::gpu;
    using passes::mixed::Resolve;
    using enum UpscaleActive;
    const auto draw = [](UpscaleActive active, bool prepared, bool stock, bool vendor, bool spatial) {
        return route(active, prepared, stock, [&] { return vendor; }, [&] { return spatial; });
    };
    for (const auto active : {off, dlss, fsr4, fsr31Runtime, fsr31, UpscaleActive::temporal, stock, single})
        check(draw(active, false, false, true, true) == Resolve::stock, "A view without its upscaling part left the stock resolve");
    check(draw(fsr31, true, true, false, false) == Resolve::upscale, "Portable FSR asked another technique whether it may draw");
    for (const auto active : {dlss, fsr4, fsr31Runtime}) {
        check(draw(active, true, true, true, false) == Resolve::upscale, "A vendor program that draws lost its route");
        check(draw(active, true, false, false, true) == Resolve::stock, "A vendor program that stopped kept its route");
    }
    check(draw(single, true, false, false, true) == Resolve::spatial, "The spatial filter was not chosen");
    check(draw(single, true, true, false, true) == Resolve::stock, "A view that needs output-size depth used the spatial filter");
    check(draw(single, true, false, true, false) == Resolve::stock, "A spatial filter that is not ready was chosen");
    for (const auto active : {off, UpscaleActive::temporal, stock})
        check(draw(active, true, false, true, true) == Resolve::stock, "A view without an upscaler left the stock resolve");
    // Only the chosen technique may ask the part, since a status builds text.
    const auto never = []() -> bool { throw std::runtime_error("The route asked a technique that was not chosen"); };
    check(route(fsr31, true, false, never, never) == Resolve::upscale, "Portable FSR lost its route");
    check(route(dlss, true, false, [] { return true; }, never) == Resolve::upscale, "DLSS lost its route");
    check(route(single, true, true, never, never) == Resolve::stock, "The stock rule came after the filter");
    check(route(single, false, false, never, never) == Resolve::stock, "A missing part was asked for its state");
}

void stockResolve() {
    using namespace raysynapse::gpu;
    const auto ask = [](bool depth, bool super, bool native, UpscaleReason reason, bool jitter = true, bool samples = true) {
        upscaling::PlanInput input;
        input.spatialNeedsDepth = depth;
        input.allowSuperResolution = super;
        input.requiresNativeSize = native;
        input.combinationReason = reason;
        input.jitterEnabled = jitter;
        input.temporalSampling = samples;
        const bool only = stockOnly(input);
        return std::pair{only, input.requiresNativeSize};
    };
    using Answer = std::pair<bool, bool>;
    using enum UpscaleReason;
    check(ask(false, true, false, combinationUnsupported) == Answer{false, false}, "An ordinary view needed the stock resolve");
    check(ask(true, true, false, none) == Answer{true, false}, "Later passes lost their output-size depth");
    check(ask(false, false, false, combinationUnsupported) == Answer{true, false}, "A combination without its own path left the stock resolve");
    check(ask(false, false, true, inspection) == Answer{true, true}, "A native-size view left the stock resolve");
    check(ask(false, false, false, projectionUnsupported) == Answer{false, false}, "Another refusal took the stock resolve");
    check(ask(false, true, true, combinationUnsupported) == Answer{false, true}, "A view that may enlarge took the stock resolve");
    // The stock resolve can enlarge only with jitter and history.
    check(ask(true, true, false, none, false) == Answer{true, true}, "A view without jitter drew a smaller scene");
    check(ask(true, true, false, none, true, false) == Answer{true, true}, "A view without temporal samples drew a smaller scene");
    check(ask(false, true, false, none, false, false) == Answer{false, false}, "The stock rule changed the size of another route");
}

// The reflections of one view as an adapter records them.
struct TraceView {
    using Recorded = raysynapse::gpu::test::Recorded;
    using Pass = raysynapse::gpu::passes::reflection::TracePass<Recorded>;
    enum Loan { surface = -1, position = -2, past = -3, light = -5, motion = -6, camera = -7 }; // The past has two images.
    Recorded gpu;
    Pass pass;
    Pass::View view;
    Recorded::Recorder recorder{gpu};
    raysynapse::gpu::rhi::Extent size{};
    unsigned turn = 0;

    TraceView(raysynapse::gpu::rhi::Extent extent, const Pass::Kind& kind) : size(extent) {
        pass.create(gpu, kind);
        check(pass.ready() && !gpu.alive(), "Reflections without a view take memory");
        view = pass.view(gpu, size);
    }
    // Returns the programs in their order.
    // With `joined` the front surfaces lie below the mirrored view in the same images.
    std::string draw(bool mirrored, bool sent = true, bool joined = false) {
        const auto first = recorder.work.size();
        const auto attempt = raysynapse::gpu::passes::reflection::prepare(view.past, 1, {}, 1, {size.width, size.height}, false, {});
        auto values = attempt.constants(view.past, {}, {}, {size.width, size.height}, view.before.levels, true, false);
        Pass::Loans in{{{surface}}, {{position}}, {{past - int(1 - turn)}}};
        if (mirrored)
            in.mirror = {{{light}}, {{motion}}, {camera}, {}}, values.mirror.w = 1;
        if (joined)
            in.surface = {{light}}, in.position = {{motion}}, in.mirror->crop = Recorded::Source{surface};
        pass.record(gpu, recorder, view, in, values, turn);
        recorder.done();
        if (sent) {
            pass.submitted(view, attempt);
            turn = 1 - turn;
            gpu.next();
        } else
            gpu.abandon();
        std::string steps;
        for (auto i = first; i < recorder.work.size(); ++i)
            if (recorder.work[i].kernel != "zero")
                steps += (steps.empty() ? "" : " ") + recorder.work[i].kernel;
        return steps;
    }
    // The last step of this program, counted from the end.
    [[nodiscard]] const Recorded::Recorder::Work& last(std::string_view program, unsigned back = 0) const {
        for (auto i = recorder.work.size(); i--;)
            if (recorder.work[i].kernel == program && !back--)
                return recorder.work[i];
        throw std::runtime_error("A step is missing");
    }
};

void traces() {
    using Groups = raysynapse::gpu::rhi::Groups;
    const auto same = [](const Groups& a, const Groups& b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    const std::string reset = "reflect-reset", halve = " reflect-first reflect-reduce reflect-reduce reflect-reduce reflect-reduce reflect-reduce";
    {
        // A cold view has no picture to halve. Later ones halve it after they know which tiles need it.
        TraceView plain({307, 209}, {});
        check(plain.view.before.levels == 6 && plain.view.before.size == raysynapse::gpu::rhi::Extent{154, 105}, "Another pyramid");
        check(plain.draw(false) == reset + " reflect-classify reflect-trace", "A cold trace halves what is not there");
        const auto steps = reset + " reflect-classify" + halve + " reflect-trace";
        check(plain.draw(false) == steps, "Wrong order of a trace");
        check(plain.last("reflect-trace").counts && same(plain.last("reflect-classify").groups, {39, 27, 1}), "The tiles do not decide how much is traced");
        check(same(plain.last("reflect-first").groups, {20, 14, 1}) && same(plain.last("reflect-reduce").groups, {1, 1, 1}) &&
                  same(plain.last("reflect-reduce", 4).groups, {10, 7, 1}), "A level is not covered, or has more groups than it needs");
        check(plain.last("reflect-first").reads[0] == TraceView::past && plain.last("reflect-trace").reads[2] == TraceView::past,
              "The trace reads another picture than the one before");
        // The two histories take turns, so each table is filled once for each frame in flight.
        for (unsigned i = 0; i < 6; ++i)
            (void)plain.draw(false);
        const auto fills = plain.gpu.fills;
        const auto alive = plain.gpu.alive();
        for (unsigned i = 0; i < 6; ++i)
            check(plain.draw(false) == steps, "A steady trace changed");
        check(plain.gpu.fills == fills && plain.gpu.alive() == alive && !plain.gpu.waits, "A steady view binds again, allocates or waits");
        // Another size comes with a view of its own. The old one goes once nothing reads it.
        plain.gpu.idle();
        plain.size = {200, 100};
        plain.view = plain.pass.view(plain.gpu, plain.size);
        check(plain.gpu.alive() == alive && plain.draw(false) == reset + " reflect-classify reflect-trace", "A view of another size kept something");
        // A frame that was given up leaves the history, and a table that forgot its images binds them again.
        const auto refused = plain.draw(false, false);
        check(refused == plain.draw(false), "A refused frame changed the next one");
        plain.gpu.idle();
        plain.view.release();
        check(plain.draw(false) == reset + " reflect-classify reflect-trace", "A released view kept its past");
    }
    {
        // The first frame of all may be given up as well.
        TraceView cold({64, 64}, {.wet = true});
        const auto steps = reset + " reflect-classify weather-reflect-trace";
        check(cold.draw(false, false) == steps && cold.draw(false) == steps, "Rain needs its own trace");
    }
    {
        // One sample: the mirrored view is halved at once and needs no history.
        TraceView mirror({307, 209}, {});
        mirror.pass.addMirror(mirror.gpu, mirror.view, {231, 157});
        check(mirror.draw(true) == reset + halve + " reflect-classify reflect-trace", "A mirrored view comes before the tiles");
        check(mirror.last("reflect-first").reads[0] == TraceView::light && mirror.last("reflect-classify").reads[6] == TraceView::light,
              "The mirror shows something else");
        check(mirror.draw(false) == reset + " reflect-classify" + halve + " reflect-trace", "A view without its mirror still halves it");
        check(mirror.last("reflect-classify").reads[7] == mirror.last("reflect-classify").reads[3], "A mirror that is not there was bound");
        (void)mirror.draw(true, true, true);
        check(mirror.last("reflect-first", 1).reads[0] == TraceView::light && mirror.last("reflect-first", 1).reads[1] == TraceView::surface,
              "The halves of a joined mirror reach into the front surfaces");
    }
    {
        // Four samples without a history: the trace reads the samples themselves.
        TraceView raw({128, 128}, {.samples = 4});
        const auto alive = raw.gpu.alive();
        raw.pass.addMirror(raw.gpu, raw.view, {96, 96});
        check(raw.gpu.alive() == alive && raysynapse::gpu::passes::reflection::mirrorImages({96, 96}, 4, false).empty(), "A mirror that is read raw takes memory");
        check(raw.draw(true) == "reflect-reset reflect-classify-4 reflect-trace-4" && raw.last("reflect-trace-4").reads[6] == TraceView::light,
              "A mirror without a history");
    }
    // A mirrored view with a history: the two take turns, and the trace shows the new one.
    TraceView moving({307, 209}, {.samples = 4, .blends = true});
    moving.pass.addMirror(moving.gpu, moving.view, {231, 157});
    const auto refused = moving.draw(true, false);
    check(refused == moving.draw(true), "A refused mirror changed the next one");
    for (unsigned i = 0; i < 6; ++i) {
        const auto before = moving.last("reflect-history-4").writes.back();
        check(moving.draw(true) == reset + " reflect-history-4" + halve + " reflect-classify-4-history" + halve + " reflect-trace-4-history",
              "Wrong order of a mirror with a history");
        const auto& blend = moving.last("reflect-history-4");
        check(blend.reads.back() == before && blend.writes.back() != before && same(blend.groups, {29, 20, 1}), "The histories do not take turns");
        check(moving.last("reflect-first", 1).reads[0] == blend.writes.back() && moving.last("reflect-trace-4-history").reads[6] == blend.writes.back(),
              "The mirror shows an older frame");
    }
    // A history has the size of the mirrored view alone, so there is nothing to cut.
    (void)moving.draw(true, true, true), (void)moving.draw(true, true, true);
    check(moving.last("reflect-first", 1).reads[1] == moving.last("reflect-first", 1).reads[0], "The history of a mirror is cut like a joined image");
    for (unsigned i = 0; i < 6; ++i)
        (void)moving.draw(true);
    const auto fills = moving.gpu.fills;
    for (unsigned i = 0; i < 6; ++i)
        (void)moving.draw(true);
    check(moving.gpu.fills == fills && !moving.gpu.waits, "A steady mirror binds again or waits");
    // What an adapter counts beforehand is what the view makes.
    check(raysynapse::gpu::passes::reflection::mirrorImages({231, 157}, 4, true).size() == 4 && raysynapse::gpu::passes::reflection::images(moving.size)[1].levels == 6, "The plan names other images");
    // Without memory the old view stays.
    const auto alive = moving.gpu.alive();
    moving.gpu.refuse = 2;
    try {
        moving.view = moving.pass.view(moving.gpu, {512, 512});
        check(false, "An allocation did not fail");
    } catch (const std::runtime_error& issue) {
        check(std::string_view(issue.what()) == "Allocation failed", issue.what());
    }
    check(moving.gpu.alive() == alive && moving.draw(true).starts_with(reset + " reflect-history-4"), "A refused resize lost the view");
}
} // namespace

int main() try {
    reflections();
    traces();
    sampling();
    sharing();
    viewHistory();
    publication();
    filters();
    projection();
    bridge();
    maskOrder();
    coverage();
    routes();
    stockResolve();
    std::puts("Temporal publication and feedback passed");
} catch (const std::exception& issue) {
    std::fprintf(stderr, "%s\n", issue.what());
    return 1;
}
