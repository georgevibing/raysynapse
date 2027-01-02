// SPDX-License-Identifier: MIT
#include "../../passes/upscale.hpp"
#include "recorded.hpp"
#include <iostream>
#include <set>

namespace {
using namespace raysynapse::gpu;
namespace up = passes::upscale;
using up::Program, up::Resource;
using test::Recorded;
using Programs = up::Programs<Recorded>;
using View = up::View<Recorded>;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
template<class Error, class Test>
void reject(std::string_view reason, Test test) {
    try {
        test();
    } catch (const Error& issue) {
        if (issue.what() == reason)
            return;
        throw;
    }
    throw std::runtime_error("Accepted: " + std::string(reason));
}

constexpr up::Extent render{70, 40}, shown{140, 80};
// What the frame around the steps has, with a number for each of its names.
constexpr int id(Resource one) { return -1 - int(one); }

struct Frame {
    Recorded& gpu;
    View& view;
    bool reconstructed = true;
    Recorded::Recorder recorder{gpu};

    [[nodiscard]] up::Constants area() const { return passes::bridge::prepare(render, shown, reconstructed, true); }
    [[nodiscard]] static Recorded::Lent lend(Resource one, graph::State use) {
        require(one != Resource::sky && one != Resource::drift && !(one >= Resource::high && one <= Resource::optics), "An adapter was asked for the sky");
        const bool written = use == up::written || use == passes::colour;
        require(!written || one == Resource::before || one == Resource::composed, "A step writes what is not its own");
        return {{.id = id(one), .stored = use == up::written ? rhi::Format::rgba16f : rhi::Format::none}, written};
    }
    [[nodiscard]] static Recorded::Target target(Resource one, rhi::Format format) { return {.id = id(one), .format = format}; }
    const Recorded::Target mask = target(Resource::mask, rhi::Format::rg8);
    void end() {
        recorder.done();
        gpu.next();
    }
};
const std::array groups{std::span<const Program>(up::finishes), std::span<const Program>(up::masks), std::span<const Program>(up::gas),
                        std::span<const Program>(up::clouds)};
Programs all(Recorded& gpu) {
    Programs programs;
    for (const auto some : groups)
        programs.add(gpu, some);
    return programs;
}
// High clouds at this drift.
detail::HighFrame high(float drift) {
    detail::HighFrame clouds{};
    clouds.ice.x = drift;
    return clouds;
}
View::CloudInputs clouds(const detail::HighFrame& from) {
    View::CloudInputs in{.sky = {.id = id(Resource::sky)}, .high = &from, .used = {35, 20}, .active = true};
    for (unsigned i = 0; i < in.count; ++i)
        in.images[i] = {.id = id(Resource::high) - int(i)};
    return in;
}

// Each program is there once, in one of the groups, and has a name of its own in a build.
void programs() {
    std::set<Program> seen;
    std::set<std::string_view> files;
    for (const auto some : groups)
        for (const auto one : some)
            require(seen.insert(one).second && files.insert(up::step(one).file).second, "A program of the upscaling is in two groups");
    require(seen.size() == up::steps.size(), "A program of the upscaling is in no group");
    for (unsigned i = 0; i < up::steps.size(); ++i)
        require(unsigned(up::steps[i].program) == i, "The steps have another order than their names");

    Recorded gpu;
    Programs programs;
    programs.add(gpu, up::finishes, true);
    require(programs.has(Program::linear) && !programs.has(Program::compose) && programs[Program::display].file == "upscale-finish-ps",
            "The spatial filter takes more than its two programs");
    require(programs.state(gpu) == rhi::Compiled::coming && programs.fault(gpu).empty(), "A program is ready before it is compiled");
    gpu.world->later.at("upscale-finish-ps") = rhi::Compiled::ready;
    require(programs.state(gpu) == rhi::Compiled::coming, "One program stands for both");
    gpu.world->later.at("upscale-finish-linear-ps") = rhi::Compiled::refused;
    require(programs.state(gpu) == rhi::Compiled::refused && programs.fault(gpu) == "The driver refused upscale-finish-linear-ps",
            "Nobody hears of a refused program");
    reject<std::logic_error>("This program of the upscaling was not created", [&] { (void)programs[Program::compose]; });
}

void reads() {
    Recorded gpu;
    const auto programs = all(gpu);
    View view(gpu, programs);
    require(!view.ready(), "The steps are ready without tables");
    view.create(true);
    const auto before = high(1), after = high(2);
    const auto is = [](const Recorded::Recorder::Work& work, Program program, std::initializer_list<Resource> reads, Resource writes) {
        std::vector<int> wanted;
        for (const auto one : reads)
            wanted.push_back(id(one));
        auto found = work.reads;
        std::erase_if(found, [](int one) { return one > 0; }); // Constants of its own.
        require(work.kernel == up::step(program).file && found == wanted && work.writes == std::vector{id(writes)},
                "A step of the upscaling reads or writes something else");
    };
    using R = Resource;
    for (const auto* from : {&before, &after}) {
        Frame frame{gpu, view};
        auto& work = frame.recorder.work;
        view.reflections(frame.recorder, Frame::lend, frame.mask, frame.area());
        is(work.at(0), Program::reflections, {R::frame, R::reflected, R::motion, R::before}, R::mask);
        require(view.take(clouds(*from), true), "A view that compares refused its clouds");
        const bool compares = view.drift(frame.recorder, Frame::lend, frame.mask, frame.area(), false);
        require(compares == (from == &after) && work.size() == (compares ? 3u : 1u), "The first clouds of a view have nothing to compare with");
        if (compares) {
            is(work[1], Program::drift, {R::sky, R::air, R::fibres, R::cells, R::wide, R::optics}, R::before);
            is(work[2], Program::clouds, {R::sky, R::high, R::before, R::motion}, R::mask);
            require(work[1].groups.x == 5 && work[1].groups.y == 3 && work[2].area.width == render.width && work[2].area.height == render.height,
                    "The clouds of the last frame have another size");
            const auto values = work[1].block<upscaling::CloudConstants>();
            require(values.previous.ice.x == 1 && values.used.x == 35 && values.mode.x == 1, "The drift is compared with other clouds");
        }
        view.snapshot(frame.recorder, Frame::lend, frame.area());
        is(work.back(), Program::snapshot, {R::frame, R::colour, R::motion}, R::before);
        require(work.back().groups.x == 9 && work.back().groups.y == 5, "The snapshot leaves out a part of the scene");
        view.composite(frame.recorder, Frame::lend, frame.mask, frame.area());
        is(work.back(), Program::composite, {R::frame, R::colour, R::motion, R::before}, R::mask);
        view.remember(frame.recorder, Frame::lend, Frame::target(R::before, rhi::Format::rgba16f), frame.area());
        is(work.back(), Program::remember, {R::reflected}, R::before);
        view.compose(frame.recorder, Frame::lend, frame.area());
        is(work.back(), Program::compose, {R::frame, R::colour, R::motion}, R::composed);
        view.finish(frame.recorder, Frame::lend, Frame::target(R::shown, rhi::Format::display), frame.area(), false);
        is(work.back(), Program::display, {R::frame, R::colour, R::motion, R::result}, R::shown);
        require(work.back().area.width == shown.width && work.back().area.height == shown.height, "The finish leaves out a part of the view");
        const auto values = work.back().block<up::Constants>();
        require(values.render.width == render.width && values.output.height == shown.height && values.fromFsr == 1 && values.photometric == 1,
                "The finish has other sizes");
        view.finish(frame.recorder, Frame::lend, Frame::target(R::shown, rhi::Format::rgba16f), frame.area(), true);
        is(work.back(), Program::linear, {R::frame, R::colour, R::motion, R::result, R::exposure}, R::shown);
        view.submitted();
        frame.end();
    }
    // The spatial filter reads the picture where a finish reads the result, and borrows it once.
    Frame frame{gpu, view, false};
    view.finish(frame.recorder, Frame::lend, Frame::target(R::shown, rhi::Format::display), frame.area(), false);
    is(frame.recorder.work.at(0), Program::display, {R::frame, R::colour, R::motion, R::colour}, R::shown);
    view.finish(frame.recorder, Frame::lend, Frame::target(R::shown, rhi::Format::rgba16f), frame.area(), true);
    is(frame.recorder.work.at(1), Program::linear, {R::frame, R::colour, R::motion, R::colour, R::exposure}, R::shown);
    frame.end();
}

// Which frame the next one compares its clouds with.
void drift() {
    Recorded gpu;
    const auto programs = all(gpu);
    View view(gpu, programs);
    view.create(true);
    const auto one = high(1), two = high(2), three = high(3);
    const auto draw = [&](const detail::HighFrame* from, bool cut, bool sent) {
        Frame frame{gpu, view};
        require(view.take(from ? clouds(*from) : View::CloudInputs{}, true), "A view that compares refused its clouds");
        const bool found = view.drift(frame.recorder, Frame::lend, frame.mask, frame.area(), cut);
        require(found == !frame.recorder.work.empty(), "The clouds recorded something else than they say");
        sent ? view.submitted() : view.discarded();
        frame.end();
        return found ? frame.recorder.work[0].block<upscaling::CloudConstants>().previous.ice.x : 0;
    };
    require(!draw(&one, false, true) && draw(&two, false, true) == 1, "Two frames of clouds are not compared");
    require(!draw(&two, false, true), "Clouds that stand still marked something");
    require(draw(&three, false, false) == 2 && draw(&three, false, true) == 2, "A frame that was given up counts as drawn");
    require(!draw(&one, true, true) && draw(&two, false, true) == 1, "A cut compares with the frame before it");
    view.cut();
    require(!draw(&one, false, true), "A view that started again compares");
    view.release();
    require(!view.take(clouds(one), true), "Clouds went into constants that were given back");
    view.create(true);
    require(!draw(&two, false, true), "A view with other images compares");
    // Clouds that come into a clear sky mark it, because the last frame had none.
    (void)draw(nullptr, false, true);
    Frame frame{gpu, view};
    require(view.take(clouds(one), true) && view.drift(frame.recorder, Frame::lend, frame.mask, frame.area(), false), "Clouds came unseen");
    frame.end();
}

void coverage() {
    Recorded gpu;
    const auto programs = all(gpu);
    View view(gpu, programs);
    view.create(false);
    const auto job = [](glm::ivec2 low, glm::ivec2 top, bool visible = true, bool sparks = false) {
        detail::VolumeJob gas{};
        gas.rect = {low, top}, gas.visible = visible, gas.view.sparks.x = sparks;
        return gas;
    };
    detail::VolumeFrame smoke;
    Frame frame{gpu, view};
    view.coverage(frame.recorder, Frame::lend, frame.mask, frame.area(), smoke);
    smoke.jobs = {job({80, 0}, {90, 10}), job({0, 0}, {8, 8}, false)};
    view.coverage(frame.recorder, Frame::lend, frame.mask, frame.area(), smoke);
    require(frame.recorder.work.empty() && frame.recorder.labels.empty(), "Gas outside the view opened the mask");
    smoke.jobs = {job({-5, 10}, {20, 60}), job({30, 5}, {40, 15}), job({3, 3}, {4, 4}, true, true)};
    view.coverage(frame.recorder, Frame::lend, frame.mask, frame.area(), smoke);
    const auto& work = frame.recorder.work;
    const std::array wanted{rhi::Area{0, 10, 20, 30}, rhi::Area{30, 5, 10, 10}, rhi::Area{0, 0, render.width, render.height}};
    require(work.size() == 1 + wanted.size() && work[0].kernel == "open" && frame.recorder.labels.size() == 1, "The mask opens once for all gas");
    for (std::size_t i = 0; i < wanted.size(); ++i) {
        const auto& [left, top, width, height] = work[1 + i].area;
        require(work[1 + i].kernel == "upscale-reactive" && left == wanted[i].left && top == wanted[i].top && width == wanted[i].width &&
                    height == wanted[i].height, "Gas marks another part of the view");
    }
    frame.end();
}

void bindings() {
    Recorded gpu;
    const auto programs = all(gpu);
    View view(gpu, programs);
    view.create(true);
    float at = 0;
    const auto draw = [&](unsigned frames) {
        for (unsigned n = 0; n < frames; ++n) {
            const auto now = high(++at);
            Frame frame{gpu, view};
            view.reflections(frame.recorder, Frame::lend, frame.mask, frame.area());
            require(view.take(clouds(now), true) && view.drift(frame.recorder, Frame::lend, frame.mask, frame.area(), false) == (at > 1), "Clouds went unseen");
            view.snapshot(frame.recorder, Frame::lend, frame.area());
            view.composite(frame.recorder, Frame::lend, frame.mask, frame.area());
            view.remember(frame.recorder, Frame::lend, Frame::target(Resource::before, rhi::Format::rgba16f), frame.area());
            view.compose(frame.recorder, Frame::lend, frame.area());
            view.finish(frame.recorder, Frame::lend, Frame::target(Resource::shown, rhi::Format::display), frame.area(), false);
            view.submitted();
            frame.end();
        }
    };
    draw(1 + Recorded::flights);
    const auto steady = gpu.fills;
    draw(3 * Recorded::flights);
    require(gpu.fills == steady && !gpu.waits, "A steady view binds again or waits");
    // An output pass can come and go, and an upscaler too. Each kind of finish binds a table of its own.
    for (unsigned n = 0; n < 4 * Recorded::flights; ++n) {
        const bool linear = n / 2 % 2;
        Frame frame{gpu, view, n % 2 == 0};
        view.finish(frame.recorder, Frame::lend, Frame::target(Resource::shown, linear ? rhi::Format::rgba16f : rhi::Format::display), frame.area(), linear);
        frame.end();
    }
    require(!gpu.waits, "A view waits for another finish");
}

void refusals() {
    Recorded gpu;
    const auto programs = all(gpu);
    View view(gpu, programs);
    view.create(false);
    const auto now = high(1);
    require(view.take({}, false), "A sky without high clouds needs a view that compares");
    require(!view.take(clouds(now), true), "Clouds went into a view without a place for them");
    view.create(true);
    require(!view.take(clouds(now), false), "A view that compares nothing took clouds");
    auto missing = clouds(now);
    missing.images[missing.cells] = {};
    require(!view.take(missing, true), "A view took clouds without one of their images");
    missing = clouds(now), missing.sky = {};
    require(!view.take(missing, true), "A view took clouds without their constants");

    // A view of the spatial filter alone has no other steps.
    Programs few;
    few.add(gpu, up::finishes);
    View spatial(gpu, few);
    spatial.create(false);
    Frame frame{gpu, spatial};
    reject<std::logic_error>("This program of the upscaling was not created", [&] { spatial.compose(frame.recorder, Frame::lend, frame.area()); });
    require(frame.recorder.work.empty(), "A step without a program recorded something");
}
} // namespace

int main() try {
    programs();
    reads();
    drift();
    coverage();
    bindings();
    refusals();
    std::cout << "Upscaling programs, inputs, clouds, gas, bindings and refusals passed\n";
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
