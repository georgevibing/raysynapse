// SPDX-License-Identifier: MIT
#include "../../passes/host-resolve.hpp"
#include "../../transport.hpp"
#include "recorded.hpp"
#include <cstring>
#include <iostream>

namespace {
using namespace raysynapse::gpu;
namespace rs = passes::resolve;
namespace render = raysynapse::render;
using test::Recorded;
using Pass = rs::HostResolve<Recorded>;
using Field = Pass::Field;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
template<class Test>
void reject(std::string_view reason, Test test) {
    try {
        test();
    } catch (const std::invalid_argument& issue) {
        if (issue.what() == reason)
            return;
        throw;
    }
    throw std::runtime_error("Accepted: " + std::string(reason));
}

constexpr rhi::Extent full{70, 40};
enum : int { scene = -1, motion = -2, history = -3, shown = -5 }; // Of the camera. It has two histories.

// What a host hands over, and can free after that.
struct Pictures {
    std::vector<std::uint8_t> flat = std::vector<std::uint8_t>(4 * 2 * 4, 7);
    std::vector<std::uint16_t> half = std::vector<std::uint16_t>(3 * 1 * 4, 9);
    std::array<render::Texture, 2> layers;
    std::array<ResolveTexture, 3> textures;
    Pictures() {
        for (auto& layer : layers) {
            layer.width = layer.height = 2, layer.levels = 2, layer.format = render::Format::srgb8;
            layer.bytes.assign((4 + 1) * 4, std::uint8_t(1 + (&layer - layers.data())));
        }
        textures = {{{.width = 4, .height = 2, .rgba8 = flat}, {.layers = layers}, {.width = 3, .height = 1, .rgba16f = half}}};
    }
};
constexpr std::array everySampler{ResolveSampler::nearestClamp, ResolveSampler::linearClamp, ResolveSampler::linearRepeat,
                                  ResolveSampler::anisotropicRepeat};

struct Host {
    Recorded gpu;
    unsigned samples;
    std::unique_ptr<Field> field;
    Pass pass;
    unsigned turn = 0, drawn = 0;

    explicit Host(const ResolveProgram& program, unsigned samples = 1) : samples(samples), pass(gpu, &program, samples) {}
    explicit Host(FieldProgram program, unsigned samples = 1)
        : samples(samples), field(std::make_unique<Field>(gpu, program)), pass(gpu, nullptr, samples) {}

    // One frame: the steps of the field, if there is one, and the picture. Returns the draw.
    Recorded::Recorder::Work play(const FieldFrame& steps = {}) {
        Recorded::Recorder recorder(gpu);
        if (field)
            field->prepare(gpu, steps), field->record(gpu, recorder);
        const auto before = recorder.work.size();
        const auto lent = [&](int id) {
            return Recorded::Source{.id = id, .texel = samples > 1 ? rhi::Texel::exact : rhi::Texel::filtered, .samples = samples};
        };
        const Recorded::Lent kept{{.id = history - int(turn)}, true};
        const std::array colours{&kept}; // Its adapter orders them.
        detail::Constants frame{};
        frame.reserved[3].w = float(++drawn);
        recorder.borrow(colours);
        pass.record(gpu, recorder, turn, frame, {lent(scene), lent(motion), {.id = history - int(1 - turn)}}, field.get(),
                    {.id = shown, .format = rhi::Format::display, .second = kept.source.id, .beside = rhi::Format::rgba16f}, full);
        recorder.give(colours);
        recorder.done();
        require(recorder.work.size() == before + 1 && recorder.labels.back() == "Temporal resolve", "One draw in a scope of its own");
        auto draw = recorder.work.back();
        const auto seen = draw.block<detail::Constants>();
        require(!std::memcmp(&seen, &frame, sizeof(frame)), "The program reads the constants of this frame");
        require(draw.writes == std::vector<int>{shown, history - int(turn)}, "The picture and the history of the next frame");
        require(draw.area.width == full.width && draw.area.height == full.height && !draw.cleared, "The whole window");
        if (field)
            field->submitted();
        gpu.next();
        turn ^= 1;
        return draw;
    }
};

// The numbers and places that shaders/custom-resolve.slang and field-resolve.slang give them.
void layout() {
    Pictures pictures;
    const ResolveProgram program{pictures.textures, everySampler};
    const auto camera = rs::slots(rs::steps[unsigned(rs::Program::resolve)], {.samples = 4}, rs::Into::display);
    const auto held = rs::slots(&program, 4);
    require(camera.size() == 5 && held.size() == 5 + 3 + 4 && std::ranges::equal(camera, std::span(held).first(5)),
            "A program of a host begins with what the stock one reads");
    for (unsigned i = 0; i < 3; ++i) {
        const auto& slot = held[5 + i];
        require(slot.number == 5 + i && slot.place == 3 + i && slot.access == rhi::BindingAccess::sample &&
                    slot.shape == (i == 1 ? rhi::Shape::layers : rhi::Shape::flat),
                "The pictures follow the images of the camera in the order of the host");
    }
    constexpr std::array filters{rhi::Filter::nearest, rhi::Filter::linear, rhi::Filter::linear, rhi::Filter::anisotropic};
    for (unsigned i = 0; i < 4; ++i) {
        const auto& slot = held[8 + i];
        require(slot.number == 20 + i && slot.place == 1 + i && slot.access == rhi::BindingAccess::sampler && slot.filter == filters[i] &&
                    slot.repeats == (i > 1),
                "The samplers of the host");
    }
    const auto records = rs::slots(nullptr, 1);
    require(records.size() == 7 && records[5].number == 5 && records[5].place == 3 && records[6].number == 6 && records[6].place == 4 &&
                records[5].access == rhi::BindingAccess::storageRead && records[6].access == rhi::BindingAccess::storageRead,
            "The inputs and the state of a field");
}

void pictures() {
    for (const unsigned samples : {1u, 4u}) {
        auto given = std::make_unique<Pictures>();
        const ResolveProgram program{given->textures, everySampler};
        Host host(program, samples);
        given.reset();
        const auto draw = host.play();
        require(draw.kernel == (samples > 1 ? "custom-resolve4-ps" : "custom-resolve-ps") && draw.reads.size() == 7 &&
                    std::ranges::equal(std::span(draw.reads).subspan(1, 3), std::array{int(scene), int(motion), history - 1}),
                "The camera of this frame, the history of the last one and three pictures");
        const auto held = [&](unsigned i) -> auto& { return host.gpu.world->items.at(draw.reads[4 + i]); };
        const auto filled = [](std::span<const std::byte> bytes, std::size_t count, std::uint8_t value) {
            return bytes.size() == count && std::ranges::all_of(bytes, [&](std::byte one) { return one == std::byte(value); });
        };
        require(held(0).format == rhi::Format::rgba8 && held(0).shape == rhi::Shape::flat && filled(held(0).constants, 32, 7), "A picture of 8 bits");
        const std::span both(held(1).constants);
        require(held(1).format == rhi::Format::srgb8 && held(1).shape == rhi::Shape::layers && held(1).depth == 2 && held(1).parts.size() == 2 &&
                    both.size() == 40 && filled(both.first(20), 20, 1) && filled(both.last(20), 20, 2),
                "Layers with all their levels");
        const std::array<std::uint16_t, 12> half{9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};
        require(held(2).format == rhi::Format::rgba16f && std::ranges::equal(held(2).constants, std::as_bytes(std::span(half))), "A picture of 16-bit floats");
    }
    // One layer is a flat picture with its levels.
    Pictures given;
    given.layers[0].format = render::Format::rgba16f, given.layers[0].bytes.assign((4 + 1) * 8, 3);
    const std::array single{ResolveTexture{.layers = std::span(given.layers).first(1)}};
    Host host(ResolveProgram{single, {}});
    const auto& item = host.gpu.world->items.at(host.play().reads.at(4));
    require(item.shape == rhi::Shape::flat && item.format == rhi::Format::rgba16f && item.parts.size() == 2, "Levels of 16-bit floats");
    // A program can do without pictures.
    require(Host(ResolveProgram{}).play().reads.size() == 4, "A program without pictures");
}

// Any number of steps leaves the result in either state, whatever history the frame writes.
void fields() {
    for (const bool graph : {false, true}) {
        Host host(FieldProgram{1, 64, graph}, graph ? 4 : 1);
        const std::array values{glm::vec4(1)};
        const FieldRange whole[]{{0, 64, FieldAccess::write}};
        const FieldNode nodes[]{{0, 64, whole}};
        std::array<bool, 4> met{};
        int steady = 0;
        constexpr unsigned round = 6 * 7; // Every frame in flight and history with each place in the pattern of steps.
        for (unsigned i = 0; i < 2 * round; ++i) {
            if (i == round)
                steady = host.gpu.fills;
            FieldFrame frame{values, graph ? 1u : i % 7 % 3};
            if (graph)
                frame.passes = nodes;
            const auto history = host.turn;
            const auto draw = host.play(frame);
            const auto state = host.field->result();
            const auto sources = host.field->shown(host.gpu, state);
            require(draw.kernel == (graph ? "field-resolve4-ps" : "field-resolve-ps") && draw.reads.size() == 6 && draw.reads[4] == sources[0].id &&
                        draw.reads[5] == sources[1].id,
                    "The inputs and the state of this frame");
            met[2 * history + state] = true;
        }
        require(std::ranges::count(met, true) == (graph ? 2 : 4), "Each history with each state");
        require(host.gpu.fills == steady && !host.gpu.waits, "A field binds again or waits for frames that still show it");
    }
}

void bindings() {
    Pictures given;
    Host host(ResolveProgram{given.textures, everySampler});
    const auto play = [&](unsigned frames) {
        for (unsigned i = 0; i < frames; ++i)
            host.play();
    };
    constexpr unsigned round = 2 * Recorded::flights;
    require(!host.gpu.fills, "A program that draws nothing binds nothing");
    play(round);
    const auto steady = host.gpu.fills;
    require(steady == int(round), "Every frame in flight binds each history once");
    play(2 * round);
    require(host.gpu.fills == steady, "A steady window binds again");
    // The window gets other images while the last frames still read the old ones.
    host.pass.release(0);
    play(round);
    require(host.gpu.fills == 2 * steady && !host.gpu.waits, "Other images are bound again without a wait");
    host.pass.release(1); // A render target, which this never draws.
    play(round);
    require(host.gpu.fills == 2 * steady, "A render target took the tables of the window");
}

void refusals() {
    Pictures given;
    const ResolveProgram program{given.textures, everySampler};
    Recorded gpu;
    constexpr auto limits = "Custom resolve exceeds the image or sampler limits of this device";
    reject(limits, [&] { Pass(gpu, &program, 1, {5, 5}); });
    reject(limits, [&] { Pass(gpu, &program, 1, {6, 4}); });
    require(gpu.world->items.empty(), "A refused program took memory");
    Pass pass(gpu, &program, 1, {6, 5});
    const auto refuse = [&](unsigned turn, rhi::Extent size) {
        Recorded::Recorder recorder(gpu);
        reject("This resolve was not created", [&] {
            pass.record(gpu, recorder, turn, detail::Constants{}, {{.id = scene}, {.id = motion}, {.id = history}}, nullptr,
                        {.id = shown, .format = rhi::Format::display}, size);
        });
        require(recorder.work.empty() && recorder.labels.empty(), "A refused resolve recorded something");
    };
    refuse(2, full);
    refuse(0, {70, 0});
}
} // namespace

int main() try {
    layout();
    pictures();
    fields();
    bindings();
    refusals();
    std::cout << "Resolves of a host: layout, pictures, fields, bindings and refusals passed\n";
} catch (const std::exception& issue) {
    std::cerr << issue.what() << '\n';
    return 1;
}
