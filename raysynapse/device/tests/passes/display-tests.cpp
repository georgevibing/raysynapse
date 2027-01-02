// SPDX-License-Identifier: MIT
#include "../../passes/display.hpp"
#include "../../transport.hpp"
#include "recorded.hpp"
#include <cstring>
#include <iostream>
#include <map>
#include <string_view>

namespace {
using namespace raysynapse::gpu;
namespace po = passes::output;
using test::Recorded;
using Names = std::vector<std::string>;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
template<class Work>
Names names(const Work& work) {
    Names found;
    for (const auto& step : work)
        found.push_back(step.kernel);
    return found;
}

// The exposure is that of a game unless `automatic`. An adapter resolves into the linear picture by itself.
Effects asks(bool automatic, bool pyramid = false) {
    Effects effects;
    effects.exposure.mode = automatic ? ExposureMode::automatic : ExposureMode::manual;
    effects.finish.filmic = true, effects.finish.sharpen = .5f;
    if (pyramid)
        effects.finish.bloom = .4f, effects.finish.bloomFilter = BloomFilter::pyramid;
    return effects;
}
struct Show {
    Recorded gpu;
    po::DisplayPass<Recorded> pass;
    std::optional<Recorded::Recorder> recorder;
    float pre = 0;
    std::map<unsigned, float> gains{}; // What the graphics card finds for the frame of a view, by slot.
    struct More {
        unsigned slot = 0;
        bool cut = false, high = false, sent = true;
        int history = 0;
        Recorded::Source lent{}; // With its memory.
    };

    const detail::OutputFrame* shown = nullptr; // Of the last frame.

    explicit Show(unsigned views = 2, bool pyramid = true) { pass.create(gpu, views, "output-ps", pyramid); }
    const auto& draw(const Effects& effects, rhi::Extent size, More more) {
        detail::Constants camera{};
        const po::Mapping finish(effects, more.slot, more.high, false, false);
        pre = pass.begin(gpu, more.slot, .5f, more.cut, finish.automatic);
        pass.prepare(gpu, more.slot, finish, camera, size, 4, 2,
                     more.history ? std::optional(Recorded::Source{.id = more.history, .memory = more.lent.memory}) : std::nullopt);
        shown = &pass.settings(more.slot);
        recorder.emplace(gpu);
        pass.open(*recorder, more.slot);
        if (!more.history)
            gpu.world->items.at(pass.picture(more.slot).id).write(true); // The resolve.
        gain(more.slot);
        pass.record(gpu, *recorder, more.slot, {-1, finish.hdr ? rhi::Format::rgba16f : rhi::Format::display});
        recorder->done();
        if (more.sent)
            pass.submitted(), gpu.next();
        else
            gpu.abandon();
        return recorder->work;
    }
    const auto& draw(const Effects& effects, rhi::Extent size = {640, 360}) { return draw(effects, size, More{}); }
    // The adaptation stores this for its frame. A copy then takes it.
    void gain(unsigned slot) {
        const auto states = pass.state(gpu, slot);
        auto& bytes = gpu.world->items.at(states.id).constants;
        bytes.resize(std::size_t(gpu.world->items.at(states.id).bytes));
        const std::array<float, 8> values{1, gains[slot], 3, 1, std::bit_cast<float>(shown->frame.x), 0, 0, 0};
        std::memcpy(bytes.data() + states.at, values.data(), sizeof(values));
    }
};

void recipe() {
    using enum rhi::BindingAccess;
    const auto check = [](unsigned i, po::Program program, std::string_view file, std::string_view entry,
                          std::initializer_list<unsigned> numbers, std::initializer_list<unsigned> registers) {
        const auto& step = po::displaySteps[i];
        require(step.program == program && unsigned(program) == i && step.file == file && step.entry == entry,
                "Program selection");
        require(std::ranges::equal(step.slots, numbers, {}, &rhi::Slot::number) &&
                    std::ranges::equal(step.slots, registers, {}, &rhi::Slot::place), "Shader bindings");
        require(rhi::resources(step.slots) == 1 + step.bound.size(), "A program binds what it does not name");
        require(rhi::resources(step.slots) <= rhi::resources(po::bindings::most), "A table has no room for a program");
    };
    check(0, po::Program::meter, "output-meter", "meterScene", {0, 1, 2}, {0, 0, 0});
    check(1, po::Program::adapt, "output-adapt", "adaptExposure", {0, 2, 3}, {0, 0, 1});
    check(2, po::Program::display, "output-ps", "psOutput", {0, 1, 4, 5, 6}, {0, 0, 1, 2, 0});
}

void order() {
    Show show;
    auto& gpu = show.gpu;
    require(show.pass.ready() && gpu.alive() == 2 && !gpu.fills, "A pass that nobody uses costs more than its two buffers");

    // Nothing measures the light, and nothing lies over the picture.
    require(names(show.draw(asks(false))) == Names{"zero", "zero", "output-ps"}, "The first frame starts from zeros");
    require(names(show.draw(asks(false))) == Names{"output-ps"} && show.recorder->labels == Names{"Output"},
            "A gain of the game needs the display program alone");
    const auto shown = show.recorder->work.back();
    require(shown.reads[1] == shown.reads[3] && shown.writes == std::vector{-1} && shown.area.width == 640 &&
                shown.area.height == 360, "Without bloom the picture stands in for it");

    const auto all = show.draw(asks(true, true), {70, 32});
    const auto levels = po::Bloom({70, 32}).steps().size();
    auto expected = Names{"output-meter", "output-adapt", "copy"};
    for (const auto& step : po::Bloom({70, 32}).steps())
        expected.push_back(step.up() ? "bloom-up" : "bloom-down");
    expected.push_back("output-ps");
    require(names(all) == expected && show.recorder->labels == Names{"Exposure", "Bloom pyramid", "Output"},
            "Another order of exposure, bloom and display");
    require(all[0].groups.x == 3 && all[0].groups.y == 1 && all[1].groups.x == 1, "Group count");
    const auto picture = all[0].reads[1], states = all[1].writes[1];
    require(all[0].writes[0] == all[1].writes[0] && all[2].reads[0] == states && all[3].reads[0] == picture,
            "The adaptation takes another histogram, or bloom another picture");
    const auto& last = all.back();
    require(last.reads == std::vector{last.reads[0], picture, states, all[2 + levels].writes[0]} && last.reads[0] == all[0].reads[0],
            "The display reads other results");
}

// A frame that is not sent leaves no zeros behind, publishes nothing and gives its copy back.
void abandoned() {
    Show show;
    const auto effects = asks(true);
    require(names(show.draw(effects, {64, 64}, {.sent = false})).front() == "zero", "No zeros");
    const auto number = show.shown->frame.x;
    require(names(show.draw(effects, {64, 64})).front() == "zero" && show.shown->frame.x == number,
            "A frame that nobody saw counted");
    require(names(show.draw(effects, {64, 64})).front() == "output-meter" && show.shown->frame.x == number + 1, "Zeros twice");
}

void readings() {
    Show show(3, false);
    auto& gpu = show.gpu;
    const auto effects = asks(true);
    constexpr auto lag = detail::OutputTrack::latency;
    std::vector<float> stored;
    for (unsigned n = 1; n <= 12; ++n) {
        for (unsigned slot : {0u, 2u}) {
            show.gains[slot] = float(n + 100 * slot);
            show.draw(effects, {64, 64}, {.slot = slot, .cut = n == 1});
            require(show.pre == (n <= lag ? .5f : float(n - lag + 100 * slot)), "A frame takes the reading of another one");
            require(show.shown->frame.x == n && show.shown->view.x == slot && show.shown->exposure.x == show.pre, "Frame constants");
        }
    }
    require(show.pass.latest(gpu, 0)->gain == 12 && show.pass.latest(gpu, 2)->gain == 212 && !show.pass.latest(gpu, 1),
            "The report has the newest reading of its view");
    require(names(show.recorder->work) == Names{"output-meter", "output-adapt", "copy", "output-ps"}, "No reading on its way");

    // The first frame that measures makes a reading for each frame in flight. So none follows when a graphics card that was done
    // at once falls behind.
    Show steady(1, false);
    auto& world = *steady.gpu.world;
    steady.draw(effects, {64, 64});
    const auto made = steady.gpu.alive();
    for (unsigned n = 0; n < 12; ++n) {
        std::map<int, long> late;
        for (auto& [id, item] : world.items)
            if (n > 3 && item.back == Recorded::Item::sent && world.busy(item.used))
                late.emplace(id, std::exchange(item.used, world.frame));
        const auto& work = steady.draw(effects, {64, 64});
        require(std::ranges::contains(names(work), "copy") && late.size() == (n > 3 ? std::min(n - 3, Recorded::flights - 1) : 0), "A frame went without a reading");
        for (const auto& [id, used] : late)
            world.items.at(id).used = used;
    }
    require(steady.gpu.alive() == made, "A steady view makes another reading");

    // The view goes on after its window was made again. Without the graphics card the gain stays what it was.
    po::DisplayPass<Recorded> next;
    next.create(gpu, 3, "output-ps", false);
    next.follow(gpu, show.pass);
    require(next.latest(gpu, 0)->gain == 12 && !next.latest(gpu, 2), "Only the window goes on");
    require(next.begin(gpu, 0, .5f, false, true) == 10, "A window lost its exposure");

    // A GPU that returns no readback. The view keeps drawing and requests no more memory.
    long alive = 0;
    for (unsigned n = 0; n < 12; ++n) {
        for (auto& [id, item] : gpu.world->items)
            if (item.alive && item.back == Recorded::Item::sent)
                item.used = gpu.world->frame;
        const auto& work = show.draw(effects, {64, 64});
        require(std::ranges::contains(names(work), "copy") == (n < 8), "Too many readings on their way");
        if (n == 8)
            alive = gpu.alive();
    }
    require(gpu.alive() == alive, "A silent graphics card costs more and more memory");
}

void views() {
    Show show;
    auto& gpu = show.gpu;
    const auto effects = asks(true, true);
    for (unsigned n = 0; n < 6; ++n)
        show.draw(effects, {320, 200}, {.slot = n % 2});
    const auto alive = gpu.alive();
    int fills = 0;
    for (unsigned n = 0; n < 18; ++n) {
        if (n == 12)
            fills = gpu.fills;
        show.draw(effects, {320, 200}, {.slot = n % 2});
    }
    require(gpu.fills == fills && !gpu.waits && gpu.alive() == alive, "A steady view makes or binds something again");
    show.draw(effects, {200, 320});
    require(gpu.waits && gpu.alive() <= alive, "Another size kept the old picture, or did not wait");
    gpu.idle();
    show.pass.forget(gpu, 0), show.pass.forget(gpu, 1);
    require(gpu.alive() == 2 && !show.pass.latest(gpu, 0), "A view that is gone kept something");
    show.draw(effects, {.width = 64, .height = 64});
    require(show.shown->frame.x == 1, "Another view goes on with the numbers of the last one");

    // A picture that a history holds already. Two of them take turns.
    Show lent(1, false);
    const auto sharp = asks(false);
    for (unsigned n = 0; n < 12; ++n) {
        const auto& work = lent.draw(sharp, {64, 64}, {.history = -2 - int(n % 2)});
        require(work.back().reads[1] == -2 - int(n % 2) && lent.shown->frame.w == 1 && !lent.shown->frame.x, "Lent history");
    }
    require(lent.gpu.alive() == 2 + 3, "A lent picture needs constants alone");
    // A window that shows its history gets another size, or its upscaler takes over. The meter and the bloom run no more.
    Show own(1);
    const auto seen = [&](const Recorded::Source& from) { (void)own.draw(asks(true, true), {64, 64}, {.history = -2, .lent = from}); };
    require(!test::comesBack(own.gpu, seen, [] {}), "The test does not see who holds on to a picture");
    require(test::comesBack(own.gpu, seen, [&] { own.pass.unbind(0); }) && !own.gpu.waits, "The display keeps a history that is gone");
    require(own.draw(asks(true, true), {64, 64}, {.history = -3}).back().reads[1] == -3, "The display shows a history that is gone");
}

void encodings() {
    Show show;
    const auto effects = asks(false);
    show.pass.enableHdr(show.gpu);
    const auto made = show.gpu.kernels;
    show.pass.enableHdr(show.gpu);
    require(show.gpu.kernels == made, "The HDR program was made twice");
    show.draw(effects, {64, 64}, {.high = true}); // The stand-in compares the formats.
    require(show.shown->display == glm::vec4(1, 4, 2, 1), "The window lost its display");
    show.draw(effects, {64, 64}, {.slot = 1, .high = true});
    require(show.shown->display.x == 0, "A render target has no HDR");
}

// Whatever a frame does not get, the next one asks for again and draws.
void memory() {
    const auto effects = asks(true, true);
    for (int which = 1;; ++which) {
        Show show(1);
        const auto wanted = names(show.draw(effects));
        Show again(1);
        again.gpu.refuseOther = which;
        try {
            again.draw(effects);
            require(which > 2, "The first frame of a view asks for nothing");
            break;
        } catch (const std::runtime_error& error) {
            require(error.what() == std::string_view("Allocation failed"), error.what());
        }
        again.gpu.abandon();
        require(names(again.draw(effects)) == wanted, "A view stays away after one refusal");
    }
    Show show(1);
    show.gpu.refuseOther = 1;
    try {
        show.pass.enableHdr(show.gpu);
        require(false, "HDR needs no program");
    } catch (const std::runtime_error& error) {
        require(error.what() == std::string_view("Allocation failed"), error.what());
    }
    const auto made = show.gpu.kernels;
    show.pass.enableHdr(show.gpu);
    require(show.gpu.kernels == made + 1, "A refused HDR program does not come again");
    show.draw(effects, {64, 64}, {.high = true});
}

void refusals() {
    const auto refused = [](const char* what, auto&& call) {
        try {
            call();
        } catch (const std::logic_error& error) {
            return require(error.what() == std::string_view(what), "Another refusal");
        }
        throw std::runtime_error("Accepted a frame that lacks a part");
    };
    Show plain(1, false);
    refused("The bloom pyramid was not created", [&] { plain.draw(asks(false, true)); });
    const auto effects = asks(true);
    const po::Mapping finish(effects, 0, false, false, false);
    detail::Constants camera{};
    plain.pass.begin(plain.gpu, 0, 1, true, true);
    plain.pass.prepare(plain.gpu, 0, finish, camera, {64, 64}, 1, 1);
    Recorded::Recorder recorder(plain.gpu);
    refused("The display was not opened for this view", [&] { plain.pass.record(plain.gpu, recorder, 0, {-1, rhi::Format::display}); });
    require(recorder.work.empty(), "A refused frame recorded a part");
    po::DisplayPass<Recorded> small;
    Recorded gpu;
    small.create(gpu, 1, "output-ps", false, false);
    require(!small.canMeter() && gpu.kernels == 1, "A small device compiles what it cannot run");
}

} // namespace

int main() try {
    recipe();
    order();
    abandoned();
    readings();
    views();
    encodings();
    memory();
    refusals();
    std::cout << "Exposure and display checks passed\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
