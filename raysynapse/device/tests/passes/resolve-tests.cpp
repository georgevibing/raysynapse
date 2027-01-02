// SPDX-License-Identifier: MIT
#include "../../passes/resolve.hpp"
#include "recorded.hpp"
#include <iostream>

namespace {
using namespace raysynapse::gpu;
namespace rs = passes::resolve;
using rs::Into, rs::Look, rs::Program;
using test::Recorded;
using Pass = rs::ResolvePass<Recorded>;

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

constexpr rhi::Extent full{70, 40};
// What the frame around it has. A view has two histories and two halves of its detail.
enum : int { constants = -1, thin = -2, scene = -3, motion = -4, history = -5, sky = -7, detail = -8, exposure = -10, shown = -11 };

struct Frame {
    Recorded& gpu;
    Pass& pass;
    Look look;
    unsigned view = 0;
    Recorded::Recorder recorder{gpu};

    // Every view has resources of its own.
    [[nodiscard]] int of(int one) const { return one - 20 * int(view); }
    [[nodiscard]] Pass::Inputs inputs(int numbers, int picture) const {
        const auto exact = [&](int id) {
            return Recorded::Source{.id = of(id), .texel = look.samples > 1 ? rhi::Texel::exact : rhi::Texel::filtered, .samples = look.samples};
        };
        return {.frame = {.id = of(numbers)}, .scene = exact(scene), .motion = exact(motion), .picture = {.id = of(picture)},
                .atmosphere = {.id = sky}, .exposure = {.id = of(exposure)}};
    }
    void record(unsigned turn, Into into) {
        auto in = inputs(constants, history - int(1 - turn));
        in.prior = {.id = of(detail - int(1 - turn))};
        const Recorded::Lent next{{.id = of(detail - int(turn))}, true}, kept{{.id = of(history - int(turn))}, true};
        const std::array colours{&kept}; // Its adapter orders the pictures.
        recorder.borrow(colours);
        pass.record(gpu, recorder, view, turn, into, in, look.temporal ? &next : nullptr,
                    {.id = into == Into::history ? 0 : of(shown), .format = format(into), .second = kept.source.id, .beside = rhi::Format::rgba16f}, full);
        recorder.give(colours);
    }
    void foreground(unsigned turn, Into into) {
        pass.foreground(gpu, recorder, view, turn, into, inputs(thin, history - int(turn)), {.id = of(shown), .format = format(into)}, full);
    }
    [[nodiscard]] static rhi::Format format(Into into) {
        return into == Into::display ? rhi::Format::display : into == Into::linear ? rhi::Format::rgba16f : rhi::Format::none;
    }
    void end() {
        recorder.done();
        gpu.next();
    }
};

// Each program by its file, as the shaders of a build are named.
void files() {
    const auto is = [](Program program, Look look, Into into, std::string_view wanted) {
        require(rs::file(program, look, into) == wanted, "A camera resolves with another program");
    };
    using enum Program;
    is(resolve, {}, Into::display, "resolve-ps");
    is(resolve, {.temporal = true}, Into::display, "temporal-resolve-ps");
    is(resolve, {.light = "physical-", .samples = 4}, Into::display, "physical-resolve4-ps");
    is(resolve, {.light = "physical-", .samples = 4, .temporal = true}, Into::linear, "physical-temporal-linear-resolve4-ps");
    is(resolve, {.light = "atmosphere-", .atmosphere = true}, Into::linear, "atmosphere-linear-resolve-ps");
    is(resolve, {.light = "physical-", .temporal = true}, Into::history, "physical-temporal-linear-resolve-ps");
    // Without finer detail an open sky needs its own program only where the resolve makes steps of 8 bits.
    is(resolve, {.light = "physical-", .openSky = true}, Into::display, "open-sky-resolve-ps");
    is(resolve, {.light = "physical-", .openSky = true}, Into::linear, "physical-linear-resolve-ps");
    is(resolve, {.light = "physical-", .openSky = true, .temporal = true}, Into::linear, "open-sky-temporal-linear-resolve-ps");
    is(resolve, {.light = "physical-", .samples = 4, .openSky = true, .temporal = true}, Into::display, "open-sky-temporal-resolve4-ps");
    is(foreground, {.light = "physical-", .openSky = true, .temporal = true}, Into::display, "thin-1");
    is(foreground, {.light = "atmosphere-", .samples = 4, .temporal = true}, Into::linear, "thin-linear-4");
}

void reads() {
    for (const unsigned samples : {1u, 4u})
        for (const bool atmosphere : {false, true})
            for (const bool temporal : {false, true}) {
                const Look look{.light = atmosphere ? "atmosphere-" : "physical-", .samples = samples, .atmosphere = atmosphere, .temporal = temporal};
                Recorded gpu;
                Pass pass;
                require(!pass.ready(), "A resolve is ready before it has programs");
                pass.create(gpu, 2, look, true, temporal, !atmosphere);
                require(pass.ready(), "A resolve is not ready with its programs");
                for (const auto into : {Into::display, Into::linear, Into::history}) {
                    if (into == Into::history && atmosphere)
                        continue; // The sky is not in the history.
                    for (const unsigned turn : {0u, 1u}) {
                        Frame frame{gpu, pass, look, 1};
                        const bool over = temporal && into != Into::history;
                        frame.record(turn, into);
                        if (over)
                            frame.foreground(turn, into);
                        const auto& work = frame.recorder.work;
                        std::vector<int> wanted{constants, scene, motion, history - int(1 - turn)}, writes;
                        if (atmosphere)
                            wanted.push_back(sky + 20);
                        if (temporal)
                            wanted.push_back(detail - int(1 - turn)), writes.push_back(detail - int(turn));
                        if (into != Into::display)
                            wanted.push_back(exposure);
                        writes.push_back(into == Into::history ? 20 : shown), writes.push_back(history - int(turn));
                        const auto same = [&](std::span<const int> found, std::span<const int> names) {
                            return std::ranges::equal(found, names, {}, {}, [&](int name) { return frame.of(name); });
                        };
                        require(work.size() == 1u + over && work[0].kernel == rs::file(Program::resolve, look, into) &&
                                    same(work[0].reads, wanted) && same(work[0].writes, writes),
                                "A resolve reads or writes something else");
                        // The foreground reads what the resolve wrote just now, with constants of its own.
                        require(!over || (work[1].kernel == rs::file(Program::foreground, look, into) &&
                                          same(work[1].reads, std::array{int(thin), int(scene), int(motion), history - int(turn)}) &&
                                          same(work[1].writes, std::array{int(shown)})),
                                "A foreground tests another picture");
                        for (const auto& done : work)
                            require(!done.area.left && !done.area.top && done.area.width == full.width && done.area.height == full.height && !done.cleared, "A resolve leaves out a part of the view");
                        frame.end();
                    }
                }
            }
}

void bindings() {
    const Look look{.light = "physical-", .temporal = true};
    Recorded gpu;
    Pass pass;
    pass.create(gpu, 2, look, false, true);
    unsigned turn = 0;
    const auto draw = [&](unsigned slot, unsigned frames) {
        for (unsigned n = 0; n < frames; ++n, turn ^= 1) {
            Frame frame{gpu, pass, look, slot};
            frame.record(turn, Into::display);
            frame.foreground(turn, Into::display);
            frame.end();
        }
    };
    // Every frame in flight binds each history once. After that nothing changes.
    constexpr unsigned round = 2 * Recorded::flights;
    draw(0, round);
    const auto steady = gpu.fills;
    draw(0, 2 * round);
    require(gpu.fills == steady && !gpu.waits, "A steady view binds again or waits");
    draw(1, round);
    require(gpu.fills == 2 * steady, "Another view binds as much");
    // One view gets other images. The other one keeps its tables.
    pass.release(0);
    draw(1, round);
    require(gpu.fills == 2 * steady, "A view lost what it bound");
    draw(0, round);
    require(gpu.fills == 3 * steady && !gpu.waits, "A view with other images binds them again without a wait");

    // The settings of a view can turn its output pass on and off in any frame. Every pair of a frame in flight, a history and
    // a kind of picture comes up here, each after the others.
    Recorded other;
    Pass both;
    both.create(other, 1, look, true, true, true);
    for (unsigned n = 0; n < 4 * 3 * round; ++n) {
        const auto into = std::array{Into::display, Into::linear, Into::display, Into::history}[n / round % 4];
        Frame frame{other, both, look};
        frame.record(n / 2 % 2, into);
        if (into != Into::history)
            frame.foreground(n / 2 % 2, into);
        frame.end();
    }
    require(!other.waits, "A view waits for another kind of picture");
}

void refusals() {
    const Look look{.light = "physical-", .temporal = true};
    Recorded gpu;
    Pass pass;
    pass.create(gpu, 1, look, false, false);
    Frame frame{gpu, pass, look};
    const auto refuse = [&](std::string_view reason, unsigned slot, unsigned turn, Into into, const Recorded::Lent* next, rhi::Extent size) {
        Recorded::Recorder bare(gpu);
        reject<std::invalid_argument>(reason, [&] {
            pass.record(gpu, bare, slot, turn, into, frame.inputs(constants, history), next, {.id = shown, .format = Frame::format(into)}, size);
        });
        require(bare.work.empty(), "A refused resolve recorded a draw");
    };
    const Recorded::Lent next{{.id = detail}, true};
    constexpr auto missing = "This resolve was not created", place = "A resolve needs a place for its detail exactly when it keeps some";
    refuse(place, 0, 0, Into::display, nullptr, full);
    refuse(missing, 1, 0, Into::display, &next, full);
    refuse(missing, 0, 2, Into::display, &next, full);
    refuse(missing, 0, 0, Into::linear, &next, full); // Without an output pass.
    refuse(missing, 0, 0, Into::history, &next, full);
    refuse(missing, 0, 0, Into::display, &next, {0, 40});
    Recorded::Recorder thinner(gpu);
    reject<std::invalid_argument>(missing, [&] {
        pass.foreground(gpu, thinner, 0, 0, Into::display, frame.inputs(thin, history), {.id = shown, .format = rhi::Format::display}, full);
    });

    // The stand-in sees a foreground that reads the picture that it covers.
    Pass both;
    both.create(gpu, 1, look, false, true);
    reject<std::logic_error>("A draw reads its own target", [&] {
        both.foreground(gpu, frame.recorder, 0, 0, Into::display, frame.inputs(thin, shown), {.id = shown, .format = rhi::Format::display}, full);
    });
}
} // namespace

int main() try {
    files();
    reads();
    bindings();
    refusals();
    std::cout << "Resolve programs, inputs, bindings and refusals passed\n";
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
