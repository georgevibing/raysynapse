// SPDX-License-Identifier: MIT
#include "../../passes/forward-draw.hpp"
#include "recorded-draws.hpp"
#include <algorithm>
#include <iostream>

namespace {
using namespace raysynapse;
namespace fw = gpu::passes::forward;
using Record = gpu::test::RecordedDraws;
constexpr auto noCommands = [] { return fw::Commands{}; };

// The surface has the numbers of its program and its table as well.
fw::Material<Record> material(bool twoSided, unsigned program, unsigned table, bool refused = false) {
    return {twoSided, program, table, {{int(program), 1}, {int(table), 1}}, refused};
}

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template<class Error, class Call> void reject(Call call) {
    try {
        call();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error("Forward work should have been rejected");
}

render::FramePacket<> packet(unsigned w = 97, unsigned h = 63) {
    render::FramePacket<> frame;
    frame.view.screen = {float(w), float(h), 0, 0};
    frame.instances.resize(4);
    frame.opaque = {3, 0};
    frame.transparent = {1, 2};
    return frame;
}

void submission() {
    namespace rhi = gpu::rhi;
    std::array<fw::Lease, 2> views;
    constexpr rhi::Domain device{7, 1};
    const auto record = [](fw::Lease& view, rhi::Domain owner) {
        view.begin(owner);
        view.retain(rhi::Import<rhi::Buffer>{{{owner, 0, 1}}, 128});
        view.seal();
    };
    record(views[0], device);
    reject<std::logic_error>([&] { (void)fw::Submission(views); });
    require(views[0].state() == rhi::QueueState::recorded, "Invalid tail pinned the first view");
    record(views[1], {7, 2});
    reject<std::invalid_argument>([&] { (void)fw::Submission(views); });
    require(views[1].abandon(), "Foreign device consumed a submission");
    record(views[1], device);
    fw::Submission batch(views);
    require(batch.accepted(5) == rhi::Ticket{device, 5}, "Lost native ticket");
    for (auto& view : views) {
        reject<std::logic_error>([&] { fw::retire(view, 4); });
        fw::retire(view, 5);
        record(view, device);
    }
    std::array<fw::Lease, 2> mixed;
    record(mixed[1], device);
    require(fw::Submission(mixed[1]).accepted(5).serial == 5, "Setup signal refused");
    fw::retire(mixed[1], 5);
    for (auto& view : mixed)
        record(view, device);
    require(!fw::Submission(mixed).accepted(5).serial, "Part of a batch accepted a replay");
    for (auto& view : mixed) {
        require(view.state() == rhi::QueueState::uncertain && view.size(), "Batch was only partly pinned");
        reject<std::logic_error>([&] { fw::retire(view, 5); });
        view.queueDestroyed(device);
    }
    require(!fw::Submission(views).accepted(5).serial, "Replayed queue signal");
    for (auto& view : views) {
        require(view.state() == rhi::QueueState::uncertain && view.size() && !view.abandon(),
                "Uncertain submission released a view");
        view.queueDestroyed(device);
        require(view.size() == 0, "Destroyed queue retained a view");
    }
    record(views[0], {7, 2});
    fw::Submission lost(views[0]);
    require(views[0].rejected(), "Confirmed native refusal retained resources");
    require(!fw::Submission(std::span<fw::Lease>{}).accepted(6).serial, "HUD created a lease");
}

void direct() {
    fw::Display display;
    const gpu::Lighting light{.clear = {.1f, .2f, .3f, .4f}};
    auto frame = packet();
    auto prepare = [&] { return display.window(frame, light, {97, 63}, 4, false); };
    auto view = prepare();
    require(view.clear == light.clear && view.instances.data() == frame.instances.data() &&
                view.uniforms.viewProjection == frame.view.viewProjection,
            "Frame constants or input views changed");
    bool selected = false, dispatched = false;
    view.cull(noCommands, [&] {
        selected = true;
        return fw::Selection{frame.opaque, true};
    });
    view.dispatch(noCommands, [&] { dispatched = true; });
    require(!selected && !dispatched, "Direct view called the culler");
    unsigned calls = 0;
    auto emit = [&](auto ids, bool blended, bool indirect) {
        require(!indirect && blended == (calls == 1) &&
                    std::ranges::equal(ids, blended ? frame.transparent : frame.opaque),
                "Forward pass order or draw IDs");
        ++calls;
    };
    view.draw(noCommands, emit);
    require(calls == 2, "Missing direct draws");
    reject<std::logic_error>([&] { view.draw(noCommands, emit); });
    reject<std::logic_error>([&] { display.recorded(view); });

    auto invalid = [&] { reject<std::invalid_argument>([&] { (void)prepare(); }); };
    frame.gpuDriven = true;
    invalid();
    frame = packet();
    frame.view.sampling = render::Sampling::temporal;
    invalid();
    frame = packet();
    frame.wireframe = {true};
    invalid();
    frame = packet();
    frame.transparent[1] = 4;
    invalid();
    frame = packet();
    frame.instances.pop_back();
    invalid();
    frame = packet();
    frame.opaque.clear();
    frame.transparent.clear();
    auto empty = prepare();
    empty.draw(noCommands, emit);
    require(calls == 2, "Empty scene emitted draws");
    display.rendered();
    reject<std::invalid_argument>([&] { (void)display.window(frame, light, {0, 0}, 4, false); });
    require(display.canCapture(), "Refusal cleared the previous capture");
    display.resized();
    require(!display.canCapture(), "Stale capture after resize");
}

void graphics(unsigned stride, bool refuseFirst = false) {
    namespace rhi = gpu::rhi;
    fw::Display display;
    const auto indirect = stride != 0;
    auto frame = packet();
    frame.opaque = {0, 1, 2, 3};
    frame.transparent = {3};
    frame.gpuDriven = indirect;
    const render::Draw ranges[]{{0, 0, 0, 3, {}, {}}, {1, 0, 0, 3, {}, {}},
                                {2, 0, 3, 3, {}, {}}, {3, 1, 6, 3, {}, {}}};
    const fw::Mesh mesh{ranges, true, {1, 9 * sizeof(render::Vertex)}, {2, 9 * 4}, 13};
    gpu::cull::Plan plan;
    require(plan.build(ranges, frame.opaque, true, 4), "Prepare culling list");
    if (indirect)
        display.bindArguments(55, 4 * stride, stride);
    const auto snapshot = [&] { return fw::Commands{55, plan.commands.size()}; };
    auto view = display.window(frame, {}, {97, 63}, 4, indirect);
    view.cull(snapshot, [&] { return fw::Selection{frame.opaque, true}; });
    unsigned writes = 0;
    bool available = false;
    const auto programs = [&](bool blended, unsigned slot) {
        if (slot == 0 && refuseFirst)
            return material(false, 0, 30, true);
        return material(slot == 1, blended && !available ? 0u : 20 + 2 * unsigned(blended) + slot, 30 + slot);
    };
    // A missing final program, stale cull range and short frame all fail
    // before staging, dispatch or the first direct draw. The same view retries.
    reject<std::invalid_argument>([&] { (void)fw::Batch(view, mesh, &plan, programs); });
    available = true;
    if (!indirect) { // A direct frame looks at no plan, so a device without culling can lend an empty one.
        const gpu::cull::Plan none;
        (void)fw::Batch(view, mesh, &none, programs);
        (void)fw::Batch(view, mesh, nullptr, programs);
    }
    if (indirect) {
        const auto invalid = [&] {
            reject<std::invalid_argument>([&] { (void)fw::Batch(view, mesh, &plan, programs); });
        };
        plan.runs.back().count = 2;
        invalid();
        plan.runs.back().count = 1;
        plan.runs.front().material = 1;
        invalid();
        plan.runs.front().material = 0;
        plan.commands.back().firstIndex = 0;
        invalid();
        plan.commands.back().firstIndex = 6;
        // The extra instance fits the buffer but belongs to another mesh.
        plan.commands.front().count = 3;
        invalid();
        plan.commands.front().count = 1;
        invalid();
        plan.commands.front().count = 2;
        // Both commands remain individually valid under the same material.
        std::swap(plan.commands[0], plan.commands[1]);
        invalid();
        std::swap(plan.commands[0], plan.commands[1]);
        auto separate = mesh;
        separate.runs = false;
        reject<std::invalid_argument>([&] { (void)fw::Batch(view, separate, &plan, programs); });
    }
    fw::Batch batch(view, mesh, &plan, programs);
    fw::Lease lease;
    constexpr auto bytes = 4 * sizeof(render::Instance);
    reject<std::invalid_argument>([&] { batch.bind(lease, {8, sizeof(gpu::Uniforms)}, {9, bytes - 1}); });
    reject<std::invalid_argument>([&] { batch.bind(lease, {1, sizeof(gpu::Uniforms)}, {9, bytes}); });
    require(lease.state() == rhi::QueueState::idle, "Failed preflight occupied a flight");
    batch.bind(lease, {8, sizeof(gpu::Uniforms)}, {9, bytes});
    view.dispatch(snapshot, [&] { ++writes; });
    Record to(plan);
    batch.record(to, snapshot);
    to.done();
    using enum Record::Kind;
    std::vector<Record::Call> wanted{{program, 20}, {table, 30}, {scene, 0, 2}, {scene, 2, 1}, {program, 21}, {table, 31},
                                     {scene, 3, 1}, {end}, {program, 23}, {table, 31}, {scene, 3, 1}, {end}};
    if (indirect)
        wanted[2] = {counted, 0}, wanted[3] = {counted, 1}, wanted[6] = {counted, 2};
    if (refuseFirst)
        wanted.erase(wanted.begin(), wanted.begin() + 4);
    require(writes == unsigned(indirect) && to.calls == wanted, "Forward path lost a draw, its order or its program");
    lease.submitting();
    require(lease.submitted({lease.ticket().domain, 9}), "Rejected accepted submission");
    reject<std::logic_error>([&] { fw::retire(lease, 8); });
    fw::retire(lease, 9);
    require(!lease.size() && lease.state() == rhi::QueueState::idle, "Forward resources did not retire");
}

// A program that a driver takes back between the checks and the pass must not draw with the table of another.
void changed() {
    fw::Display display;
    const auto frame = packet();
    const render::Draw ranges[]{{0, 0, 0, 3, {}, {}}, {1, 0, 0, 3, {}, {}}, {2, 0, 0, 3, {}, {}}, {3, 0, 0, 3, {}, {}}};
    const fw::Mesh mesh{ranges, true, {1, 3 * sizeof(render::Vertex)}, {2, 3 * 4}, 13};
    auto view = display.window(frame, {}, {97, 63}, 4, false);
    unsigned now = 20;
    fw::Batch batch(view, mesh, nullptr, [&](bool blended, unsigned) { return material(false, now + unsigned(blended), 30); });
    fw::Lease lease;
    batch.bind(lease, {8, sizeof(gpu::Uniforms)}, {9, 4 * sizeof(render::Instance)});
    now = 40;
    Record to;
    reject<std::logic_error>([&] { batch.record(to, noCommands); });
    require(to.calls.empty(), "A changed program drew");
}

void selectedInstances() {
    fw::Display display;
    display.bindArguments(55, 4 * 20, 20);
    auto frame = packet();
    frame.gpuDriven = true;
    frame.opaque = {3, 0, 2};
    frame.transparent.clear();
    const render::Draw ranges[]{{0, 0, 0, 3, {}, {}}, {1, 0, 0, 3, {}, {}},
                                {2, 0, 0, 3, {}, {}}, {3, 0, 0, 3, {}, {}}};
    const auto programs = [](bool, unsigned) { return material(false, 20, 30); };
    for (bool merge : {false, true}) {
        const fw::Mesh mesh{ranges, merge, {1, 3 * sizeof(render::Vertex)}, {2, 3 * 4}, 13};
        gpu::cull::Plan plan;
        require(plan.build(ranges, frame.opaque, merge, 4), "Prepare sparse culling list");
        auto view = display.window(frame, {}, {97, 63}, 4, true);
        view.cull([&] { return fw::Commands{55, plan.commands.size()}; },
                  [&] { return fw::Selection{frame.opaque, true}; });
        // Neither the missing ID nor a duplicate is detectable from mesh bounds.
        for (auto id : {1u, 3u}) {
            plan.commands[1].id = id;
            reject<std::invalid_argument>([&] { (void)fw::Batch(view, mesh, &plan, programs); });
        }
        plan.commands[1].id = 0;
        (void)fw::Batch(view, mesh, &plan, programs);
    }
}

void culling() {
    fw::Display display;
    constexpr auto stride = sizeof(gpu::cull::RootIndexed);
    display.bindArguments(17, 2 * stride, stride);
    fw::Commands args{17, 2};
    auto commands = [&] { return args; };
    auto frame = packet();
    frame.gpuDriven = true;
    auto prepare = [&] { return display.window(frame, {}, {97, 63}, 4, true); };
    auto view = prepare();
    unsigned writes = 0, calls = 0;
    auto write = [&] { ++writes; };
    auto emit = [&](auto ids, bool blended, bool indirect) {
        require(writes == 1 && blended == (calls == 1) && indirect == !blended &&
                    std::ranges::equal(ids, blended ? frame.transparent : frame.opaque),
                "Indirect draw before dispatch or incorrect transparency");
        ++calls;
    };
    reject<std::logic_error>([&] { view.dispatch(commands, write); });
    reject<std::logic_error>([&] { view.draw(commands, emit); });
    view.cull(commands, [] { return true; }, [] { return std::span<const unsigned>{}; });
    reject<std::logic_error>([&] { view.draw(commands, emit); });
    require(view.indirect() && calls == 0 && writes == 0, "Culling refusal had side effects");
    ++args.object;
    reject<std::logic_error>([&] { view.dispatch(commands, write); });
    --args.object;
    view.dispatch(commands, write);
    reject<std::logic_error>([&] { view.dispatch(commands, write); });
    --args.count;
    reject<std::logic_error>([&] { view.draw(commands, emit); });
    ++args.count;
    view.draw(commands, emit);
    require(calls == 2, "Missing indirect or transparent draws");

    auto failed = prepare();
    failed.cull(commands, [&] { return fw::Selection{frame.opaque, true}; });
    reject<std::runtime_error>([&] {
        failed.dispatch(commands, [&] {
            if (writes == 1)
                throw std::runtime_error("Rejected write");
        });
    });
    reject<std::logic_error>([&] { failed.draw(commands, emit); });

    const std::array survivors{0u};
    args.count = survivors.size();
    for (bool indirect : {false, true}) {
        auto compact = prepare();
        if (indirect)
            compact.cull(commands, [&] { return fw::Selection{survivors, true}; });
        else
            compact.cull(commands, [] { return false; }, [&]() -> std::span<const unsigned> { return survivors; });
        compact.dispatch(commands, write);
        compact.draw(commands, [&](auto ids, bool blended, bool useArguments) {
            require(useArguments == (indirect && !blended) &&
                        (blended ? std::ranges::equal(ids, frame.transparent) : std::ranges::equal(ids, survivors)),
                    "Fallback or compacted draw mismatch");
            ++calls;
        });
    }
    require(calls == 6 && writes == 2, "Fallback dispatch or missing draw");
}

void arguments() {
    fw::Display display;
    constexpr auto stride = sizeof(gpu::cull::Indexed);
    auto frame = packet();
    frame.gpuDriven = true;
    auto prepare = [&] { return display.window(frame, {}, {97, 63}, 4, true); };
    auto select = [&] { return fw::Selection{frame.opaque, true}; };
    fw::Commands args{45, 1};
    auto commands = [&] { return args; };
    auto invalid = [&] { reject<std::invalid_argument>([&] { prepare().cull(commands, select); }); };
    invalid();
    reject<std::invalid_argument>([&] { display.bindArguments(0, stride, stride); });
    reject<std::invalid_argument>([&] { display.bindArguments(45, stride - 1, stride); });
    reject<std::invalid_argument>([&] { display.bindArguments(45, stride, 4); });
    display.bindArguments(45, stride, stride);
    reject<std::logic_error>([&] { display.bindArguments(46, stride, stride); });
    args.count = 0;
    invalid();
    args.count = 2; // Two IDs but only space for one compacted command.
    invalid();
    args.count = SIZE_MAX;
    invalid();
    args.count = 1;
    auto old = prepare();
    old.cull(commands, select);
    unsigned writes = 0, draws = 0;
    auto write = [&] { ++writes; };
    auto emit = [&](auto, bool, bool) { ++draws; };
    old.dispatch(commands, write);
    auto current = prepare();
    current.cull(commands, select);
    reject<std::logic_error>([&] { old.draw(commands, emit); });
    current.dispatch(commands, write);
    current.draw(commands, emit);
    require(writes == 2 && draws == 2, "Overwritten indirect arguments reached an earlier view");
    std::array<unsigned, 1> survivors{0};
    auto fallback = [&] { return fw::Selection{survivors, false}; };
    auto first = prepare();
    first.cull(noCommands, fallback);
    auto second = prepare();
    survivors[0] = 3;
    second.cull(noCommands, fallback);
    reject<std::logic_error>([&] { first.draw(noCommands, emit); });
    unsigned visible = 0;
    second.draw(noCommands, [&](auto ids, bool blended, bool indirect) {
        require(!indirect && (blended || (ids.size() == 1 && ids[0] == 3)), "Fallback list changed");
        ++visible;
    });
    require(draws == 2 && visible == 2, "Overwritten CPU survivors reached an earlier view");
    frame.opaque.clear();
    args.count = 0;
    auto transparent = prepare();
    transparent.cull(commands, select);
    transparent.dispatch(commands, write);
    transparent.draw(commands, emit);
    require(writes == 2 && draws == 3, "An empty command list accessed indirect arguments");
}

void views() {
    fw::Display display, other;
    std::array list{gpu::RenderTarget{97, 63, 1}, gpu::RenderTarget{151, 89}};
    auto make = [&] { return display.targets(list, 2, 4096, false); };
    reject<std::logic_error>([&] { (void)display.targets(list, 2, 4096, true); });
    const std::vector heavy(13, gpu::RenderTarget{4096, 2048}); // 64 MiB each.
    reject<std::length_error>([&] { (void)display.targets(heavy, 2, 4096, false); });
    require(display.targets(heavy, 2, 4096, false, std::uint64_t(1) << 30).changed, "The free memory of the device was not asked");
    const auto abandoned = make();
    const auto set = make();
    require(set.changed && set.monitors, "Missing monitor descriptors");
    reject<std::logic_error>([&] { display.install(abandoned); });
    reject<std::logic_error>([&] { other.install(set); });
    display.install(set);
    reject<std::logic_error>([&] { display.install(set); });
    list[0].clearHint.a = 0;
    require(!make().changed, "Clear hint caused a replacement");
    list[0].clearHint.a = -1;
    reject<std::invalid_argument>([&] { (void)make(); });
    list[0].clearHint.a = 1;

    unsigned rendered = 0;
    auto record = [&](unsigned id) {
        const auto& shape = list[id];
        const auto frame = packet(shape.width, shape.height);
        auto view = display.target(id, set.images[id], frame, {}, 4);
        require(view.monitors == (id == 1) && view.extent == gpu::rhi::Extent{shape.width, shape.height},
                "Monitor sampled itself or used another view's extent");
        reject<std::logic_error>([&] { display.recorded(view); });
        view.draw(noCommands, [](auto, bool, bool) {});
        reject<std::logic_error>([&] { other.recorded(view); });
        display.recorded(view);
        reject<std::logic_error>([&] { display.recorded(view); });
        ++rendered;
    };

    auto invalid = packet();
    invalid.gpuDriven = true;
    reject<std::invalid_argument>([&] { (void)display.target(0, set.images[0], invalid, {}, 4); });
    reject<std::invalid_argument>([&] { (void)display.target(0, set.images[1], packet(), {}, 4); });
    require(!display.drawn()[0], "Rejected target marked drawn");
    record(0);
    require(display.drawn()[0] && !display.drawn()[1], "Monitor write contaminated another view");
    reject<std::logic_error>([&] { (void)make(); });
    reject<std::logic_error>([&] { (void)display.window(packet(), {}, {97, 63}, 4, false); });
    auto check = [&](const gpu::Hud& hud) { gpu::detail::checkHud(hud.quads(), std::span<const raysynapse::render::Format>(), display.drawn()); };
    reject<std::logic_error>([&] { check(gpu::Hud{}.target(1, {0, 0, 12, 12})); });

    record(1);
    // Both packets have been destroyed before the host retries the HUD.
    reject<std::invalid_argument>([&] { check(gpu::Hud{}.target(2, {0, 0, 12, 12})); });
    gpu::Hud hud;
    hud.target(1, {0, 0, 24, 24});
    check(hud);
    const auto first = display.submitted(hud);
    require(!display.canCapture() && display.stats().views == 0, "Early publication");
    reject<std::logic_error>([&] { other.presented(first); });
    display.presented(first);
    reject<std::logic_error>([&] { display.presented(first); });
    const auto stats = display.stats();
    require(rendered == 2 && stats.views == 2 && stats.quads == 1 && stats.batches == 1 && display.canCapture(),
            "HUD retry rerendered a view or lost statistics");

    record(1);
    display.missed();
    require(display.stats().views == 2 && display.canCapture(), "Surface miss altered displayed output");
    check(hud);
    record(1);
    const auto skipped = display.submitted(hud);
    require(skipped.stats.views == 1, "Surface miss accumulated extra views");
    display.missed();
    const auto next = display.submitted(hud);
    reject<std::logic_error>([&] { display.presented(skipped); });
    display.presented(next);
    require(display.stats().views == 0, "Failure after submission duplicated a view");

    for (unsigned i = 0; i < 4 * gpu::maxTargets; ++i)
        record(0);
    reject<std::logic_error>([&] { record(0); });
    display.presented(display.submitted(hud));
    require(display.stats().views == 4 * gpu::maxTargets, "Lost recorded views");
    display.install(display.targets({}, 2, 4096, false));
    require(display.drawn().empty(), "Targets not cleared");
    display.install(make());
    reject<std::invalid_argument>([&] { (void)display.target(0, set.images[0], packet(), {}, 4); });
    reject<std::logic_error>([&] { check(hud); });
}
} // namespace

int main() try {
    submission();
    direct();
    graphics(0);
    graphics(20);
    graphics(24);
    graphics(0, true);
    graphics(20, true);
    graphics(24, true);
    changed();
    selectedInstances();
    culling();
    arguments();
    views();
    std::cout << "Forward recording and display tests passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
