// SPDX-License-Identifier: MIT
#include "../../passes/pages.hpp"
#include "../../passes/contact-shadows.hpp"
#include "../../passes/diffuse-light.hpp"
#include "../../passes/light-buffer.hpp"
#include "../../passes/lighting.hpp"
#include "../../passes/light-points.hpp"
#include "../../passes/ambient-occlusion.hpp"
#include "../../transport.hpp"
#include "recorded.hpp"
#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

namespace {
using namespace raysynapse::gpu;
using passes::pages::Batch;
using raysynapse::render::shadows::Still;
using raysynapse::render::shadows::Update;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template<class Error = std::invalid_argument, class Test>
void reject(std::string_view reason, Test test) {
    try {
        test();
    } catch (const Error& issue) {
        if (issue.what() == reason)
            return;
        throw;
    }
    throw std::runtime_error("Expected a refused lighting pass");
}

void pages() {
    constexpr std::array words{256u, 0u, 0u, 0u};
    clusters::Lists lists;
    lists.changes = {{.slot = 3},                                        // Clear even without casters.
                     {.slot = 0, .draws = {5}, .still = Still::draw, .movers = {1}},
                     {.slot = 2, .still = Still::save, .movers = {6}},
                     {.slot = 1, .still = Still::load}};                 // The last mover left.
    auto& changes = lists.changes;
    changes[3].matrix = glm::mat4(3);
    const Batch all(words, changes, 256, 4, true);
    std::string events;
    const auto record = [&](const Batch& batch) {
        batch.record([&](size_t change, const Update& page, std::span<const unsigned> ids, bool clear) {
            require(&page == &changes.at(change), "Change index confused with layer");
            events += clear ? "C" : "M";
            events += std::to_string(page.slot);
            if (!ids.empty())
                events += std::to_string(ids.front());
        }, [&](const Batch& transfer) {
            transfer.copies([&](unsigned layer, bool save) {
                events += save ? "S" : "L";
                events += std::to_string(layer);
            });
        });
    };
    const auto pick = [&](unsigned turn) { events += "P" + std::to_string(turn); };
    all.turns(nullptr, pick, record);
    require(events == "C3C05S0S2L1M01M26" && all.draws() == 3, "Static saves, loads and mover order");
    events.clear();
    all.layers([&](size_t, const auto&, const Batch& one) { record(one); });
    require(events == "C3C05S0M01S2M26L1", "Per-layer encoding");
    events.clear();
    reject("Stale shadow cluster schedule", [&] { all.turns(&lists, pick, record); });
    clusters::Lists skipped;
    skipped.changes = changes;
    skipped.page(1, 0, 4096);
    const Batch incomplete(words, skipped.changes, 256, 4, true);
    reject("Incomplete shadow cluster schedule", [&] { incomplete.turns(&skipped, pick, record); });
    lists.page(0, 0, 4096);
    lists.page(2, 0, 4096, 100000);
    lists.parts[2].seeds.emplace_back(1u);
    all.turns(&lists, pick, record);
    require(events == "C3C05S0M01P2S2L1M26", "Inactive first turn and active second turn");
    unsigned next = 0;
    all.constants<detail::PageFrame>(5.f, 3.f, [&](size_t i, const detail::PageFrame& frame) {
        require(next++ == i && changes[i].matrix == frame.matrix &&
                    frame.motion == glm::vec4(5, 3, 0, 0), "Per-view page constants");
    });
    require(next == 4, "Missing changed constants");

    events.clear();
    Batch(words, {}, 256, 1, false).turns(nullptr, pick, record);
    constexpr auto pool = "Shadow page schedule does not fit the pool";
    constexpr auto copy = "Invalid shadow page copy";
    reject(pool, [&] { record(Batch(words, changes, 256, 3, true)); });
    reject(pool, [&] { record(Batch(words, changes, 128, 4, true)); });
    reject(copy, [&] { record(Batch(words, changes, 256, 4, false)); });
    changes[0].slot = 1;
    reject("Invalid or repeated shadow layer", [&] { record(Batch(words, changes, 256, 4, true)); });
    changes[0].slot = 4;
    reject("Invalid or repeated shadow layer", [&] { record(Batch(words, changes, 256, 4, true)); });
    changes[0].slot = 3;
    changes[0].movers.push_back(4);
    reject(copy, [&] { record(Batch(words, changes, 256, 4, true)); });
    require(events.empty(), "Cached or rejected pages reached recording");
}
namespace li = passes::lighting;

void diffuse() {
    constexpr std::array kernels{'S', 'A', 'B', 'F', 'W', 'P', 'C'};
    std::string calls;
    const auto run = [&](char program, unsigned groups, bool after) {
        require(after == !calls.empty(), "Missing or redundant storage barrier");
        require(groups == (std::string_view("WPC").contains(program) ? 65u : 2u), "Wrong grid dispatch");
        calls += program;
    };
    const li::Bounce broad(65, 0, true);
    require(!broad.record(kernels, false, run) && calls == "WABABF", "Surface grid propagation");
    calls.clear();
    broad.traced(true).record(kernels, false, run);
    require(calls == "SABABF", "Ray query uses narrow capture groups");
    calls.clear();
    const li::Bounce probes(65, 3, false);
    require(probes.record(kernels, false, run) == 65u * 268 * 4 && calls == "CPCPCP", "Missing probe snapshot");
    calls.clear();
    require(!probes.record(kernels, true, run), "Reused view reserved snapshot work");
    li::Bounce(0, 0, false).record(kernels, false, run);
    reject("Invalid diffuse update schedule", [&] { li::Bounce(65, 33, false).record(kernels, false, run); });
    reject<std::length_error>("Diffuse grid exceeds the compute dispatch limit",
                              [&] { li::Bounce(65, 1, false, 64).record(kernels, false, run); });
    require(calls.empty(), "Disabled, reused or rejected bounce reached dispatch");
    const auto start = detail::probeSchedule(0, 32, true, false, 0);
    li::Bounce(65, start.passes, false).record(kernels, false, run);
    require(calls.size() == 64, "First probe settle");
    calls.clear();
    const auto reset = detail::probeSchedule(0, 0, true, false, 0);
    const auto refill = detail::probeSchedule(1, 0, false, false, reset.refill);
    li::Bounce(65, refill.passes, false).record(kernels, false, run);
    require(calls == "CPCPCPCP", "Camera cut refill");
}

void bounceEffect() {
    using test::Recorded;
    Recorded gpu;
    passes::lighting::BouncePass<Recorded> bounce;
    require(!bounce.ready(), "Bounce light exists before it was asked for");
    bounce.create(gpu, "sky-", true);
    require(bounce.ready() && gpu.kernels == 1, "Asking for bounce light makes more than its largest program");
    const auto fails = [&](int which, const auto& add) { // A missing file, for example.
        gpu.refuseOther = which;
        try {
            add();
        } catch (const std::runtime_error&) {
            gpu.kernels = 1;
            return;
        }
        require(false, "A program that cannot be made is missing");
    };
    fails(3, [&] { bounce.add(gpu, false); }), fails(1, [&] { bounce.add(gpu, true); }), fails(2, [&] { bounce.addTraced(gpu, false); });
    bounce.add(gpu, false), bounce.add(gpu, false);
    require(gpu.kernels == 6, "The surface grid asked for other programs");
    bounce.add(gpu, true), bounce.add(gpu, true);
    require(gpu.kernels == 7, "The probes asked for other programs");

    enum Loan { frame = -1, light = -2, clouds = -3, trees = -4, vertices = -5, indices = -6, grown = -7 };
    const std::array<Recorded::Source, 3> scene{{{trees}, {vertices}, {indices}}};
    std::uint64_t used = 0;
    const auto draw = [&](const li::Bounce& work, bool hardware = false, int buffer = light) {
        Recorded::Recorder recorder(gpu);
        used = bounce.record(gpu, recorder, {{frame}, {{buffer}, true}, {clouds}, std::span(scene).first(hardware ? 3 : 0)}, work);
        recorder.done();
        return recorder.work;
    };
    const auto names = [](const auto& work) {
        std::string all;
        for (const auto& step : work)
            all += (all.empty() ? "" : " ") + step.kernel;
        return all;
    };
    const auto uses = [](const auto& step, const std::vector<int>& reads) { return step.reads == reads && step.writes == std::vector<int>{light}; };
    // The stand-in refuses a step that does not wait for the one before it. Only a step with rays reads the clouds.
    const auto grid = draw({65, 0, false});
    require(names(grid) == "sky-diffuse-seed diffuse-step diffuse-return diffuse-step diffuse-return diffuse-filter" && !used, "Wrong order of the surface grid");
    require(uses(grid[0], {frame, light, clouds}) && uses(grid[1], {frame, light}) && uses(grid[5], {frame, light}), "A step of the grid uses something else");
    require(grid[0].groups == rhi::Groups{2, 1, 1} && grid[5].groups == rhi::Groups{2, 1, 1}, "The grid is not covered");
    const auto broad = draw({65, 0, true});
    require(broad[0].kernel == "sky-diffuse-wide" && broad[0].groups == rhi::Groups{65, 1, 1} && broad.size() == 6, "A dense scene needs a group for each cell");
    const auto field = draw({65, 2, false});
    require(names(field) == "diffuse-snapshot sky-diffuse-field diffuse-snapshot sky-diffuse-field" && used == detail::probeSnapshotBytes(65), "Wrong order of the probes");
    require(uses(field[0], {frame, light}) && uses(field[1], {frame, light, clouds}), "A step of the probes uses something else");
    require(draw({0, 0, false}).empty() && !used, "A scene without cells still costs something");

    // Hardware rays replace the steps with rays, and nothing else.
    bounce.addTraced(gpu, false), bounce.addTraced(gpu, false);
    require(gpu.kernels == 8, "Hardware rays of the grid asked for other programs");
    const auto traced = draw({65, 0, true}, true);
    require(names(traced) == "sky-diffuse-trace diffuse-step diffuse-return diffuse-step diffuse-return diffuse-filter" && traced[0].groups == rhi::Groups{2, 1, 1} &&
                uses(traced[0], {frame, light, clouds, trees, vertices, indices}), "Hardware rays start another grid");
    bounce.addTraced(gpu, true);
    require(names(draw({65, 1, false}, true)) == "diffuse-snapshot sky-diffuse-field-trace", "Hardware rays start other probes");

    // A steady scene binds nothing again. A light buffer that grew is bound before it is read.
    for (unsigned i = 0; i < 2 * Recorded::flights; ++i)
        gpu.next(), (void)draw({65, 1, false});
    const int steady = gpu.fills;
    for (unsigned i = 0; i < Recorded::flights; ++i)
        gpu.next(), (void)draw({65, 1, false});
    require(gpu.fills == steady && !gpu.waits, "A steady solve binds again or waits");
    gpu.next();
    require(draw({65, 1, false}, false, grown)[1].writes == std::vector<int>{grown} && gpu.fills == steady + 2, "The probes go to the old light buffer");
    gpu.idle();
    bounce.unbind();
    gpu.next();
    require(draw({65, 1, false}).size() == 2 && gpu.fills == steady + 4, "A released solve kept its tables");
    gpu.next(), (void)draw({65, 1, false}, true);
    const int hardware = gpu.fills;
    gpu.idle();
    bounce.releaseScene();
    for (unsigned i = 0; i < Recorded::flights; ++i)
        gpu.next();
    (void)draw({65, 1, false}, true);
    require(gpu.fills == hardware + 1, "A scene that went away is still bound, or took the other tables with it");

    // Programs without clouds have no slot for them.
    passes::lighting::BouncePass<Recorded> plain;
    plain.create(gpu, "", false);
    plain.add(gpu, true);
    Recorded::Recorder recorder(gpu);
    (void)plain.record(gpu, recorder, {{frame}, {{light}, true}}, {65, 1, false});
    recorder.done();
    require(names(recorder.work) == "diffuse-snapshot diffuse-field" && uses(recorder.work[1], {frame, light}), "Clouds went to a program without them");
    plain.addTraced(gpu, true);
    gpu.next();
    Recorded::Recorder rays(gpu);
    (void)plain.record(gpu, rays, {{frame}, {{light}, true}, {}, scene}, {65, 1, false});
    rays.done();
    require(uses(rays.work[1], {frame, light, vertices, trees, vertices, indices}), "The table of hardware rays has an empty place");
}

void uploads() {
    constexpr unsigned trees = raysynapse::render::lights::MAX_BYTES + raysynapse::render::shadows::MAX_BYTES + 65536;
    constexpr unsigned grid = trees + 512, scratch = grid + 128;
    std::array<unsigned, 36> words{};
    std::array<unsigned, 8> geometry{};
    const li::Upload upload(words, 4, trees, grid, scratch, geometry, grid - 32);
    require(upload.prefixBytes() == 16 && upload.gridAddress(12, 16) == grid + 32, "Wrong place of the words");
    unsigned next = 0;
    const auto copy = [&](auto data, rhi::ByteRange range) {
        constexpr std::array<rhi::ByteRange, 3> wanted{{{0, 16}, {grid, 128}, {grid - 32, 32}}};
        require(wanted.at(next) == range && data.size_bytes() == range.size, "Wrong light subrange");
        ++next;
    };
    reject<std::length_error>("Light upload exceeds buffer capacity", [&] { upload.record(scratch - 1, copy); });
    upload.checkPatches(14, 8, 29);
    reject("Light patch outside the diffuse grid", [&] { upload.checkPatches(14, 8, 38); });
    reject("Light patch outside the diffuse grid", [&] { (void)upload.gridAddress(3); });
    reject("Light patch outside the diffuse grid", [&] { (void)upload.gridAddress(21, 16); });
    reject("Invalid diffuse grid offset", [&] { li::Upload(words, 37, trees, grid, scratch, {}, 0).record(scratch, copy); });
    for (auto address : {trees - 4, trees + 1, grid - 28})
        reject<std::length_error>("Diffuse upload exceeds its reservation", [&] {
            li::Upload(words, 4, trees, grid, scratch, geometry, address).record(scratch, copy);
        });
    require(!next, "Invalid upload staged partial data");
    upload.record(scratch, copy);
    require(next == 3, "Missing changed tree suffix");
    next = 0;
    li::Upload(words, 4, trees, grid, scratch, {}, 0).record(scratch, copy);
    require(next == 2, "Unchanged tree must remain resident");
    next = 0;
    li::Upload(std::span(words).first(4), 0, 0, 0, 0, {}, 0).record(16, copy);
    require(next == 1, "Local lights only");
}

// What a frame puts into the light buffer. The grid starts after the trees, and the space of the view after the grid.
struct LightWords {
    static constexpr unsigned bounceFlags = 2, bounceClouds = 8, distantScale = 16;
    struct {
        unsigned trees = 512;
    } reservation;
    std::vector<std::uint32_t> lightWords = std::vector<std::uint32_t>(36, 1);
    std::vector<std::uint32_t> diffuseUpload = std::vector<std::uint32_t>(8, 2);
    unsigned diffuseOffset = 4, distantWord = 10, diffuseField = 0, grid = 128; // Bytes, with the light behind the words.
    bool diffuseReuse = false;
    unsigned begin = raysynapse::render::lights::MAX_BYTES + raysynapse::render::shadows::MAX_BYTES + 65536;
    unsigned diffuseDestination = begin + 480;
    [[nodiscard]] unsigned diffuseBegin() const { return begin + reservation.trees; }
    [[nodiscard]] unsigned pointsBegin() const { return diffuseBegin() + grid; }
};
void lightBuffer() {
    using test::Recorded;
    using Buffer = li::LightBuffer<Recorded>;
    LightWords packet;
    const auto grid = packet.diffuseBegin(), room = packet.pointsBegin();
    constexpr int shares = -1;
    const Recorded::Source sky{shares};
    const std::array<std::uint32_t, 4> table{5, 6, 7, 8};
    const auto draw = [&](Recorded& gpu, Buffer& lights, const Buffer::Extras& with = {}) {
        Recorded::Recorder recorder(gpu);
        lights.record(gpu, recorder, packet, room, with);
        recorder.done();
        return recorder.work;
    };
    using Loaded = Recorded::Recorder::Work::Loaded;
    const auto puts = [](const Loaded& piece, std::uint64_t at, std::span<const std::uint32_t> words) {
        return !piece.from && piece.at == at && std::ranges::equal(piece.bytes, std::as_bytes(words));
    };
    const auto takes = [](const Loaded& piece, std::uint64_t at, int from, std::uint64_t size) {
        return piece.from == from && piece.at == at && piece.size == size;
    };
    const std::span words(packet.lightWords);

    Recorded gpu;
    Buffer lights;
    require(!lights.bytes() && !gpu.alive(), "Lights take memory before anybody asked");
    require(lights.reserve(gpu, room) && !lights.reserve(gpu, room) && !lights.reserve(gpu, 16) && lights.bytes() == room && gpu.alive() == 1 && !gpu.waits,
            "The first buffer waits, or comes twice");
    // A probe finds zeros, not what the memory held before. Then the words come: the list, the grid and the changed trees.
    auto work = draw(gpu, lights);
    require(work.size() == 2 && work[0].kernel == "zero" && work[1].kernel == "load" && work[1].pieces.size() == 4, "A new buffer keeps what the memory held");
    require(puts(work[1].pieces[0], 0, words.first(4)) && puts(work[1].pieces[1], grid, words.subspan(4)) &&
                puts(work[1].pieces[2], packet.diffuseDestination, packet.diffuseUpload) && !work[1].pieces[3].size,
            "Words go to a wrong place");
    lights.submitted(gpu), gpu.next();
    // The sky and the clouds go over the words. The page table has a place of its own.
    const float scale = .5f;
    const std::uint32_t half = std::bit_cast<std::uint32_t>(scale), cloudy = 9;
    work = draw(gpu, lights, {.sky = &sky, .skyScale = scale, .clouds = true, .pages = {.at = 4096, .bytes = std::as_bytes(std::span(table))}});
    require(work.size() == 1 && work[0].pieces.size() == 7, "A steady buffer is cleared again");
    const auto& pieces = work[0].pieces;
    require(puts(pieces[3], grid + 8, std::span(&cloudy, 1)) && puts(pieces[4], grid + 88, std::span(&half, 1)) &&
                takes(pieces[5], grid + 24, shares, 64) && puts(pieces[6], 4096, table),
            "The sky, the clouds or the pages go to a wrong place");
    require(packet.lightWords[6] == 1, "The clouds changed the words of the scene");
    lights.submitted(gpu), gpu.next();
    // Without a grid nothing has a place for the sky.
    packet.distantWord = 0;
    require(draw(gpu, lights, {.sky = &sky})[0].pieces.size() == 4, "The light of the sky has no place, and is written");
    packet.distantWord = 10;
    lights.submitted(gpu), gpu.next();
    require(gpu.alive() == 1 && !gpu.waits, "A steady buffer waits or takes more memory");

    // A larger one takes over all that the old one held, before the words of the frame.
    const auto before = lights.buffer().id;
    require(lights.reserve(gpu, 2ull * room) && lights.bytes() == 2ull * room && lights.buffer().id != before && gpu.alive() == 2, "No room for a larger view");
    const auto grown = [&] {
        const auto all = draw(gpu, lights);
        return !gpu.waits && all.size() == 2 && all[0].kernel == "zero" && takes(all[1].pieces[0], 0, before, room) && puts(all[1].pieces[1], 0, words.first(4)) &&
               all[1].writes == std::vector{lights.buffer().id};
    };
    require(grown(), "The probes are lost when the buffer grows");
    gpu.abandon();
    require(lights.bytes() == 2ull * room && grown(), "A frame that was given up took the probes with it");
    lights.submitted(gpu), gpu.next();
    require(draw(gpu, lights).size() == 1, "The buffer grows a second time");
    for (unsigned i = 0; i < Recorded::flights; ++i)
        lights.submitted(gpu), gpu.next();
    require(gpu.alive() == 1 && gpu.bytes() == 2ull * room, "The old buffer stays");
    // Two views ask in turn before the frame begins. What the first one got is gone before the second one asks.
    gpu.world->memory = 6ull * room;
    require(lights.reserve(gpu, 3ull * room) && lights.reserve(gpu, 4ull * room) && gpu.alive() == 2, "A buffer that no frame used stays");
    gpu.world->memory = UINT64_MAX;
    (void)draw(gpu, lights), lights.submitted(gpu), gpu.next();
    // Growth in one frame after another waits for none of them. Each buffer stays for the frames that use it.
    for (unsigned i = 0; i < 2 * Recorded::flights; ++i) {
        require(lights.reserve(gpu, (5ull + i) * room), "No room for a view that is larger again");
        (void)draw(gpu, lights), lights.submitted(gpu), gpu.next();
        require(!gpu.waits && gpu.alive() <= long(Recorded::flights) + 1, "Growth waits, or keeps more than the frames in flight need");
    }
    // Memory suffices only for the old and the new buffer. Buffers of earlier frames have to be released first.
    const auto last = lights.bytes();
    gpu.world->memory = 2 * last + room;
    require(lights.reserve(gpu, last + room) && gpu.waits == 1 && gpu.alive() == 2, "A buffer that an earlier frame gave up stayed in the way");
    (void)draw(gpu, lights), lights.submitted(gpu), gpu.next();
    // Without room for both the old one stays, with all that it holds.
    const auto held = [&] {
        const auto all = draw(gpu, lights);
        lights.submitted(gpu), gpu.next();
        return all.size() == 1 && all[0].kernel == "load";
    };
    gpu.world->memory = 2 * last;
    reject<std::runtime_error>("Allocation failed", [&] { (void)lights.reserve(gpu, last + 2 * room); });
    require(lights.bytes() == last + room && held(), "A buffer that did not fit took the old one with it");
    reject<std::length_error>("Light upload exceeds buffer capacity", [&] {
        Recorded::Recorder recorder(gpu);
        lights.record(gpu, recorder, packet, room - 4, {});
    });
    // The same before any frame was sent. The next one has to find a buffer, or it would draw without any light.
    Recorded young;
    Buffer first;
    require(first.reserve(young, room), "No room for the first lights");
    young.world->memory = room;
    reject<std::runtime_error>("Allocation failed", [&] { (void)first.reserve(young, 2ull * room); });
    require(first.bytes() == room && young.alive() == 1, "A refusal left a new pipeline without lights");
    const auto lit = draw(young, first);
    require(lit.size() == 2 && lit[0].kernel == "zero" && lit[1].kernel == "load", "The first lights do not reach the card after a refusal");
}
// The light of a surface grid stands right behind the words that it was worked out for, and a frame with the same words uses it
// again. A frame without a picture can change it in two ways. Its list was sent and worked out light of its own, on any API. Or the
// list was given up, and the queue of a browser has brought the words all the same.
void keptGrid(bool browser) {
    using test::Recorded;
    Recorded gpu;
    test::Contents card(browser);
    li::LightBuffer<Recorded> lights;
    LightWords scene;
    scene.grid = 1024;
    require(lights.reserve(gpu, scene.pointsBegin()), "No room for the lights");
    const auto draw = [&](const LightWords& packet, bool sent) {
        Recorded::Recorder recorder(gpu);
        lights.record(gpu, recorder, packet, packet.pointsBegin(), {});
        recorder.done(), card.follow(recorder);
        if (sent)
            lights.submitted(gpu), gpu.next(), card.next();
        else
            gpu.abandon(), card.abandon();
    };
    draw(scene, true);
    const auto behind = scene.diffuseBegin() + (scene.lightWords.size() - scene.diffuseOffset) * 4;
    const std::vector light(64, std::byte(7));
    const auto shine = [&] { card.leave(lights.buffer().id, behind, light), card.next(); };
    const auto stands = [&] { return card.of(lights.buffer().id, behind, light.size()) == light; };
    shine();
    LightWords again = scene, probes = scene, larger = scene, dark = scene;
    again.diffuseReuse = true;
    draw(again, false), draw(again, true);
    require(stands() && !li::replacesGrid(again), "The frame that uses the light of a grid replaces it");
    dark.diffuseOffset = dark.distantWord = 0, dark.diffuseUpload.clear();
    draw(dark, false);
    require(stands() && !li::replacesGrid(dark), "Lights without a grid replace the light of one");
    // One more thing in the scene, or the field of the probes, which rests.
    larger.lightWords.resize(44, 3);
    probes.lightWords.resize(44, 4), probes.diffuseField = 1, probes.diffuseReuse = true;
    for (const auto& other : {larger, probes}) {
        draw(other, false);
        require(stands() != browser, "The stand-in brings bytes that it should not, or the other way round");
        require(stands() || li::replacesGrid(other), "Light that a frame without a picture went over is used again");
        shine();
    }
    LightWords sunset = scene; // As many words, with other light.
    sunset.lightWords[12] = 9;
    Recorded::Recorder recorder(gpu);
    lights.record(gpu, recorder, sunset, sunset.pointsBegin(), {});
    recorder.done(), card.follow(recorder);
    card.leave(lights.buffer().id, behind, std::vector(light.size(), std::byte(8)));
    gpu.next(), card.next(); // Sent, without a picture.
    require(!stands() && li::replacesGrid(sunset), "The light of a frame without a picture is taken for that of the last picture");
}
constexpr li::Room pointRoom{1024, 4096, 4096 + 161ull * 91 * 2 * 13 * 4};

void depthCoverage() {
    using enum detail::PointDepthSupport;
    using raysynapse::render::Material;
    // Draw 0 is stock, 1 a host surface, 2 one that looks behind itself, 3 host glass and 4 stock glass.
    raysynapse::render::Scene scene;
    scene.materials.resize(5);
    for (int host : {0, 1, 2})
        scene.materials[size_t(host) + 1].shader = host;
    scene.materials[3].lobes.transmission = scene.materials[4].lobes.transmission = 1;
    scene.draws.resize(5);
    for (unsigned id = 0; id < 5; ++id)
        scene.draws[id].material = id;
    const std::vector<std::uint8_t> seeing{0, 1, 0}, lobed{0, 0, 1};
    const detail::LobeRoute route(3, lobed);

    detail::PointDepthCoverage views;
    unsigned cut = 9, asked = 0; // Which draw tests its alpha, and how often a program was looked for.
    auto host = ready, holes = missing;
    const auto visit = [&](detail::PointDepthCoverage& cover, bool target, std::initializer_list<unsigned> draws,
                           bool thin = false, const detail::LobeRoute& lobes = {}) {
        asked = 0;
        return cover.complete(target, thin, std::span(draws.begin(), draws.size()), scene, lobes, seeing,
                              [&](unsigned id) { return id == cut; }, [&](const Material& m, bool tests) {
            ++asked;
            return tests ? holes : m.shader < 0 ? ready : host;
        });
    };
    require(visit(views, false, {0, 1}) && asked == 2, "An opaque scene lost its light points");
    host = pending;
    require(!visit(views, false, {1, 0}) && asked == 2, "A pending host program must wait");
    host = ready;
    require(visit(views, false, {1, 0}), "A compilation delay must not latch");

    // An alpha test without a depth program counts only while its draw is in the view.
    cut = 0;
    require(visit(views, false, {1}), "A cutout outside the view took the light points");
    holes = ready;
    require(visit(views, false, {0, 1}), "A cutout with a depth program took the light points");
    holes = missing, host = pending;
    require(!visit(views, false, {1, 0}) && asked == 2, "A pending program hid missing depth");
    cut = 9, host = ready;
    require(!visit(views, false, {0, 1}) && !asked, "Incomplete window changed quality with visibility");
    require(visit(views, true, {0, 1}), "Window fallback leaked to target cameras");
    require(!visit(views, true, {}, true) && !visit(views, true, {}), "Strips without depth became complete");

    // What draws after the solid scene has no depth to wait for, not even as a cutout.
    detail::PointDepthCoverage later;
    host = missing, cut = 2;
    require(visit(later, false, {0, 2, 3}, false, route) && asked == 1, "Late host surfaces took the light points");
    cut = 9;
    require(visit(later, false, {4}, false, route) && asked == 1, "Stock glass was not asked for its depth");
    cut = 4;
    require(!visit(later, true, {4}, false, route), "A stock cutout passed as late glass");
    require(!visit(later, false, {3}), "Host glass without its lobes draws with the solid scene");

    detail::PointDepthCoverage lazy;
    Effects effects;
    AmbientOcclusion ao{};
    ao.enabled = false, cut = 9;
    (void)li::points(effects, {640, 360}, ao, true, true, true, pointRoom,
                     [&] { return visit(lazy, false, {}, true); });
    require(visit(lazy, false, {0}), "Disabled point occlusion poisoned later draws");
}

void lightPoints() {
    Effects effects;
    constexpr glm::uvec2 size{641, 361};
    constexpr auto bytes = 161ull * 91 * 2 * 13 * 4;
    constexpr auto room = pointRoom;
    require(room.remaining(room.first) == bytes && room.remaining(room.first + bytes - 1) == 1,
            "The point reservation must include every future light");
    require(!room.remaining(room.first + bytes) && !room.remaining(room.first + bytes + 1) &&
                !room.remaining(room.first - 1) && !room.remaining(UINT64_MAX) &&
                !li::Room{4, 3, 10}.remaining(4) && !li::Room{4, 9, 8}.remaining(4),
            "An invalid tail wrapped into the contact reservation");
    AmbientOcclusion shade{.enabled = true};
    unsigned depthChecks = 0;
    bool covered = true;
    const auto select = [&](bool probes, bool available = true, li::Room budget = pointRoom) {
        return li::points(effects, size, shade, available, probes, true, budget, [&] {
            ++depthChecks;
            return covered;
        });
    };
    const auto dispatch = [](const li::Points& work) {
        std::string calls;
        li::draws(work).record('P', 'B', 'H', 'F', [&](char kernel, glm::uvec2 groups, unsigned layers, bool after) {
            require(groups == glm::uvec2{21, 12} && layers == (kernel == 'P' ? 1u : 2u), "Light point launch shape");
            require(after == !calls.empty(), "Light point storage barrier");
            calls += kernel;
        });
        return calls;
    };
    require(dispatch(select(true, false)).empty(), "Unavailable point programs");
    effects.lightPoints = LightPoints::everyPixel;
    require(dispatch(select(true)).empty(), "Forced per-pixel comparison");
    effects.lightPoints = LightPoints::automatic;
    effects.jointFiltering = true;
    require(dispatch(select(true)).empty(), "Joint filtering fallback");
    effects.jointFiltering = false;
    effects.finish.debug = Finish::layers;
    require(dispatch(select(true)).empty() && !depthChecks, "Disabled points inspected scene depth");
    effects.finish.debug = 0;
    const auto full = select(true);
    require(full.bytes == bytes && full.selected == LightPointState{true, true} && dispatch(full) == "PBHF",
            "Complete probe and horizon schedule");
    require(dispatch(select(false)) == "PHF", "Horizon without probes");
    covered = false;
    require(dispatch(select(true)) == "PB" && dispatch(select(false)).empty(), "Cutout depth fallback");
    covered = true;
    require(dispatch(select(true, true, {1024, 4096, room.limit - 1})).empty(), "Budget checked against today's prefix");
    require(dispatch(select(true, true, {1025, 4096, room.limit})).empty(), "Unaligned first word");
    require(dispatch(select(true, true, {4100, 4096, room.limit})).empty(), "Out-of-bounds point tail");
    shade.quality = OcclusionQuality::traced;
    const auto traced = select(true);
    require(traced.traced && traced.selected.occlusion && dispatch(traced) == "PB", "Traced occlusion filtered twice");
    require(dispatch(select(false)) == "P", "Traced points still need placement");
    depthChecks = 0;
    const auto small = li::points(effects, {640, 360}, shade, true, false, true, room,
                                  [&] { ++depthChecks; return true; });
    require(!small.bytes && !depthChecks, "Small view must trace per pixel");
}
namespace ao = passes::occlusion;

void occlusionLayout() {
    reject("Invalid occlusion field size", [] { (void)ao::Layout(0, 1, false); });
    reject("Invalid occlusion field size", [] { (void)ao::Layout(65536, 65536, false); });
    const ao::Layout pixels(65, 35, false), points(65, 35, true);
    require(pixels.field == 4 * (65 * 35 + 32) && points.scratch == 6 * 17 * 9 * 4 &&
            points.points == 26 * 17 * 9 * 4 && points.scratch < pixels.scratch, "Occlusion physical layout");
}

// The occlusion of one view as an adapter records it.
struct FieldView {
    using Recorded = test::Recorded;
    using Pass = ao::FieldPass<Recorded>;
    enum Loan { depth = -1, motion = -2, light = -3, clouds = -4, hierarchy = -5 };
    static constexpr ao::Choice pixels{.source = ao::Source::field}, points{.source = ao::Source::field, .rays = true, .early = true},
        elsewhere{.source = ao::Source::points};
    Recorded gpu;
    Pass pass;
    Recorded::Recorder recorder{gpu};
    AmbientOcclusion settings{.enabled = true, .quality = OcclusionQuality::traced};
    ao::Seen seen{.size = {65, 35}, .camera = {{}, {0, 0, -1}}, .accumulate = true};
    std::vector<Recorded::Source> scene;
    Recorded::Source lights{light};
    int shown = 0; // The field that the camera read.

    explicit FieldView(unsigned samples = 1, bool probes = true) { pass.create(gpu, 3, samples, probes, "sky-", true); }
    // Returns the programs in their order.
    std::string draw(unsigned view, const ao::Choice& choice, bool sent = true) {
        const auto first = recorder.work.size();
        detail::Constants frame{};
        frame.vp = glm::mat4(1), frame.bounce.w = -32;
        const auto constant = pass.prepare(gpu, view, seen, settings, choice, 4096);
        const auto* const field = pass.field(view);
        shown = field ? field->id : 0;
        require(bool(field) == (choice.source == ao::Source::field && constant.x > 0), "The camera and its constants disagree");
        if (pass.running())
            pass.record(gpu, recorder, view, {{{depth}}, {{motion}}, {lights}, {clouds}, scene},
                        pass.pending().lens(frame, true, false, 4096, 1 << 26));
        recorder.done();
        if (sent)
            pass.submitted(view, choice);
        gpu.next();
        std::string steps;
        for (auto i = first; i < recorder.work.size(); ++i)
            steps += (steps.empty() ? "" : " ") + recorder.work[i].kernel;
        return steps;
    }
    [[nodiscard]] const Recorded::Recorder::Work& last(unsigned back = 0) const { return recorder.work[recorder.work.size() - 1 - back]; }
    [[nodiscard]] int written() const { return last().writes.back(); } // The field of the last frame.
};

void fieldEffect() {
    constexpr auto pixels = "sky-ambient-occlusion-traced ambient-occlusion-filter",
                   points = "sky-ambient-occlusion-point-rays ambient-occlusion-point-smooth ambient-occlusion-point-filter";
    {
        FieldView plain(4, false);
        plain.settings.quality = OcclusionQuality::high;
        require(plain.gpu.kernels == 2 && !plain.gpu.alive(), "Horizons asked for the programs of rays, or for memory");
        require(plain.draw(0, FieldView::pixels) == "ambient-occlusion-horizon4 ambient-occlusion-filter4", "Horizons with four samples");
    }
    FieldView view;
    auto& gpu = view.gpu;
    using Ids = std::vector<int>;
    require(gpu.kernels == 6 && view.draw(0, {}).empty() && !gpu.alive(), "Occlusion that is off costs something");
    // Rays at light points are in time for the camera of the same frame, and need no motion.
    require(view.draw(0, FieldView::points) == points && view.shown == view.written(), "A cold trace came late");
    require(std::ranges::equal(std::span(view.last(2).reads).subspan(1), Ids{FieldView::depth, FieldView::light, FieldView::light, FieldView::clouds}),
            "The rays start from something else");
    require(std::ranges::count(view.last().reads, int(FieldView::motion)) == 0, "A fresh field read a motion that is not drawn");
    // Later the camera reads the field of the frame before, which the filter blends.
    for (unsigned i = 0; i < 6; ++i) {
        const auto before = view.written();
        require(view.draw(0, FieldView::points) == points && view.shown == before && view.written() != before, "The two fields do not take turns");
        require(std::ranges::count(view.last().reads, before) == 1 && std::ranges::count(view.last().reads, int(FieldView::motion)) == 1,
                "The filter blends another frame");
    }
    const auto fills = gpu.fills;
    const auto alive = gpu.alive();
    for (unsigned i = 0; i < 6; ++i)
        (void)view.draw(0, FieldView::points);
    require(gpu.fills == fills && gpu.alive() == alive && !gpu.waits, "A steady view binds again, allocates or waits");
    const auto before = view.written();
    (void)view.draw(0, FieldView::points, false);
    (void)view.draw(0, FieldView::points);
    require(view.shown == before, "A frame that was never sent became the history");

    // Rays at every pixel need more scratch. A refused buffer leaves the view as it was, and the history survives.
    const auto kept = view.written();
    gpu.refuse = 1;
    reject<std::runtime_error>("Allocation failed", [&] { view.draw(0, FieldView::pixels); });
    require(gpu.alive() == alive && !gpu.waits && view.draw(0, FieldView::points) == points && view.shown == kept, "A refusal cost the field");
    const auto grown = view.written();
    require(!view.pass.holds(0, view.seen.size, FieldView::pixels) && view.draw(0, FieldView::pixels) == pixels && view.shown == grown &&
                gpu.waits == 1 && gpu.alive() == alive, "More scratch cost the field");
    require(view.pass.holds(0, view.seen.size, FieldView::points) && view.draw(0, FieldView::points) == points && gpu.waits == 1,
            "Less scratch was made again");
    // Another size starts again, once each of its buffers is there.
    view.seen.size = {1024, 768};
    for (int nth : {1, 2, 3}) {
        gpu.refuse = nth;
        reject<std::runtime_error>("Allocation failed", [&] { view.draw(0, FieldView::points); });
        require(gpu.alive() == alive && gpu.waits == 1, "A refused size leaked, or took the accepted field");
    }
    require(view.draw(0, FieldView::points) == points && view.shown == view.written() && !view.pass.pending().step.frame && gpu.waits == 2 && gpu.alive() == alive,
            "Another size kept the old history or the old buffers");
    // Another view has its own fields.
    require(view.draw(1, FieldView::pixels) == pixels && !view.shown && gpu.alive() == 2 * alive, "A render target reads the field of the window");
    // The images of a view can go away without its field.
    const auto stays = view.written();
    gpu.idle();
    view.pass.unbind(1);
    require(view.draw(1, FieldView::pixels) == pixels && view.shown == stays && gpu.fills > fills, "The field went with the images");
    // With its light at the points a view gives the field back, but only once the frame is sent.
    (void)view.draw(1, FieldView::pixels);
    require(view.draw(1, FieldView::elsewhere, false).empty() && gpu.alive() == 2 * alive, "An abandoned frame gave the field back");
    require(view.draw(1, FieldView::elsewhere).empty() && gpu.alive() == alive, "Light points kept a field");
    const auto waits = gpu.waits;
    require(view.draw(1, FieldView::elsewhere).empty() && gpu.waits == waits, "A view without a field waits");

    // Hardware rays read the scene, and no table keeps it.
    view.pass.addQuery(gpu);
    require(view.pass.queryFile() == "sky-ambient-occlusion-point-query" && view.draw(0, FieldView::points) == points, "Rays without a scene");
    view.scene = {{FieldView::hierarchy}, {FieldView::hierarchy - 1}, {FieldView::hierarchy - 2}};
    require(view.draw(0, FieldView::points).starts_with("sky-ambient-occlusion-point-query ") &&
                view.last(2).reads.back() == FieldView::hierarchy - 2, "Hardware rays read another scene");
    for (unsigned i = 0; i < 6; ++i)
        (void)view.draw(0, FieldView::points);
    const auto held = gpu.fills;
    for (unsigned i = 0; i < 6; ++i)
        (void)view.draw(0, FieldView::points);
    require(gpu.fills == held + 6, "A table holds a scene that an edit can free");
    require(view.draw(0, FieldView::pixels) == pixels, "Rays at every pixel took the program of the points");
    gpu.idle();
    view.pass.release(0);
    view.pass.release(0);
    require(!gpu.alive(), "A view that is gone holds memory");
}

void occlusionChoice() {
    using ao::Source;
    AmbientOcclusion horizons{.enabled = true}, rays{.enabled = true, .quality = OcclusionQuality::traced};
    const li::Points none, probes{.selected = {.probes = true}}, shade{.selected = {.probes = true, .occlusion = true}},
        traced{.selected = {.occlusion = true}, .traced = true};
    const auto is = [](const ao::Choice& c, Source source, bool atPoints, bool early) {
        return c.source == source && c.rays == atPoints && c.early == early && c.retires() == (source == Source::points);
    };
    for (bool mirrored : {false, true}) {
        require(is(ao::choose(none, horizons, true, mirrored), Source::field, false, false) &&
                    is(ao::choose(probes, rays, true, mirrored), Source::field, false, false),
                "A view without occlusion at its points lost the pixel field");
        require(is(ao::choose(shade, horizons, true, mirrored), Source::points, false, false),
                "Horizons at light points kept a pixel field");
        // Traced points need the history of the field, so they never give it back.
        require(is(ao::choose(traced, rays, true, mirrored), Source::field, true, !mirrored),
                "Rays at light points lost their field, or a mirror ran them early");
    }
    require(is(ao::choose(none, rays, false, false), Source::none, false, false), "Missing programs chose occlusion");
    horizons.enabled = false;
    require(is(ao::choose(none, horizons, true, false), Source::none, false, false), "Disabled occlusion ran");

    // An accepted view without a field drops the history, so the next one starts afresh.
    detail::OcclusionTrack track{.settings = rays, .width = 65, .height = 35, .valid = true};
    const auto keeps = [&] { return ao::Work({65, 35, false}, track, rays, false, false, {}, false, false).step.history; };
    require(keeps(), "Two equal views lost their history");
    ao::Work{}.submitted(track);
    require(!keeps(), "A field came back with the motion of a view that had none");
}

void occlusion() {
    detail::OcclusionTrack track;
    const detail::OcclusionCamera camera{{}, {0, 0, -1}};
    const AmbientOcclusion rays{.enabled = true, .quality = OcclusionQuality::traced};
    const auto prepare = [&](bool points, bool cut = false, bool reset = false) {
        return ao::Work({65, 35, points}, track, rays, cut, reset, camera, false, true);
    };
    const auto run = [](ao::Work& work, bool tiled, bool fail = false) {
        std::string calls;
        work.record('H', 'R', 'F', 'P', 'S', 'U', tiled, [&](char program, glm::uvec3 groups, bool first) {
            const bool point = program == 'P' || program == 'S';
            const unsigned layers = point && !(tiled && program == 'S') ? 2 : 1;
            require(first == calls.empty() && groups == (point ? glm::uvec3(3, 2, layers) : glm::uvec3(9, 5, 1)),
                    "Occlusion grid or barrier order");
            if (fail && (program == 'F' || program == 'U'))
                throw std::runtime_error("Filter refused");
            calls += program;
        });
        return calls;
    };
    detail::Constants frame{};
    frame.vp = glm::mat4(1);
    frame.bounce.w = -32;
    frame.temporal.y = 42;
    auto cold = prepare(true);
    const auto bytes = 4096 + cold.size.points;
    const auto lens = cold.lens(frame, true, true, 4096, bytes);
    require(cold.step.current && cold.step.cameraField() == 1 && lens.control.y == 5 && lens.control.z == 0 &&
                lens.depth.z == 0 && lens.depth.w == 32 && lens.eye.w == 1024, "Cold point tracing");
    reject("Occlusion points outside light buffer", [&] { cold.lens(frame, true, false, 4096, bytes - 1); });
    reject("Occlusion points outside light buffer", [&] { cold.lens(frame, true, false, 3, bytes); });
    reject("Occlusion probe table outside light buffer", [&] { cold.lens(frame, false, false, 4096, 128); });
    reject<std::runtime_error>("Filter refused", [&] { run(cold, true, true); });
    require(!track.valid && run(cold, true) == "PSU", "Cold retry failed");
    reject<std::logic_error>("Unexpected occlusion recording", [&] { run(cold, true); });
    // The full camera list was rejected or only a prefix reached the queue.
    auto retry = prepare(true);
    require(retry.step.current && run(retry, false) == "PSU", "Prefix advanced history");
    retry.submitted(track);
    retry.submitted(track);
    auto warm = prepare(false);
    require(warm.step.history && warm.step.read == 1 && warm.step.write == 0 && warm.step.frame == 1 &&
                warm.lens(frame, false, false, 0, bytes).control.y == 15 && run(warm, false) == "RF",
            "Accepted point trace did not feed a warm pixel trace");
    require(prepare(true).step.cameraField() == 1, "Unsubmitted recording changed read parity");
    warm.submitted(track); // A later failure to present still owns the write side.
    require(track.parity == 0 && prepare(true, true).step.current && prepare(true, false, true).step.reproject,
            "Cut or motion reset reused an incompatible field");
    auto fallback = ao::Work({65, 35, false}, track, detail::supportedOcclusion(rays, false),
                             false, false, camera, false, false);
    require(!fallback.step.history && run(fallback, false) == "HF", "Missing probes bypassed horizon fallback");
    ao::Work off;
    require(track.valid && !off.step.run, "Disabled recording discarded accepted history");
    off.submitted(track);
    require(!track.valid, "Accepted disabled view retained stale motion");
}

void pointEffect() {
    using test::Recorded;
    Recorded gpu;
    passes::lighting::PointPass<Recorded> points;
    require(!points.ready(1) && !points.ready(4), "Light points exist before they were asked for");
    points.add(gpu, 2, 1, true, true);
    require(points.ready(1) && !points.ready(4) && gpu.kernels == 4, "One sample asked for other programs");
    points.add(gpu, 2, 4, true, false);
    require(points.ready(4) && gpu.kernels == 6, "A term that is off asked for a program");

    detail::PointFrame frame{};
    const Recorded::Lent light{{-2}, true};
    const auto draw = [&](unsigned view, unsigned samples, int depth, const passes::lighting::PointDraws& draws) {
        Recorded::Recorder recorder(gpu);
        points.record(gpu, recorder, view, samples, {{depth}}, light, frame, draws);
        recorder.done();
        return recorder.work;
    };
    // Every step reads and writes the points in the light buffer, and only the first one covers a single layer.
    const auto both = draw(1, 1, -1, {{20, 12}, true, true});
    require(both.size() == 4 && both[0].kernel == "point-place" && both[1].kernel == "point-probes" &&
                both[2].kernel == "point-shade" && both[3].kernel == "point-smooth", "The points are not in order");
    for (const auto& step : both)
        require(step.reads == std::vector<int>{-1, -2} && step.writes == std::vector<int>{-2} &&
                    step.groups == rhi::Groups{20, 12, step.kernel == "point-place" ? 1u : detail::pointLayers},
                "A step of the points uses something else");
    require(draw(0, 1, -1, {{20, 12}, true, false}).size() == 2 && draw(0, 1, -1, {{20, 12}, false, true}).size() == 3 &&
                draw(0, 1, -1, {}).empty(), "A term that is off still costs something");

    // Each frame in flight fills a table once. A steady view then fills nothing, whatever its constants are.
    for (unsigned i = 0; i < 2 * Recorded::flights; ++i) {
        gpu.next();
        frame.view.temporal.x = float(i);
        (void)draw(1, 1, -1, {{20, 12}, true, true});
    }
    const int steady = gpu.fills;
    gpu.next();
    (void)draw(1, 1, -1, {{20, 12}, true, true});
    require(gpu.fills == steady && steady == 1 + int(Recorded::flights) && !gpu.waits, "A steady view binds again or waits");
    // A new depth image, for example with other samples, is bound before it is read.
    gpu.next();
    const auto four = draw(1, 4, -3, {{20, 12}, true, false});
    require(gpu.fills == steady + 1 && four[0].kernel == "point-place4" && four[0].reads[0] == -3, "The view reads the old depth");
    gpu.idle();
    points.release(1);
    gpu.next();
    (void)draw(1, 1, -1, {{20, 12}, true, true});
    require(gpu.fills == steady + 2, "A released view kept its tables");
}

// The light buffer grows, and no effect that read the old one draws again. Without unbind() a table would keep its memory for good.
void lettingGo() {
    using test::Recorded;
    using Source = Recorded::Source;
    const auto check = [](Recorded& gpu, auto draw, auto unbind, const char* message) {
        const auto lent = [&](Source from) {
            from.id = -3;
            draw(from);
        };
        require(!test::comesBack(gpu, lent, [] {}), "The test does not see who holds on to a buffer");
        require(test::comesBack(gpu, lent, unbind) && !gpu.waits, message);
    };
    Recorded gpu;
    li::PointPass<Recorded> points;
    points.add(gpu, 2, 1, true, true);
    check(gpu, [&](const Source& lights) {
        Recorded::Recorder recorder(gpu);
        points.record(gpu, recorder, 1, 1, {{-1}}, {lights, true}, {}, {{20, 12}, true, true});
    }, [&] { points.unbind(); }, "Light points keep the old light buffer");

    passes::mixed::ContactPass<Recorded> contacts;
    contacts.add(gpu, 2, 1);
    detail::ContactPlan plan{};
    plan.sun = true, plan.count = 1;
    plan.frames[0].layout = {16, 257, 129, 1}, plan.frames[0].depth.x = 1, plan.frames[0].fans[0] = {0, 0, 3, 2};
    check(gpu, [&](const Source& lights) {
        const passes::mixed::Contacts work({.slot = 1, .samples = 1, .raster = {257, 129}, .output = {257, 129}}, &plan, 64 + 257 * 129 * 8);
        Recorded::Recorder recorder(gpu);
        recorder.disjoint = true;
        contacts.record(gpu, recorder, 1, 1, {{-1}}, {lights, true}, work);
    }, [&] { contacts.unbind(); }, "Contact shadows keep the old light buffer");

    li::BouncePass<Recorded> bounce;
    bounce.create(gpu, "sky-", true), bounce.add(gpu, true), bounce.addTraced(gpu, true);
    const std::array<Source, 3> scene{{{-4}, {-5}, {-6}}};
    check(gpu, [&](const Source& lights) {
        Recorded::Recorder recorder(gpu);
        (void)bounce.record(gpu, recorder, {{-1}, {lights, true}, {-2}, {}}, {65, 1, false});
        (void)bounce.record(gpu, recorder, {{-1}, {lights, true}, {-2}, scene}, {65, 1, false});
    }, [&] { bounce.unbind(); }, "Bounced light keeps the old light buffer");

    FieldView occlusion;
    check(occlusion.gpu, [&](const Source& lights) {
        occlusion.lights = lights;
        (void)occlusion.draw(0, FieldView::points);
        occlusion.lights = {FieldView::light};
    }, [&] { occlusion.pass.unbind(); }, "Ambient occlusion keeps the old light buffer");
}
} // namespace

int main() try {
    pages();
    diffuse();
    bounceEffect();
    uploads();
    lightBuffer();
    keptGrid(false), keptGrid(true);
    depthCoverage();
    lightPoints();
    pointEffect();
    occlusionLayout();
    occlusionChoice();
    occlusion();
    fieldEffect();
    lettingGo();
    std::cout << "Shadow pages, light uploads, probes, light points, occlusion and fallback checks passed\n";
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
