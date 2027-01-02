// SPDX-License-Identifier: MIT
#include "../../passes/fsr31.hpp"
#include "recorded.hpp"

#include <cstdio>
#include <cstring>
#include <string_view>

// The programs of FSR 3.1 from an accepted size to the result, without a graphics card. reconstruction-tests.cpp has their plan.
namespace {
using namespace raysynapse::gpu;
using namespace raysynapse::gpu::passes::reconstruction;
using namespace std::string_view_literals;
using test::Recorded;
using Tier = UpscaleFormatTier;
using Work = Recorded::Recorder::Work;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
template<class Error>
void refuses(auto call, const char* message) {
    try {
        call();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error(message);
}

constexpr Extent half{640, 360}, full{1280, 720};

// A pipeline with one view. What it lends has numbers below zero.
struct Upscaler {
    Recorded gpu;
    Programs<Recorded> programs;
    View<Recorded> view;
    std::optional<Recorded::Recorder> recorder;
    Recorded::Lent color{{-1}}, depth{{.id = -2, .texel = rhi::Texel::exact}}, motion{{-3}}, masks{{-4}},
        result{{.id = -5, .stored = rhi::Format::rgba16f}, true};
    const Recorded::Lent* exposure = nullptr;

    explicit Upscaler(Tier tier = Tier::narrow) {
        gpu.world->narrow = tier == Tier::narrow;
        programs.create(gpu, tier);
        compiled(rhi::Compiled::ready);
    }
    void compiled(rhi::Compiled state) {
        for (auto& [file, now] : gpu.world->later)
            now = state;
    }
    void size(Extent render = half, Extent output = full) {
        require(view.prepare(gpu, programs, render, output) == rhi::Fit::yes, "There is room");
        view.accept(gpu);
    }
    static fsr::Constants camera() { return {.deviceToViewDepth{0, 1, 1, 1}, .tanHalfFov = 1, .deltaTime = 1.f / 60}; }
    void frame(bool sent = true) {
        recorder.emplace(gpu);
        const auto ticket = view.record(gpu, *recorder, programs, {color, depth, motion, masks, result, full, exposure}, camera());
        recorder->done();
        require(ticket && view.pending() == ticket, "A frame has a ticket");
        require(sent ? view.submitted(ticket) : view.discarded(ticket), "The ticket of this frame");
        require(!view.submitted(ticket) && !view.discarded(ticket), "A ticket counts once");
        sent ? gpu.next() : gpu.abandon();
    }
    [[nodiscard]] unsigned count(std::string_view kernel) const { return unsigned(std::ranges::count(recorder->work, kernel, &Work::kernel)); }
    [[nodiscard]] const Work& at(std::string_view stem) const {
        for (const auto& each : recorder->work)
            if (each.kernel.starts_with(stem))
                return each;
        throw std::runtime_error("Missing " + std::string(stem));
    }
    [[nodiscard]] std::string story() const {
        std::string all;
        for (std::string_view last; const auto& each : recorder->work)
            if (each.kernel != std::exchange(last, each.kernel))
                all += (all.empty() ? "" : " ") + each.kernel;
        return all;
    }
};
std::string programs(std::string_view tier, bool global = true) {
    std::string all;
    for (const auto& info : fsr::passes)
        if (global || info.pass != Pass::lumaGlobal)
            all += (all.empty() ? "" : " ") + std::string(info.shaderStem) + "-" + std::string(tier);
    return all;
}

void frames(Tier tier, std::string_view name) {
    Upscaler up(tier);
    auto& gpu = up.gpu;
    require(!up.view && gpu.alive() == 0 && !gpu.places && gpu.kernels == 9, "A view that nobody upscales takes memory or tables");
    up.size();
    require(up.view && up.view.render() == half && up.view.output() == full && gpu.requests == 1 && !gpu.waits, "The cost of a size");
    // A level of the shading counts once in a table, and only Direct3D 12 has places for them.
    require(gpu.places == 288, "The descriptors of a view");
    std::uint64_t bytes = 0;
    const auto all = wanted(tier, half, full);
    for (const auto& image : all.images)
        bytes += Recorded::bytesOf(image);
    for (const auto& buffer : all.buffers)
        bytes += buffer.bytes;
    // The kilobyte of small things has the frame's state and the exposure of one.
    require(bytes - 20 == upscaling::memory(half, full, tier, false).internalBytes - 1024, "The memory of a size");

    up.frame();
    require(up.story() == "zero strokes zero load " + programs(name), "The order of a first frame");
    require(up.count("zero") == all.images.size(), "A first frame starts with zeros everywhere");
    std::vector<std::string> stems;
    for (const auto& info : fsr::passes)
        stems.emplace_back(info.shaderStem);
    require(up.recorder->labels == stems, "The names in a profile");
    const auto one = up.at("strokes");
    float exposure = 0;
    std::memcpy(&exposure, one.constants.data(), sizeof exposure);
    require(exposure == 1 && up.at("fsr31-accumulate").reads[1] == one.writes[0], "Without an exposure the picture has its own");
    const auto& start = up.at("load").pieces[0];
    const auto constants = up.at("fsr31-clear").block<fsr::Constants>();
    require(start.from == up.at("fsr31-clear").reads[0] && start.size == 16 && constants.startInfo == fsr::resetFrameInfo, "What a first frame knows");
    require(constants.reset == 1 && up.at("fsr31-luma-tile").block<fsr::ReductionConstants>().mipCount == 9, "Constants");
    require(up.at("fsr31-accumulate").groups.x == 160 && up.at("fsr31-accumulate").groups.y == 90 && up.at("fsr31-prepare-inputs").groups.x == 80, "Groups");

    // The next frame reads what this one kept, and the frame after it the other half again.
    const auto kept = up.at("fsr31-accumulate").writes[0], result = up.at("fsr31-accumulate").writes[1];
    const auto trust = up.at("fsr31-prepare-reactivity").writes[1];
    require(result == -5, "The picture goes into what the renderer lends");
    up.frame();
    const auto second = up.at("fsr31-accumulate").block<fsr::Constants>();
    require(up.story() == programs(name) && !second.reset && second.startInfo == std::array<float, 4>{}, "A second frame begins where the first one ended");
    require(std::ranges::contains(up.at("fsr31-accumulate").reads, kept) && up.at("fsr31-accumulate").writes[0] != kept &&
                std::ranges::contains(up.at("fsr31-prepare-reactivity").reads, trust), "The histories take turns");
    for (unsigned i = 0; i < 6; ++i)
        up.frame();
    const auto fills = gpu.fills, made = gpu.world->made;
    for (unsigned i = 0; i < 6; ++i)
        up.frame();
    require(gpu.fills == fills && gpu.world->made == made && gpu.requests == 1 && !gpu.waits, "A steady picture binds, makes or waits again");
}

// A list that never ran leaves nothing behind. On a cut only what must not go on starts again.
void turns() {
    Upscaler up;
    up.size();
    up.frame(false);
    up.frame();
    require(up.count("zero") == detail::imageCount + 1 && up.count("strokes") == 1, "The zeros of an abandoned list are missing");
    up.frame();
    const auto before = up.at("fsr31-accumulate").writes[0];
    up.frame(false);
    const auto lost = up.at("fsr31-accumulate").writes[0];
    up.frame();
    require(lost != before && up.at("fsr31-accumulate").writes[0] == lost && std::ranges::contains(up.at("fsr31-accumulate").reads, before),
            "An abandoned frame changes the turn");

    up.view.reset();
    const auto trust = up.at("fsr31-prepare-reactivity").writes[1], summary = up.at("fsr31-luma-tile").writes[1];
    up.frame();
    require(up.story() == "open load " + programs("narrow") && up.count("open") == 2 && up.recorder->labels.front() == "FSR reset", "The order of a cut");
    const auto opened = [&](int id) { return std::ranges::contains(up.recorder->work, std::vector{id}, &Work::writes); };
    require(opened(trust) && opened(summary), "A cut keeps what it should forget");
    require(up.at("load").pieces[0].from > 0, "The first state overtakes a list that may never run");
    up.frame();
    require(up.story() == programs("narrow"), "A cut lasts for one frame");

    const Recorded::Lent own{{.id = -6, .texel = rhi::Texel::exact}};
    up.exposure = &own;
    up.frame();
    require(up.at("fsr31-accumulate").reads[1] == -6, "An exposure of the renderer");
}

void sizes() {
    Upscaler up;
    auto& gpu = up.gpu;
    up.size();
    up.frame();
    const auto kept = up.at("fsr31-accumulate").writes[0];
    refuses<std::invalid_argument>([&] { (void)up.view.prepare(gpu, up.programs, {63, 360}, full); }, "Too small a size");
    // The old size draws until its adapter accepts the new one, however long that takes.
    gpu.world->slow = true;
    require(up.view.prepare(gpu, up.programs, {95, 65}, {143, 97}) == rhi::Fit::later, "A browser answers later");
    refuses<std::logic_error>([&] { up.view.accept(gpu); }, "A size without its memory");
    up.frame();
    require(up.at("fsr31-accumulate").groups.x == 160 && std::ranges::contains(up.at("fsr31-accumulate").reads, kept), "The old size goes on");
    require(up.view.prepare(gpu, up.programs, {95, 65}, {143, 97}) == rhi::Fit::yes && gpu.requests == 2, "It asks once");
    up.frame();
    require(up.view.render() == half, "Only accept() changes the size");
    const auto both = gpu.alive(), own = long(detail::imageCount + 1 + detail::bufferCount);
    up.view.accept(gpu);
    gpu.world->slow = false;
    up.frame();
    // Up to 127 texels need no second step for the brightness.
    require(up.story() == "zero strokes zero load " + programs("narrow", false) && up.view.output() == Extent{143, 97}, "A new size starts without a history");
    for (unsigned i = 0; i <= Recorded::flights; ++i)
        up.frame();
    require(gpu.alive() == both - own && !gpu.kept() && !gpu.waits, "The old size keeps its memory");

    // Another size in every frame, while the card still draws those before. Each frame fills tables that no other one reads.
    for (unsigned i = 0; i < 3 * Recorded::flights; ++i) {
        up.size(i % 2 ? Extent{95, 65} : half, i % 2 ? Extent{143, 97} : full);
        up.frame();
    }
    require(!gpu.waits, "A size waits for the card");
    for (unsigned i = 0; i <= Recorded::flights; ++i)
        up.size({95, 65}, {143, 97}), up.frame();
    require(gpu.alive() == both - own && !gpu.kept(), "One of many sizes keeps its memory");

    // After a refusal the old size stays in use, and the next call retries.
    const auto room = std::exchange(gpu.world->memory, gpu.bytes());
    const auto alive = gpu.alive();
    require(up.view.prepare(gpu, up.programs, half, full) == rhi::Fit::no && gpu.alive() == alive, "A no leaves something");
    up.view.accept(gpu);
    up.frame();
    require(up.story() == programs("narrow", false), "A no costs the picture its history");
    gpu.world->memory = room;
    require(up.view.prepare(gpu, up.programs, half, full) == rhi::Fit::yes, "It asks again");
    // Back to the size in use. The other one is released.
    require(up.view.prepare(gpu, up.programs, {95, 65}, {143, 97}) == rhi::Fit::yes && gpu.alive() == alive, "A size that nobody accepted stays");
    up.view.accept(gpu);
    up.frame();
    require(up.story() == programs("narrow", false), "The same size again costs the picture its history");
}

void ends() {
    Upscaler up;
    auto& gpu = up.gpu;
    up.size();
    for (unsigned i = 0; i < 4; ++i)
        up.frame();
    up.view.release(gpu);
    require(!up.view, "It is off");
    for (unsigned i = 0; i <= Recorded::flights; ++i)
        gpu.next();
    require(gpu.alive() == Recorded::flights && !gpu.kept(), "Only the constants stay");
    refuses<std::logic_error>([&] { up.frame(); }, "It records while it is off");
    const auto places = gpu.places;
    up.size();
    up.frame();
    require(gpu.places == places && up.count("zero") == detail::imageCount + 1, "It starts again with the tables that it has");

    // What the renderer lends goes away with it.
    require(test::comesBack(gpu, [&](const Recorded::Source& source) {
        up.color.source.memory = source.memory;
        up.recorder.emplace(gpu);
        (void)up.view.submitted(up.view.record(gpu, *up.recorder, up.programs, {up.color, up.depth, up.motion, up.masks, up.result, full}, Upscaler::camera()));
        up.recorder.reset();
        up.color.source.memory.reset();
    }, [&] { up.view.release(gpu); }), "The tables keep what the renderer lent");
}

void refusals() {
    // Without the narrow formats only the wide programs and images are there. One place says which.
    Recorded plain;
    Programs<Recorded> programs;
    refuses<std::invalid_argument>([&] { programs.create(plain, Tier::none); }, "Programs without a tier");
    programs.create(plain, Tier::narrow);
    View<Recorded> narrow;
    refuses<std::logic_error>([&] { (void)narrow.prepare(plain, programs, half, full); }, "Stores that this adapter does not have");
    Upscaler wide(Tier::wide);
    require(!wide.gpu.world->narrow && wide.programs.tier() == Tier::wide, "The tier of an adapter");
    for (const auto& image : wanted(Tier::wide, half, full).images)
        require(!image.stored || (image.format != rhi::Format::r8 && image.format != rhi::Format::r16f && image.format != rhi::Format::rg16f), "A wide image has a narrow format");

    // Programs come in the background, behind those of the first picture.
    wide.size();
    wide.compiled(rhi::Compiled::coming);
    require(wide.programs.state(wide.gpu) == rhi::Compiled::coming && wide.programs.fault(wide.gpu).empty(), "Programs that are on their way");
    wide.gpu.world->later["fsr31-luma-tile-wide"] = rhi::Compiled::refused;
    require(wide.programs.state(wide.gpu) == rhi::Compiled::refused && wide.programs.fault(wide.gpu) == "The driver refused fsr31-luma-tile-wide", "Which program has a fault");
    wide.compiled(rhi::Compiled::ready);
    require(wide.programs.state(wide.gpu) == rhi::Compiled::ready, "All programs are there");

    // The result cannot be something that they read, and two frames cannot be open at once.
    const auto record = [&](const Recorded::Lent& color) {
        wide.recorder.emplace(wide.gpu);
        return wide.view.record(wide.gpu, *wide.recorder, wide.programs, {color, wide.depth, wide.motion, wide.masks, wide.result, full}, Upscaler::camera());
    };
    refuses<std::invalid_argument>([&] { (void)record(wide.result); }, "The result is the picture itself");
    const auto ticket = record(wide.color);
    refuses<std::logic_error>([&] { (void)record(wide.color); }, "A second frame before the first one has gone");
    refuses<std::invalid_argument>([&] { (void)wide.view.prepare(wide.gpu, wide.programs, half, {960, 540}); }, "Another size in the middle of a frame");
    refuses<std::invalid_argument>([&] { wide.view.release(wide.gpu); }, "The end in the middle of a frame");
    require(wide.view.discarded(ticket), "The frame is over");
    wide.gpu.abandon();
    wide.frame();

    Upscaler crowded;
    crowded.gpu.full = true;
    refuses<std::length_error>([&] { crowded.size(); }, "There is no room for tables");
    require(!crowded.view && !crowded.gpu.requests, "A view without tables asks for images");
}
} // namespace

int main() try {
    frames(Tier::narrow, "narrow");
    frames(Tier::wide, "wide");
    turns();
    sizes();
    ends();
    refusals();
    std::puts("FSR 3.1: order, histories, cuts, sizes, both tiers and refusals pass");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
