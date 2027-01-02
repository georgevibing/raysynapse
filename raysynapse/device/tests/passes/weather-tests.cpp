// SPDX-License-Identifier: MIT
#include "../../passes/fog-volume.hpp"
#include "../../passes/weather.hpp"
#include "../../pipeline.hpp"
#include "recorded.hpp"

#include <cstdio>

namespace {
namespace fog = raysynapse::gpu::passes::fog;
namespace weather = raysynapse::gpu::passes::weather;
namespace detail = raysynapse::gpu::detail;

void check(bool valid, const char* message) {
    if (!valid)
        throw std::runtime_error(message);
}

template <class Probe>
void reject(Probe probe) {
    try {
        probe();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("invalid atmospheric work was accepted");
}

void history() {
    raysynapse::render::Perspective camera{.eye = {0, 2, 0}, .forward = {0, 0, -1}, .fovY = 1, .aspect = 129.f / 95, .nearClip = .1f, .farClip = 500};
    raysynapse::gpu::Fog medium{.extinction = .025f};
    fog::Inputs inputs{{129, 95}, 8, 24, 1, false, {}, 0};
    detail::FogMemory memory;
    fog::History prior{memory, {}, 0, 0, false, false};
    const auto first = fog::prepare(medium, camera, prior, inputs);
    check(first.cut == detail::fogHost && !first.keeping && !first.history && first.frames == 0, "fresh view");
    check(first.grid == glm::uvec3(17, 12, 24) && first.bytes == 17 * 12 * 24 * 8, "partial tile grid");
    const auto record = [](const fog::Plan& plan) {
        unsigned order = 0;
        fog::encode(plan.grid, plan.keeping,
                    [&](glm::uvec3 n) {
                        check(n == glm::uvec3(3, 2, 24), "injection extent");
                        order = order * 10 + 1;
                    },
                    [&](glm::uvec3 n) {
                        check(n == glm::uvec3(3, 2, 24), "temporal extent");
                        order = order * 10 + 2;
                    },
                    [&](glm::uvec3 n) {
                        check(n == glm::uvec3(3, 2, 1), "one thread per column");
                        order = order * 10 + 3;
                    });
        return order;
    };
    check(record(first) == 13, "no temporal dispatch on fresh scratch");
    memory = {true, inputs.size, first.basis, medium, inputs.gain};
    prior.frames = 1;
    const auto steady = fog::prepare(medium, camera, prior, inputs);
    check(steady.reserve && steady.keeping && !steady.history && record(steady) == 123, "promote scratch without sampling old data");
    prior.grid = first.grid;
    prior.frames = 2;
    prior.paired = prior.stored = true;
    prior.write = steady.previous;
    const auto warm = fog::prepare(medium, camera, prior, inputs);
    check(warm.history && warm.write == 1 && warm.previous == 0 && !warm.reserve, "reuse the pair");
    camera.eye.x += 8;
    const auto jumped = fog::prepare(medium, camera, prior, inputs);
    check(jumped.keeping && !jumped.history && jumped.cut == detail::fogJump && jumped.frames == 0, "jump resets temporal samples");
    camera.eye.x -= 8;
    const auto retry = fog::prepare(medium, camera, prior, inputs);
    check(retry.history && retry.write == warm.write && retry.frames == warm.frames, "skipped view leaves prior untouched");
    inputs.size.y *= 2;
    const auto resized = fog::prepare(medium, camera, prior, inputs);
    check(resized.release && !resized.keeping && !resized.history && resized.cut == detail::fogSize, "resize returns to scratch");
    prior.write = 2;
    reject([&] { fog::prepare(medium, camera, prior, inputs); });
    prior.write = 0;
    inputs.size.x = UINT32_MAX;
    reject([&] { fog::prepare(medium, camera, prior, inputs); });
    inputs.tile = 0;
    reject([&] { fog::prepare(medium, camera, prior, inputs); });
}

void abandonedFog() {
    raysynapse::render::Perspective camera{.eye = {0, 2, 0}, .forward = {0, 0, -1}, .fovY = 1, .aspect = 16.f / 9, .nearClip = .1f, .farClip = 500};
    const raysynapse::gpu::Fog medium{.extinction = .025f};
    const fog::Inputs inputs{{1280, 720}, 8, 24, 1, false, {}, 0};
    struct View {
        fog::State state;
        glm::uvec3 grid{};
        bool paired = false;
    } control, retry;
    const auto draw = [&](View& view, bool fail) {
        auto& state = view.state;
        fog::Pending pending;
        auto plan = fog::prepare(medium, camera, {state.memory, view.grid, state.frames, state.parity, view.paired, state.stored}, inputs);
        if (plan.reserve) {
            view.grid = plan.grid;
            view.paired = true;
        }
        pending.encoded(state, plan, inputs.size, medium, inputs.gain);
        if (fail)
            throw std::runtime_error("throwing LastPass");
        pending.submitted();
        return plan;
    };
    draw(control, false);
    draw(retry, false);
    for (unsigned frame = 1; frame < 5; ++frame) {
        const auto expected = draw(control, false);
        try {
            draw(retry, true);
            throw std::logic_error("LastPass was not reached");
        } catch (const std::runtime_error&) {
        }
        check(retry.paired && retry.state.frames == frame && retry.state.stored == (frame > 1),
              "failed LastPass published an unwritten fog pair");
        const auto actual = draw(retry, false);
        check(expected.history == actual.history && expected.write == actual.write && expected.previous == actual.previous &&
              expected.frames == actual.frames && actual.history == (frame > 1), "retry differs from a no-attempt control");
    }
    {
        fog::Pending abandoned;
        abandoned.disable(retry.state);
    }
    check(retry.state.memory.valid, "abandoned disable");
    fog::Pending off;
    off.disable(retry.state);
    off.submitted();
    check(!retry.state.memory.valid, "submitted disable");
}

void shelter() {
    using weather::Roof;
    const auto& steps = weather::shelter;
    check(steps.size() == 3 && steps[0].pass == Roof::pack && steps[0].groups == glm::uvec3(24, 96, 1), "packed shelter");
    check(steps[1].pass == Roof::squares && steps[1].groups == glm::uvec3(6, 12, 1), "coarse shelter");
    check(steps[2].pass == Roof::mask && steps[2].groups == glm::uvec3(12, 96, 1) && weather::shadeGroups == 3, "mask and flash");
    auto table = detail::airTable(0, {0, 0, detail::shelterBytes, detail::groundBytes, sizeof(detail::WeatherMediumFrame)});
    const auto fresh = weather::uploads(table, true, true, true);
    check(!fresh.heights.source && fresh.heights.target == detail::fogSampleOffset && fresh.heights.bytes == detail::shelterBytes && fresh.tile,
          "new air volume needs the full map");
    check(fresh.ground == fresh.heights.target + detail::shelterBytes && fresh.medium == fresh.ground + detail::groundBytes, "air offsets in bytes");
    const auto flash = weather::uploads(table, false, false, true);
    check(flash.heights.source == detail::shadeAt && flash.heights.target == fresh.heights.target + detail::shadeAt &&
          flash.heights.bytes == detail::shadeBytes && !flash.tile, "flash-only update");
    const auto other = weather::uploads(table, false, true, false);
    check(other.heights.bytes == detail::shelterBytes && !other.tile, "view switch");
    check(!weather::uploads(table, false, false, false).heights.bytes && !weather::uploads({}, true, true, true).heights.bytes, "no change or dry view");
    --table.bytes;
    reject([&] { weather::uploads(table, true, true, false); });
    ++table.bytes;
    --table.at[unsigned(detail::AirPart::ground)];
    reject([&] { weather::uploads(table, false, true, false); });
}

void cameraAir() {
    detail::ShelterPlan::View roof{};
    detail::WeatherWork scene;
    scene.misty = scene.ground = true;
    scene.shelter = &roof;
    scene.medium.air.layer.x = .02f;
    scene.medium.ambient = {1, 0, 0, 0};
    scene.drops.count = 64;
    scene.drops.drops = 59;
    const raysynapse::gpu::Fog medium{.distance = 80};
    weather::Inputs input{.weather = &scene, .opened = true, .froxels = true,
                          .ambient = {1, 2, 3}, .environment = {0, 2, 0}, .lightning = {0, 0, 4},
                          .gain = .5f, .scale = 2, .skyScale = 4};
    std::array<glm::vec3, 4> around{};
    around.back() = {1, 2, 3};
    const auto camera = weather::prepare({}, medium, input, around);
    check(camera.clear && camera.fogged && camera.sharing() && camera.work.shelter == &roof, "view air contributors");
    check(camera.ambient == glm::vec3(1, 6, 3) && camera.work.medium.ambient == glm::vec4(2, 6, 3, 0),
          "surface and atmospheric lighting");
    check(camera.work.medium.air.more.w == 80 && !scene.medium.air.more.w, "borrowed weather stays unchanged");
    check(camera.work.drops.frame.ambient == glm::vec4(.5f, 1, 3.5f, 2) &&
          camera.work.drops.frame.around[3] == glm::vec4(1, 2, 3, 0), "lightning and environment exposure");
    const auto table = camera.layout(128, true);
    const auto clouds = weather::cloudsAt(table);
    check(clouds == detail::fogSampleOffset + 128 + detail::airFarBytes, "cloud shadow after the far air");
    check(weather::uploads(table, true, true, false).heights.target == clouds + detail::cloudShadowBytes,
          "cloud copy ends at shelter");
    reject([&] { (void)camera.layout(0, true); });
    reject([&] { (void)camera.layout(127, true); });
    reject([&] { (void)camera.layout(8ull * UINT32_MAX, true); });
    reject([&] { (void)weather::cloudsAt(camera.layout(128, false)); });
    input.lit = false;
    const auto inspect = weather::prepare({}, medium, input, around);
    check(!inspect.clear && !inspect.fogged && inspect.work.misty && !inspect.work.medium.air.more.w,
          "diagnostic view has no far air or froxels");
    input.lit = true, input.froxels = false;
    check(!weather::prepare({}, medium, input, around).fogged, "mist without a reserved volume");
    input.froxels = true, input.opened = false;
    const auto closed = weather::prepare({}, medium, input, around);
    check(closed.work.drops.frame.ambient == glm::vec4(.5f, 1, 1.5f, 1), "inactive sky cannot flash");
    scene.drops.count = 63;
    reject([&] { weather::prepare({}, medium, input, around); });
    input.weather = nullptr;
    const auto dry = weather::prepare({}, medium, input, around);
    check(!dry.sharing() && !dry.fogged && !dry.layout(0, false).bits, "weather unavailable");
    reject([&] { (void)dry.layout(8, false); });
}

void activeFog() {
    raysynapse::gpu::Effects view;
    check(fog::lit(view), "ordinary view lost its air");
    view.measurement = raysynapse::gpu::Measurement::illuminance;
    check(!fog::lit(view), "light meter measured the air");
    view.measurement = raysynapse::gpu::Measurement::exposed;
    check(fog::lit(view), "exposed measurement lost the air of its picture");
    view.measurement = {};
    view.finish.debug = raysynapse::gpu::Finish::layers;
    check(!fog::lit(view), "air covered the triangle count");
    view.finish.debug = raysynapse::gpu::Finish::shadedNormals;
    check(fog::lit(view), "inspecting a surface released the fog history");

    const raysynapse::gpu::Fog none, medium{.extinction = .02f, .distance = 80};
    check(medium.enabled() && !none.enabled(), "fog fixture");
    check(fog::active(medium, true) && !fog::active(medium, false), "fog of the caller");
    check(!fog::active(none, true) && fog::active(none, true, true), "clear air ran a volume, or mist did not");
    check(!fog::active(none, false, true), "mist ran in a view without air");
}

void smokeAir() {
    using weather::affectsSmoke;
    check(!affectsSmoke(false, 0) && affectsSmoke(true, 0), "empty and froxel-only paths");
    const auto onlyLights = detail::airTable(0, {0, 8, 8, 8});
    check(!affectsSmoke(false, onlyLights.bits), "shadow, shelter and ground cannot attenuate smoke");
    const auto clear = detail::airTable(0, {8});
    check(affectsSmoke(false, clear.bits), "far air must reach smoke without froxels");
    detail::WeatherWork scene;
    scene.misty = true;
    scene.medium.air.layer = {.8f, 8, 1, 0};
    const auto plan = weather::prepare({}, {}, {.weather = &scene}, {});
    const auto table = plan.layout(0, false);
    // The path to an emitter at 2.45 metres passes through nearly two
    // optical depths, even with no froxel storage and no sky.
    const auto depth = detail::weatherDepths(plan.work.medium.air, 0, 0, 0, 2.45);
    const auto left = std::exp(-depth.x);
    check(left > .14 && left < .15 && !plan.fogged && !plan.clear, "weather-only reference");
    check(affectsSmoke(false, table.bits) && affectsSmoke(true, table.bits | clear.bits),
          "weather must reach smoke with and without froxels");
    scene.medium.air.layer.x = 0;
    const auto dry = weather::prepare({}, {}, {.weather = &scene}, {});
    check(!affectsSmoke(false, dry.layout(0, false).bits), "no stale attenuation on the next dry view");
}

void precipitation() {
    raysynapse::render::Weather rain{.precipitation = 10};
    raysynapse::render::Perspective camera{.eye = {0, 2, 0}, .forward = {0, 0, -1}, .fovY = 1, .aspect = 16.f / 9, .nearClip = .1f, .farClip = 500};
    const auto plan = detail::dropPlan(rain, raysynapse::render::weather::derive(rain), {}, camera, nullptr, 0, {1920, 1080});
    const auto numbers = raysynapse::render::weather::derive(rain);
    const auto accepted = weather::Exposure({}, rain, numbers, {}, camera, {1920, 1080}, true, true).next;
    rain.seconds += 1. / 60;
    camera.eye.x += .25f;
    const auto attempt = [&](const detail::WeatherEye& last, bool cut = false) {
        return weather::Exposure(last, rain, numbers, {}, camera, {1920, 1080}, cut, true);
    };
    auto refused = attempt(accepted);
    refused.next.lastLean = glm::vec2(1, .5f);
    const auto retry = attempt(accepted);
    check(retry.drops.frame.pastEye.w > 0 && retry.drops.frame.pastEye == refused.drops.frame.pastEye &&
              retry.drops.frame.clock == refused.drops.frame.clock && !retry.next.lastLean,
          "refused weather changed camera motion, simulation time or shelter direction");
    check(attempt(retry.next).drops.frame.pastEye.w == 0 && attempt(accepted, true).drops.frame.pastEye.w == 0,
          "held or cut rain used old shutter motion");
    const auto run = [](unsigned count, unsigned drops) {
        count = weather::checkedDrops(count, drops);
        unsigned trace = 0;
        weather::move(count, [&](glm::uvec3 n) {
            check(n == glm::uvec3(detail::behindAcross, detail::behindDown, 1), "background illumination");
            trace = trace * 10 + 1;
        }, [&](glm::uvec3 n) {
            check(n == glm::uvec3(count / 64, 1, 1), "padded drop groups");
            trace = trace * 10 + 2;
        }, [&](glm::uvec3 n) {
            check(n == glm::uvec3(8, 5, detail::veilShells), "distant shell groups");
            trace = trace * 10 + 3;
        });
        weather::overlay(count, [&] { trace = trace * 10 + 4; }, [&](unsigned instances) {
            check(instances == count, "draw padded groups");
            trace = trace * 10 + 5;
        });
        return trace;
    };
    check(run(0, 0) == 0 && run(plan.count, plan.drops) == 12345 && run(detail::dropCapacity, 1) == 12345, "dry, rain and maximum");
    reject([&] { run(63, 63); });
    reject([&] { run(64, 65); });
    reject([&] { run(detail::dropCapacity + 64, 0); });
}

void abandonedAtmosphere() {
    struct Cache {
        unsigned invalidations = 0;
        void lost() noexcept { ++invalidations; }
    } shelter;
    struct Sky : Cache { // One that also wants to know of a list that the device has.
        unsigned accepted = 0;
        void submitted() noexcept { ++accepted; }
    } sky;
    const auto record = [&](bool visible, bool fail, Sky* active) {
        weather::Recording pending(active, &shelter);
        if (fail)
            throw std::invalid_argument("last pass refused");
        pending.submitted();
        return visible;
    };
    check(record(true, false, &sky), "warm atmosphere");
    check(!record(false, false, &sky), "unseen prefix");
    check(!sky.invalidations && !shelter.invalidations, "lost a submitted atmosphere");
    reject([&] { record(true, true, &sky); });
    check(record(true, false, &sky), "retry after abandoned sky and weather");
    reject([&] { record(true, true, nullptr); });
    check(sky.invalidations == 1 && shelter.invalidations == 2, "wrong weather cache invalidated");
    check(sky.accepted == 3, "a submitted atmosphere was not told");
}

// The passes of a list keep their constants in one block, and each reads its own part.
void constantParts() {
    using raysynapse::gpu::test::Recorded;
    namespace rhi = raysynapse::gpu::rhi;
    using enum rhi::BindingAccess;
    constexpr std::array slots{rhi::Slot{.number = 0, .access = uniform, .block = true}, rhi::Slot{1, storageWrite}};
    Recorded gpu;
    auto block = gpu.block({512, "List"});
    const auto out = gpu.buffer({64, "Out"});
    const auto kernel = gpu.kernel({"pass", "pass", "Pass", slots});
    rhi::LiveTables<Recorded> tables;
    tables.create(gpu, 1, 2, slots, 0);
    Recorded::Recorder recorder(gpu);
    for (unsigned frame = 0; frame < 7; ++frame) {
        std::array<float, 65> list{}; // The second part starts after 64 of them.
        list[0] = float(frame), list[64] = 100.f + float(frame);
        const auto whole = gpu.write(block, std::as_bytes(std::span(list)), false);
        const auto first = gpu.part(whole, 0, 4), second = gpu.part(whole, 256, 256); // A program may bind more than the list wrote.
        check(first != second && first != whole, "two parts of a block are one source");
        const std::array steps{tables.bind(gpu, 0, 0, kernel, {}, std::array{first, gpu.source(out)}),
                               tables.bind(gpu, 0, 1, kernel, {}, std::array{second, gpu.source(out)})};
        recorder.begin("List");
        for (unsigned step = 0; step < 2; ++step) {
            recorder.order(std::array{rhi::Change<Recorded>{.buffer = &out, .from = step ? rhi::State::write : rhi::State::none, .to = rhi::State::write}});
            recorder.dispatch(kernel, tables.tables, steps[step], {1});
            check(recorder.work.back().block<float>() == list[64 * step], "a pass read the constants of another");
        }
        recorder.order(std::array{rhi::Change<Recorded>{.buffer = &out, .from = rhi::State::write, .to = rhi::State::read}});
        recorder.end();
        recorder.done();
        gpu.next();
    }
    check(gpu.fills == 2 * int(Recorded::flights), "a steady list bound its parts again");
    const auto refuse = [&](std::string_view reason, std::uint64_t at, std::uint64_t bytes) {
        try {
            const auto some = gpu.part(gpu.source(out), at, bytes);
            (void)tables.bind(gpu, 0, 0, kernel, {}, std::array{some, some});
        } catch (const std::logic_error& issue) {
            return check(issue.what() == reason, issue.what());
        }
        check(false, "a wrong part passed");
    };
    refuse("A part of a buffer is empty or starts between two steps", 2, 16);
    refuse("A table binds a part that starts between two steps", 16, 16);
    refuse("A part of a buffer is empty or starts between two steps", 0, 0);
    refuse("A part reaches past its buffer", 0, 65);
}

// Two steps read one block of constants, larger than a table holds. The graphics card alone knows a part of them.
void sharedConstants() {
    using raysynapse::gpu::test::Recorded;
    namespace rhi = raysynapse::gpu::rhi;
    using enum rhi::BindingAccess;
    constexpr std::array slots{rhi::Slot{.number = 0, .access = uniform, .block = true}, rhi::Slot{1, storageWrite}};
    static_assert(rhi::resources(slots) == 2);
    struct Values {
        std::array<float, 100> all;
    };
    const Recorded::Lent sky{{-1}};
    // The frames of one view. A fault leaves out one step.
    const auto run = [&](unsigned frames, bool patched, bool patch, bool wait) {
        Recorded gpu;
        const auto bytes = [](const auto& value) { return std::as_bytes(std::span(&value, 1)); };
        auto block = gpu.block({sizeof(Values), "Values"});
        auto out = gpu.buffer({64, "Out"});
        const auto kernel = gpu.kernel({"both", "both", "Both", slots});
        rhi::LiveTables<Recorded> tables;
        tables.create(gpu, 1, 2, slots, 0);
        Recorded::Recorder recorder(gpu);
        for (unsigned frame = 0; frame < frames; ++frame) {
            const std::array sources{gpu.write(block, bytes(Values{{float(frame)}}), patched), gpu.source(out)};
            const std::array index{tables.bind(gpu, 0, 0, kernel, {}, sources), tables.bind(gpu, 0, 1, kernel, {}, sources)};
            if (patch)
                recorder.patch(block, 16, sky, 80, 12);
            recorder.begin("Both");
            const rhi::Change<Recorded> open[]{{.buffer = &out, .from = rhi::State::none, .to = rhi::State::write}},
                again[]{{.buffer = &out, .from = rhi::State::write, .to = rhi::State::write}},
                close[]{{.buffer = &out, .from = rhi::State::write, .to = rhi::State::read}};
            recorder.order(open);
            recorder.dispatch(kernel, tables.tables, index[0], {1});
            recorder.order(again);
            recorder.dispatch(kernel, tables.tables, index[1], {1});
            recorder.order(close);
            recorder.end();
            recorder.done();
            const auto& work = recorder.work;
            check(work.size() == (frame + 1) * (patch ? 3u : 2u), "the steps of a frame");
            for (unsigned k = 1; k <= 2; ++k)
                check(work[work.size() - k].block<Values>().all[0] == float(frame), "a step read the constants of another frame");
            if (wait)
                gpu.next();
        }
        check(gpu.fills == int(2 * std::min(frames, Recorded::flights)), "a steady view bound its constants again");
        gpu.idle();
    };
    run(7, false, false, true);
    run(7, true, true, true);
    const auto refuse = [&](std::string_view reason, auto... how) {
        try {
            run(how...);
        } catch (const std::logic_error& issue) {
            return check(issue.what() == reason, issue.what());
        }
        check(false, "a wrong use of shared constants passed");
    };
    refuse("A dispatch reads what nothing wrote", 1u, true, false, true);
    refuse("The graphics card writes constants that nothing kept for it", 1u, false, true, true);
    refuse("Constants changed while submitted work could read them", 2u, false, false, false);
    Recorded gpu;
    auto block = gpu.block({16, "Twice"});
    Recorded::Recorder recorder(gpu);
    const std::array<std::byte, 16> zero{};
    std::string issue;
    try {
        for (unsigned k = 0; k < 2; ++k) {
            (void)gpu.write(block, zero, true);
            recorder.patch(block, 0, sky, 0, 4);
        }
    } catch (const std::logic_error& e) {
        issue = e.what();
    }
    check(issue == "The graphics card writes a block twice in one frame", "a second patch in one frame passed");
}

// A program that looks up shadow pages: layers of depth, and a sampler that compares beside a plain one.
void shadowReader() {
    using raysynapse::gpu::test::Recorded;
    namespace rhi = raysynapse::gpu::rhi;
    using enum rhi::BindingAccess;
    constexpr rhi::Slot pages{.number = 8, .access = sample, .place = 3, .texel = rhi::Texel::depth, .shape = rhi::Shape::layers, .space = 1},
        compare{.number = 9, .access = sampler, .place = 1, .compare = true}, nearest{.number = 10, .access = sampler, .place = 2};
    const auto run = [](std::initializer_list<rhi::Slot> slots, rhi::Shape shape) {
        Recorded gpu;
        const std::span all(slots.begin(), slots.size());
        const auto kernel = gpu.kernel({"lit", "lit", "Lit", all});
        auto tables = gpu.tables({1, all});
        const std::array bound{Recorded::Source{-1, shape}};
        gpu.fill(tables, 0, kernel, bound);
        return tables.tables[0].bound == std::vector{-1};
    };
    check(run({pages, compare, nearest}, rhi::Shape::layers), "a lent image with layers");
    const auto refuse = [&](std::string_view reason, std::initializer_list<rhi::Slot> slots, rhi::Shape shape) {
        try {
            run(slots, shape);
        } catch (const std::logic_error& issue) {
            return check(issue.what() == reason, issue.what());
        }
        check(false, "a wrong use of shadow pages passed");
    };
    refuse("A program reads an image of another shape", {pages, compare}, rhi::Shape::flat);
    refuse("A depth and the sampler that compares it belong together", {pages, nearest}, rhi::Shape::layers);
}

// A step writes a lent buffer, the next one reads it there, and a third one writes over it.
void lentScratch() {
    using raysynapse::gpu::test::Recorded;
    namespace rhi = raysynapse::gpu::rhi;
    using enum rhi::BindingAccess;
    using enum rhi::State;
    constexpr rhi::Slot to{1, storageWrite}, from{2, storageRead};
    const auto run = [&](bool opened, bool returned) {
        Recorded gpu;
        const auto save = gpu.kernel({"save", "save", "Save", std::span(&to, 1)}), load = gpu.kernel({"load", "load", "Load", std::span(&from, 1)});
        auto tables = gpu.tables({2, std::span(&to, 1)});
        const Recorded::Lent scratch{{-1}, true};
        gpu.fill(tables, 0, save, std::span(&scratch.source, 1));
        gpu.fill(tables, 1, load, std::span(&scratch.source, 1));
        Recorded::Recorder recorder(gpu);
        const std::array loans{&scratch};
        const rhi::Change<Recorded> close[]{{.from = write, .to = read, .lent = &scratch}}, open[]{{.from = read, .to = write, .lent = &scratch}};
        recorder.borrow(loans);
        recorder.begin("Lent");
        recorder.dispatch(save, tables, 0, {1});
        if (opened)
            recorder.order(close);
        recorder.dispatch(load, tables, 1, {1});
        if (returned) {
            recorder.order(open);
            recorder.dispatch(save, tables, 0, {1});
        }
        recorder.end();
        recorder.give(loans);
        recorder.done();
        return recorder.work.size() == 3;
    };
    check(run(true, true), "the steps on a lent buffer");
    const auto refuse = [&](std::string_view reason, bool opened, bool returned) {
        try {
            run(opened, returned);
        } catch (const std::logic_error& issue) {
            return check(issue.what() == reason, issue.what());
        }
        check(false, "a wrong use of a lent buffer passed");
    };
    refuse("A lent resource is in the wrong state", false, true);
    refuse("A resource was returned in another state", true, false);
}

// The fog of one view as an adapter records it. The sky, the pages and the room for samples are on loan where a view has them.
struct FogView {
    using Recorded = raysynapse::gpu::test::Recorded;
    using Fog = fog::VolumePass<Recorded>;
    enum Loan { frame = -9, lights, normals, table, atlas, air, room, sky };
    Recorded gpu;
    Fog pass;
    Recorded::Recorder recorder{gpu};
    Fog::Loans loans{.frame = {frame}, .lights = {{lights}}, .normals = {{normals}}, .volume = {{air}, true}};
    raysynapse::gpu::Fog medium{.extinction = .1f, .distance = 30};
    raysynapse::render::Perspective camera{};

    explicit FogView(bool pages = false, bool lent = false, bool lit = false) {
        pass.create(gpu, {4}, 3, lent ? "sky-" : "", pages, 8, 16);
        check(gpu.kernels == 4, "the programs of the fog");
        if (pages)
            loans.pageTable = {table}, loans.pageDepth = {{atlas, raysynapse::gpu::rhi::Shape::layers}};
        if (lent)
            loans.samples = Recorded::Lent{{room}, true};
        if (lit)
            loans.sky = Recorded::Lent{{sky}}, loans.skyAt = 80;
    }
    // Returns the programs in their order.
    std::string draw(unsigned view, glm::uvec2 size, bool cut = false, bool submitted = true) {
        const auto first = recorder.work.size();
        fog::Pending pending;
        const fog::Wanted wanted{medium, camera, size, 2, cut, glm::vec3(.5f), 0, {}};
        pass.record(recorder, pass.prepare(gpu, view, wanted, loans, pending), loans);
        recorder.done();
        if (submitted)
            pending.submitted();
        submitted ? gpu.next() : gpu.abandon();
        std::string steps;
        for (auto i = first; i < recorder.work.size(); ++i)
            steps += (steps.empty() ? "" : " ") + recorder.work[i].kernel;
        return steps;
    }
    [[nodiscard]] detail::FogFrame constants() const { return recorder.work.back().block<detail::FogFrame>(); }
};

void sharedFog() {
    constexpr glm::uvec2 size{64, 32};
    FogView window;
    constexpr auto plain = "fog-inject fog-integrate", blended = "fog-inject fog-temporal fog-integrate";
    check(window.gpu.alive() == 0, "fog that never ran holds memory");
    check(window.draw(0, size) == plain, "the first frame has no history");
    const auto scratch = window.gpu.alive();
    check(window.draw(0, size) == blended && window.gpu.alive() == scratch + 2, "a steady view keeps a pair");
    check(window.constants().temporal.w == 0 && window.constants().ambient == glm::vec4(.5f, .5f, .5f, 1), "a new pair has nothing to blend");
    check(window.draw(0, size) == blended && window.constants().temporal.w > 0, "the third frame blends");
    // Each frame reads what the one before wrote, and the volume takes the blended medium.
    const auto step = [&](unsigned back) { return window.recorder.work[window.recorder.work.size() - back]; };
    const auto written = step(2).writes.at(0);
    check(step(1).reads.at(1) == written && step(1).writes == std::vector<int>{FogView::air}, "the volume takes the blended medium");
    (void)window.draw(0, size);
    check(step(2).reads.at(1) == written && step(2).writes.at(0) != written, "the history is the frame before");
    // A steady view binds nothing again and allocates nothing.
    for (unsigned k = 0; k < 6; ++k)
        (void)window.draw(0, size);
    const auto fills = window.gpu.fills;
    const auto alive = window.gpu.alive();
    for (unsigned k = 0; k < 6; ++k)
        (void)window.draw(0, size);
    check(window.gpu.fills == fills && window.gpu.alive() == alive && window.gpu.waits == 0, "a steady view fills tables, allocates or waits");
    // A frame that never reached the graphics card does not count.
    const auto before = window.constants().temporal;
    (void)window.draw(0, size, false, false);
    const auto lost = window.constants().temporal;
    (void)window.draw(0, size);
    check(window.constants().temporal == lost && lost != before, "an abandoned frame moved the sequence on");
    check(window.draw(0, size, true) == blended && window.constants().temporal.w == 0, "a cut blended the old medium");
    // Another view has its own history. A smaller size gives the pair back after a wait, and a larger one makes room.
    check(window.draw(1, size) == plain && window.gpu.waits == 0, "a render target took the fog of the window");
    check(window.draw(0, {32, 32}) == plain && window.gpu.waits == 1 && window.gpu.alive() == alive - 2 + 3, "a new size kept the old pair");
    check(window.draw(0, {128, 64}) == plain && window.gpu.waits == 2, "a larger view wrote beyond the samples");
    check(!window.gpu.kept(), "the fog of a render target keeps the samples that a larger view replaced");
    // While the fog is off, the light buffer grows, the pool of shadow pages gets another size, or the air gives way.
    FogView gone(true);
    for (auto* const loan : {&gone.loans.lights, &gone.loans.pageDepth, &gone.loans.volume}) {
        const auto lit = [&](const FogView::Recorded::Source& from) {
            loan->source.memory = from.memory;
            (void)gone.draw(0, size);
            loan->source.memory.reset();
        };
        check(!raysynapse::gpu::test::comesBack(gone.gpu, lit, [] {}), "the test does not see who holds on to a loan");
        check(raysynapse::gpu::test::comesBack(gone.gpu, lit, [&] { gone.pass.unbind(); }) && !gone.gpu.waits,
              loan == &gone.loans.lights ? "the fog keeps the old light buffer" : loan == &gone.loans.pageDepth ? "the fog keeps the old shadow pages" : "the fog keeps the old air");
    }
    // Off records nothing. The next frame starts again.
    fog::Pending off;
    const auto recorded = window.recorder.work.size();
    window.pass.disable(1, off);
    off.submitted();
    check(window.recorder.work.size() == recorded, "fog that is off recorded work");
    window.gpu.idle();
    window.pass.release(1);
    window.pass.release(0);
    check(window.gpu.alive() == 1, "a view that is gone holds memory");

    // Where the caller lends room for the samples, a pair needs no scratch and takes that of the first frame.
    FogView sky(true, true, true);
    check(sky.draw(0, size) == "patch sky-fog-pages-inject sky-fog-integrate", "the light of the sky comes first");
    const auto single = sky.gpu.alive();
    check(sky.draw(0, size) == "patch sky-fog-pages-inject sky-fog-temporal sky-fog-integrate" && sky.gpu.alive() == single + 1, "the scratch became history");
    const auto& work = sky.recorder.work;
    check(work[work.size() - 3].writes == std::vector<int>{FogView::room, FogView::air} && work[work.size() - 2].reads.at(2) == FogView::room, "the samples lie in the air");
    check(sky.draw(0, size) == "patch sky-fog-pages-inject sky-fog-temporal sky-fog-integrate" && sky.gpu.waits == 0, "a lent room had to wait");
    try {
        window.pass.validate({4096, 4096}, 1 << 20, "Vulkan");
        check(false, "a volume beyond one binding passed");
    } catch (const std::invalid_argument& issue) {
        check(std::string_view(issue.what()).contains("exceed the Vulkan storage buffer limit"), "the reason names the limit");
    }
}

} // namespace

// Fog and smoke without a weather plan, as Vulkan has them, scatter the same light as the plan's own.
void aroundLight() {
    const glm::vec3 ambient{.1f, .2f, .3f}, environment{1, 2, 4};
    const auto plan = weather::prepare({}, {}, {.ambient = ambient, .environment = environment, .scale = .5f}, {});
    check(plan.ambient == weather::around(ambient, environment, .5f) && plan.ambient == glm::vec3(.6f, 1.2f, 2.3f), "light from around");
    check(weather::around(ambient, environment, 0) == ambient, "a dark environment still lit the air");
}

int main() {
    try {
        aroundLight();
        sharedConstants();
        constantParts();
        shadowReader();
        lentScratch();
        sharedFog();
        history();
        abandonedFog();
        abandonedAtmosphere();
        shelter();
        cameraAir();
        activeFog();
        smokeAir();
        precipitation();
        std::puts("weather schedule: ok");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
