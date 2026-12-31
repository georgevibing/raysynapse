// SPDX-License-Identifier: MIT
#include "lab.hpp"
#include "offscreen.hpp"

namespace hardware {
namespace {
using Kind = Event::Kind;
constexpr rhi::Extent odd{127, 73};
constexpr std::array<Case, 1> shape{Case{odd, true, "triangle"}};

// The native calls between two points, without the bookkeeping of objects.
std::vector<Event> work(std::vector<Event> events) {
    std::erase_if(events, [](const Event& e) { return e.kind == Kind::create || e.kind == Kind::destroy || e.kind == Kind::allocate || e.kind == Kind::free; });
    return events;
}

Task compute(bool control) {
    Lab lab;
    const auto bump = lab.kernel("bump", 0, 0, 1);
    std::vector<unsigned> values(64);
    for (unsigned i = 0; i < values.size(); ++i) values[i] = i * i;
    const auto input = lab.words(Memory::upload, values);
    const auto data = lab.words(Memory::device, input->bytes);
    const auto output = lab.words(Memory::readback, input->bytes);
    Frame frame(lab);
    for (const auto& words : {input, data, output}) frame.retain(words);
    std::vector<Frame::Step*> steps;
    for (unsigned i = 0; i < (control ? 1u : 2u); ++i) steps.push_back(&frame.dispatch(bump, {4}, {}, {{data}}));
    frame.seal();

    (void)witness::take();
    auto& list = *frame.commands;
    change(list, *data.object, {}, copyTo);
    list.copy(*input.object, *data.object, data->bytes);
    change(list, *data.object, copyTo, computeChange);
    for (auto* step : steps) {
        if (step != steps.front()) change(list, *data.object, computeChange, computeChange);
        frame.run(*step);
    }
    change(list, *data.object, computeChange, copyFrom);
    list.copy(*data.object, *output.object, data->bytes);
    frame.submit();
    const auto events = work(witness::take());

    std::vector<std::byte> bytes(std::size_t(data->bytes));
    while (!frame.retire()) co_yield 0;
    while (!lab.bench->read(*output.object, bytes)) co_yield 0;
    const auto result = as<unsigned>(bytes);
    for (unsigned i = 0; i < values.size(); ++i) {
        const auto wanted = (values[i] * 3 + i + 1) * 3 + i + 1;
        require(result[i] == wanted, "Word " + std::to_string(i) + " is " + std::to_string(result[i]) + " and not " + std::to_string(wanted));
    }
    require(count(events, Kind::dispatch) == 2, "Expected two native dispatches");
    // The second pass reads what the first one wrote. Native APIs need a barrier for that. A browser orders
    // two dispatches by itself.
    const auto first = std::ranges::find(events, Kind::dispatch, &Event::kind);
    const auto between = std::span(first + 1, std::ranges::find(first + 1, events.end(), Kind::dispatch, &Event::kind));
    const auto ordered = std::ranges::any_of(between, [&](const Event& e) {
        return e.object == data.number && e.after == Word::storage && (e.kind == Kind::transition || (!lab.bench->shares() && e.kind == Kind::use));
    });
    require(ordered, "No native order between the two dispatches");
    save("compute.words", bytes);
    std::cout << "Two dispatches of " << first->x << " x 1 x 1 groups gave " << result.size() << " exact words\n";
}

// A frame that draws the triangle. Draw receives the encoder inside the open pass.
template<class Draw> Data triangle(Frame& frame, const Program& program, const Mesh& mesh, const Shot& image, const Clock* clock, Draw&& draw) {
    auto& list = *frame.commands;
    change(list, *image.object, {}, target);
    list.begin(*image.object, Load::clear, Store::store, background, clock);
    list.bind(dynamic_cast<Raster&>(*program.object), *mesh.vertices.object, sizeof(Vertex), *mesh.indices.object);
    draw(list);
    list.end();
    change(list, *image.object, target, copyFrom);
    return frame.capture(image);
}

Task indirect(bool control) {
    Lab lab;
    const auto write = lab.kernel("arguments", 0, 0, 2);
    const auto program = lab.raster("attributes-vs", "indexed-ps", 0, true);
    const Mesh mesh(lab);
    // An index count of zero draws nothing at all.
    const std::vector<unsigned> request{control ? 0u : unsigned(order.size()), 1, 0, 0, 0, 0, 0, 0};
    const auto wanted = lab.words(Memory::upload, request);
    const auto source = lab.words(Memory::device, wanted->bytes), written = lab.words(Memory::device, wanted->bytes);
    const auto image = lab.shot(odd);
    Frame frame(lab);
    for (const auto& words : {wanted, source, written, mesh.vertices, mesh.indices}) frame.retain(words);
    frame.retain(image);
    frame.retain(program);
    auto& step = frame.dispatch(write, {1}, {}, {{written, source}});
    frame.seal();
    const rhi::GraphicsEncoder encoder(lab.domain(), mesh.bound(), 1);
    constexpr std::uint64_t version = 7;
    const rhi::Indirect run{{written.import, {0, 20}, written->bytes}, version, 20, 1};
    (void)refused<std::invalid_argument>([&] { (void)encoder.indirect(run, version - 1, 0, 1); }, "Accepted arguments of an older version");

    (void)witness::take();
    auto& list = *frame.commands;
    change(list, *source.object, {}, copyTo);
    list.copy(*wanted.object, *source.object, source->bytes);
    change(list, *source.object, copyTo, computeChange);
    frame.run(step);
    change(list, *written.object, computeChange, arguments);
    const auto output = triangle(frame, program, mesh, image, nullptr, [&](Commands& commands) {
        const auto draw = encoder.indirect(run, version, 0, 1);
        commands.drawIndirect(*written.object, draw.arguments.range.offset);
    });
    frame.submit();
    const auto events = work(witness::take());
    while (!frame.retire()) co_yield 0;
    std::vector<std::byte> bytes(std::size_t(output->bytes));
    while (!lab.bench->read(*output.object, bytes)) co_yield 0;
    const auto pixels = tight(odd, bytes);
    compare(shape[0], pixels.bytes);
    const auto drawn = std::ranges::find(events, Kind::drawIndirect, &Event::kind);
    require(drawn != events.end() && drawn->object == written.number && !count(events, Kind::draw), "Expected one indirect draw from the written buffer");
    const auto wrote = std::ranges::find(events, Kind::dispatch, &Event::kind);
    require(wrote < drawn, "The arguments were written too late");
    save("indirect.rgba", pixels.bytes);
    std::cout << "A dispatch wrote the arguments of the draw " << size(odd) << '\n';
}

Task indirectCompute(bool control) {
    Lab lab;
    const auto write = lab.kernel("arguments", 0, 0, 2), mark = lab.kernel("count", 0, 0, 1);
    constexpr unsigned groups = 5;
    const std::vector<unsigned> request{control ? groups - 1 : groups, 1, 1, 0, 0, 0, 0, 0}, empty(16);
    const auto wanted = lab.words(Memory::upload, request), zeros = lab.words(Memory::upload, empty);
    const auto source = lab.words(Memory::device, wanted->bytes), written = lab.words(Memory::device, wanted->bytes);
    const auto marks = lab.words(Memory::device, zeros->bytes), output = lab.words(Memory::readback, zeros->bytes);
    Frame frame(lab);
    for (const auto& words : {wanted, zeros, source, written, marks, output}) frame.retain(words);
    auto& first = frame.dispatch(write, {1}, {}, {{written, source}});
    auto& second = frame.bind(mark, {}, {{marks}});
    frame.seal();

    (void)witness::take();
    auto& list = *frame.commands;
    for (const auto& [from, to] : {std::pair{wanted, source}, std::pair{zeros, marks}}) {
        change(list, *to.object, {}, copyTo);
        list.copy(*from.object, *to.object, to->bytes);
        change(list, *to.object, copyTo, computeChange);
    }
    frame.run(first);
    change(list, *written.object, computeChange, arguments);
    frame.lease.require(written.import);
    list.dispatchIndirect(dynamic_cast<Kernel&>(*mark.object), frame.resolve(second.bindings), *written.object, 0);
    change(list, *marks.object, computeChange, copyFrom);
    list.copy(*marks.object, *output.object, marks->bytes);
    frame.submit();
    const auto events = work(witness::take());
    while (!frame.retire()) co_yield 0;
    std::vector<std::byte> bytes(std::size_t(output->bytes));
    while (!lab.bench->read(*output.object, bytes)) co_yield 0;
    const auto result = as<unsigned>(bytes);
    for (unsigned i = 0; i < result.size(); ++i)
        require(result[i] == (i < groups ? 100 + i : 0), "Group " + std::to_string(i) + " left " + std::to_string(result[i]));
    const auto run = std::ranges::find(events, Kind::dispatchIndirect, &Event::kind);
    require(run != events.end() && run->object == written.number && count(events, Kind::dispatch) == 1, "Expected one indirect dispatch from the written buffer");
    save("indirect-compute.words", bytes);
    std::cout << "A dispatch wrote the count of " << groups << " groups for the next one\n";
}

Task queries(bool control) {
    Pixels pictures[2];
    for (const bool timed : {true, false}) {
        Lab lab({.clock = timed});
        const auto program = lab.raster("attributes-vs", "indexed-ps", 0, true);
        const Mesh mesh(lab);
        const auto image = lab.shot(odd);
        const auto resolved = lab.words(Memory::device, 256), stamps = lab.words(Memory::readback, 256);
        Frame frame(lab);
        for (const auto& words : {resolved, stamps, mesh.vertices, mesh.indices}) frame.retain(words);
        frame.retain(image);
        frame.retain(program);
        frame.seal();
        const rhi::GraphicsEncoder encoder(lab.domain(), mesh.bound(), 1);
        constexpr Clock clock{2, 3};
        const bool used = timed && !control;
        (void)witness::take();
        const auto output = triangle(frame, program, mesh, image, used ? &clock : nullptr,
            [&](Commands& commands) { commands.drawIndexed(encoder.indexed({0, unsigned(order.size()), 0, 1}).indexCount); });
        if (used) {
            change(*frame.commands, *resolved.object, {}, copyTo);
            frame.commands->resolve(clock, *resolved.object);
            change(*frame.commands, *resolved.object, copyTo, copyFrom);
            frame.commands->copy(*resolved.object, *stamps.object, 16);
        }
        frame.submit();
        const auto events = work(witness::take());
        while (!frame.retire()) co_yield 0;
        std::vector<std::byte> bytes(std::size_t(output->bytes));
        while (!lab.bench->read(*output.object, bytes)) co_yield 0;
        pictures[timed] = tight(odd, bytes);
        compare(shape[0], pictures[timed].bytes);

        const auto stamped = count(events, Kind::stamp), asked = count(events, Kind::resolve);
        if (!timed) {
            require(!stamped && !asked, "Timestamps without a request");
            std::cout << "Without a clock no query reached the device\n";
            continue;
        }
        require(stamped == 2 && asked == 1, "Expected two timestamps and one resolve");
        const auto kinds = [&](Kind kind) { return std::ranges::find(events, kind, &Event::kind) - events.begin(); };
        require(events[std::size_t(kinds(Kind::stamp))].x == clock.first && kinds(Kind::stamp) < kinds(Kind::draw) && kinds(Kind::draw) < kinds(Kind::resolve),
                "The timestamps do not enclose the draw");
        bytes.resize(256);
        while (!lab.bench->read(*stamps.object, bytes)) co_yield 0;
        const auto ticks = as<std::uint64_t>(bytes);
        require(ticks[0] && ticks[1] > ticks[0], "Timestamps do not advance");
        const auto elapsed = double(ticks[1] - ticks[0]) * lab.bench->tick();
        require(elapsed < 1e9, "Implausible time for one triangle");
        std::cout << "Two timestamps around the draw are " << elapsed << " ns apart\n";
    }
    require(pictures[0].bytes == pictures[1].bytes, "Timestamps changed the picture");
    save("queries.rgba", pictures[1].bytes);
}

// The remaining checks use the interface of the effects.
struct Scene {
    explicit Scene(Offscreen& owner) : device(owner) {}
    [[nodiscard]] rhi::Buffer corners() const { return device.corners(std::as_bytes(std::span(geometry))); }
    void start() {
        frame = {device.target(odd), device.output(odd), corners(), device.order(order)};
        pixels.assign(std::size_t(odd.width) * odd.height * 4, std::byte{0x5a});
    }
    void draw(rhi::Buffer from) {
        auto changed = frame;
        changed.corners = from;
        ticket = device.submit(changed);
    }
    // The caller lets go of everything while the work is still pending.
    void submit() {
        draw(frame.corners);
        device.release(frame.target);
        for (const auto buffer : {frame.output, frame.corners, frame.order}) device.release(buffer);
    }
    [[nodiscard]] bool poll() {
        if (device.poll(ticket, pixels)) return true;
        require(std::ranges::all_of(pixels, [](auto c) { return c == std::byte{0x5a}; }), "Pending readback modified the destination");
        return false;
    }
    Offscreen& device;
    Offscreen::Frame frame;
    rhi::Ticket ticket;
    std::vector<std::byte> pixels;
};

Task stale(bool control) {
    Offscreen device, other;
    std::cout << "Hardware adapter " << device.name() << '\n';
    Scene scene(device);
    const auto old = scene.corners();
    device.release(old);
    const auto foreign = other.corners(std::as_bytes(std::span(geometry)));
    (void)witness::take();
    scene.start();
    // The next buffer took the free slot of the released one.
    const auto next = scene.frame.output;
    require(old.id.slot == next.id.slot && old.id.generation != next.id.generation, "The slot was not reused");
    const auto before = count(witness::take(), Kind::draw);
    const auto expired = refused<std::invalid_argument>([&] { scene.draw(control ? scene.frame.corners : old); }, "Accepted an expired handle");
    const auto away = refused<std::invalid_argument>([&] { scene.draw(foreign); }, "Accepted a handle of another device");
    require(!before && work(witness::take()).empty(), "A refused handle reached the native device");
    scene.submit();
    const auto events = witness::take();
    require(count(events, Kind::draw) == 1, "Expected one native draw");
    while (!scene.poll()) co_yield 0;
    compare(shape[0], scene.pixels);
    save("stale.rgba", scene.pixels);
    std::cout << "Slot " << old.id.slot << " generation " << old.id.generation << " refused: " << expired << '\n'
              << "Handle of another device refused: " << away << '\n';
}

Task unsupported(bool control) {
    Lab lab;
    auto& bench = *lab.bench;
    require(bench.supports(Format::rgba8, Access::storageWrite) && bench.supports(Format::rgba8srgb, Access::sample), "The device lacks a required format");
    require(!bench.supports(Format::rgba8srgb, Access::storageWrite), "The device reports storage for sRGB pictures");
    (void)witness::take();
    const auto format = refused<Unsupported>([&] { (void)bench.picture({64, 64}, control ? Format::rgba8 : Format::rgba8srgb); }, "Accepted an unsupported picture");
    const auto native = witness::take();
    require(native.empty(), "An unsupported request made a native object");
    std::cout << "Storage for sRGB is absent and was refused: " << format << '\n';

    Offscreen device;
    const auto widest = device.limits().maxTexture2D;
    (void)witness::take();
    const auto extent = refused<std::invalid_argument>([&] { (void)device.target({widest + 1, 1}); }, "Accepted an oversized target");
    const auto stride = refused<std::invalid_argument>([&] { (void)device.corners(std::array<std::byte, 4096>{}, 4096); }, "Accepted an oversized stride");
    require(witness::take().empty(), "An oversized request made a native object");
    std::cout << "Width " << widest + 1 << " refused: " << extent << "\nStride 4096 refused: " << stride << '\n';
    (void)bench.picture({64, 64}, Format::rgba8);
    require(count(witness::take(), Kind::create) == 1, "The supported request made no object");
    co_return;
}

Task presentation(bool control) {
    Lab lab({.surface = true});
    auto& bench = *lab.bench;
    const auto program = lab.raster("attributes-vs", "indexed-ps", 0, true);
    const Mesh mesh(lab);
    const auto surface = bench.surface(odd);
    const auto show = [&](Frame& frame, bool draw) {
        const auto image = lab.shot(bench.acquire(*surface));
        for (const auto& words : {mesh.vertices, mesh.indices}) frame.retain(words);
        frame.retain(image);
        frame.retain(program);
        frame.seal();
        const auto output = triangle(frame, program, mesh, image, nullptr, [&](Commands& commands) {
            if (draw) commands.drawIndexed(unsigned(order.size()));
        });
        change(*frame.commands, *image.object, copyFrom, shown);
        frame.submit(surface.get());
        bench.present(*surface);
        lab.release(image);
        return output;
    };
    (void)witness::take();
    std::vector<std::byte> bytes(std::size_t(Bench::footprint(odd).size));
    for (unsigned turn = 0; turn < 2; ++turn) {
        Frame frame(lab);
        const auto output = show(frame, !(control && turn));
        const auto events = work(witness::take());
        require(count(events, Kind::present) == 1 && count(events, Kind::submit) == 1,
                "Expected one submission and one presentation, not " + std::to_string(count(events, Kind::submit)) + " and " + std::to_string(count(events, Kind::present)));
        while (!frame.retire()) co_yield 0;
        while (!bench.read(*output.object, bytes)) co_yield 0;
        const auto pixels = tight(odd, bytes);
        compare(shape[0], pixels.bytes);
        if (turn) {
            save("presentation.rgba", pixels.bytes);
            std::cout << "The picture after the gap is complete\n";
            break;
        }
        std::cout << "Presented " << size(odd) << " with native result " << std::ranges::find(events, Kind::present, &Event::kind)->x << '\n';
        // Without an area there is no picture to draw on. The frame is skipped and nothing is submitted.
        bench.resize(*surface, {});
        (void)witness::take();
        require(!bench.acquire(*surface), "Acquired a picture from an empty surface");
        const auto skipped = work(witness::take());
        require(!count(skipped, Kind::submit) && !count(skipped, Kind::present), "Presented an empty surface");
        std::cout << "Skipped one frame without a surface\n";
        bench.resize(*surface, odd);
        (void)witness::take();
        co_yield 0;
    }
}

Task loss(bool control) {
    {
        Offscreen device;
        std::cout << "Hardware adapter " << device.name() << '\n';
        Scene scene(device);
        scene.start();
        witness::hold();
        scene.submit();
        for (unsigned i = 0; i < 20; ++i) {
            require(!scene.poll(), "The work was not pending");
            co_yield 0;
        }
        if (!control) witness::lose();
        std::string reason;
        for (unsigned i = 0; reason.empty() && i < 200; ++i) {
            try {
                require(!scene.poll(), "Work completed on a lost device");
            } catch (const std::exception& error) {
                reason = error.what();
            }
            co_yield 0;
        }
        witness::open(); // Let the native queue drain before the owner goes away, and a page make the calls that it held back.
        co_yield 0;
        require(!reason.empty(), "The device did not report its loss");
        require(device.state() == rhi::QueueState::uncertain, "A lost device released its pending work");
        (void)refused<std::logic_error>([&] { (void)device.target(odd); }, "Created a target on a lost device");
        std::cout << "Lost with work pending: " << reason << '\n';
    }
    witness::renew();
    while (!witness::ready()) co_yield 0;
    Offscreen device;
    std::cout << "Hardware adapter " << device.name() << '\n';
    Scene scene(device);
    scene.start();
    scene.submit();
    while (!scene.poll()) co_yield 0;
    compare(shape[0], scene.pixels);
    save("loss.rgba", scene.pixels);
    std::cout << "A new device drew the triangle\n";
}

Task completion(bool control) {
    Offscreen device;
    std::cout << "Hardware adapter " << device.name() << '\n';
    Scene scene(device);
    scene.start();
    witness::hold();
    scene.submit();
    (void)witness::take();
    if (control) witness::open();
    constexpr unsigned polls = 100;
    for (unsigned i = 0; i < polls; ++i) {
        const bool done = scene.poll();
        if (done) witness::open();
        require(!done, "Completed while the queue was held");
        co_yield 0;
    }
    const auto early = witness::take();
    require(device.state() == rhi::QueueState::submitted && !count(early, Kind::destroy) && !count(early, Kind::free),
            "Released an object that the queue still holds");
    witness::open();
    while (!scene.poll()) co_yield 0;
    require(device.state() == rhi::QueueState::idle, "The flight stayed occupied");
    compare(shape[0], scene.pixels);
    // Target, packed and returned picture, corners and their order. Their handles were released before the first poll.
    const auto retired = count(witness::take(), Kind::destroy);
    require(retired >= 4, "Only " + std::to_string(retired) + " objects were released after completion");
    save("completion.rgba", scene.pixels);
    std::cout << "Held for " << polls << " polls without a release, then released " << retired << " objects\n";
}
} // namespace

std::span<const Mode> deviceModes() {
    static constexpr Mode modes[]{
        {"rhi-compute", compute}, {"rhi-graphics-indirect", indirect}, {"rhi-indirect-compute", indirectCompute},
        {"rhi-queries", queries}, {"rhi-stale-foreign", stale}, {"rhi-unsupported", unsupported},
        {"rhi-presentation", presentation}, {"rhi-loss", loss}, {"rhi-completion", completion},
    };
    return modes;
}

Task begin(std::string_view name, bool control) {
    for (const auto modes : {deviceModes(), graphModes()})
        for (const auto& mode : modes)
            if (mode.name == name) {
                witness::watch();
                std::cout << "Hardware mode " << name << (control ? " control" : "") << '\n';
                return mode.run(control);
            }
    throw std::invalid_argument("Unknown hardware mode " + std::string(name));
}
} // namespace hardware
