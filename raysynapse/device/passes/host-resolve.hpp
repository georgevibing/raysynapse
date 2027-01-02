// SPDX-License-Identifier: MIT
#pragma once

#include "../resolve.hpp"
#include "field-simulation.hpp"
#include "resolve.hpp"

// A resolve with a host program, which reads images of its own or the records of its field. output::resolve selects it, and
// output::resolveFrame computes its constants. Only the window has one.
namespace raysynapse::gpu::passes::resolve {
// Binding limits of the device for one program.
struct Room {
    unsigned images = ~0u, samplers = ~0u;
};
// Bindings of such a program after the camera: the images and samplers in the order of the host, or the inputs and the
// state of a field if `program` is null. See shaders/custom-resolve.slang and field-resolve.slang.
[[nodiscard]] inline std::vector<rhi::Slot> slots(const ResolveProgram* program, unsigned samples) {
    using enum rhi::BindingAccess;
    constexpr unsigned firstPicture = 5, firstSampler = 20;
    static_assert(firstPicture + ResolveProgram::maxTextures <= firstSampler);
    auto found = slots(steps[unsigned(Program::resolve)], {.samples = samples}, Into::display);
    if (!program) {
        found.push_back({.number = 5, .access = storageRead, .place = 3});
        found.push_back({.number = 6, .access = storageRead, .place = 4});
        return found;
    }
    for (unsigned i = 0; i < program->textures.size(); ++i)
        found.push_back({.number = firstPicture + i, .access = sample, .place = 3 + i,
                         .shape = program->textures[i].layers.size() > 1 ? rhi::Shape::layers : rhi::Shape::flat});
    for (unsigned i = 0; i < program->samplers.size(); ++i) {
        const auto mode = program->samplers[i];
        found.push_back({.number = firstSampler + i, .access = sampler, .place = 1 + i,
                         .repeats = mode == ResolveSampler::linearRepeat || mode == ResolveSampler::anisotropicRepeat,
                         .filter = mode == ResolveSampler::nearestClamp        ? rhi::Filter::nearest
                                   : mode == ResolveSampler::anisotropicRepeat ? rhi::Filter::anisotropic
                                                                               : rhi::Filter::linear});
    }
    return found;
}

template<rhi::EffectDevice Gpu>
class HostResolve {
  public:
    using Source = typename Gpu::Source;
    using Field = field::Simulation<Gpu>;
    static constexpr unsigned histories = 2, states = 2; // Each pair alternates.
    static constexpr std::size_t frameBytes = 1024;      // Size of detail::Constants. A pass does not include the pipeline.
    struct Inputs {
        Source scene, motion, picture; // Of the camera. `picture` is the history of the previous frame.
    };

    // Copies the images of the program. The host can free its memory afterwards.
    HostResolve(Gpu& gpu, const ResolveProgram* program, unsigned samples, const Room& room = {}) {
        if (program && (3 + program->textures.size() > room.images || 1 + program->samplers.size() > room.samplers))
            throw std::invalid_argument("Custom resolve exceeds the image or sampler limits of this device");
        if (program)
            for (const auto& one : program->textures)
                pictures.push_back(upload(gpu, one));
        const auto held = slots(program, samples);
        const auto name = std::string(program ? "custom-" : "field-") + (samples > 1 ? "resolve4-ps" : "resolve-ps");
        const auto& step = steps[unsigned(Program::resolve)];
        kernel = gpu.screen({.vertex = "resolve-vs", .pixel = name.c_str(), .vertexEntry = "vsResolve", .pixelEntry = step.entry,
                             .label = step.label, .slots = held, .target = rhi::Format::display, .later = true, .needed = true,
                             .second = rhi::Format::rgba16f});
        constants = gpu.block({frameBytes, "Frame of a resolve"});
        tables.create(gpu, 1, histories * states, held, 0);
    }
    // As in ResolvePass. The window is its only view.
    void release(unsigned slot) { tables.release(slot); }

    // `turn`: index of the history that this frame writes, beside the display. The steps of a field must already be
    // recorded.
    template<class Frame>
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned turn, const Frame& frame, const Inputs& in,
                const Field* field, const typename Gpu::Target& target, rhi::Extent size) {
        static_assert(sizeof(Frame) == frameBytes);
        if (turn >= histories || !size.width || !size.height)
            throw std::invalid_argument("This resolve was not created");
        std::array<Source, 4 + ResolveProgram::maxTextures> sources{};
        sources[0] = gpu.write(constants, std::as_bytes(std::span(&frame, 1)), false);
        sources[1] = in.scene, sources[2] = in.motion, sources[3] = in.picture;
        auto next = sources.begin() + 4;
        for (const auto& picture : pictures)
            *next++ = gpu.source(picture);
        const unsigned state = field ? field->result() : 0;
        if (field)
            next = std::ranges::copy(field->shown(gpu, state), next).out;
        recorder.begin(steps[unsigned(Program::resolve)].label);
        const auto table = tables.bind(gpu, 0, turn * states + state, kernel, {}, std::span(sources.begin(), next));
        recorder.draw(kernel, tables.tables, table, target, {0, 0, size.width, size.height});
        recorder.end();
    }

  private:
    // Pipeline has checked that the layers match, hold all their texels and use one of three formats.
    [[nodiscard]] static typename Gpu::Image upload(Gpu& gpu, const ResolveTexture& from) {
        constexpr auto label = "Picture of a resolve";
        std::vector<std::span<const std::byte>> texels;
        if (from.layers.empty()) {
            const bool half = !from.rgba16f.empty();
            texels.push_back(half ? std::as_bytes(from.rgba16f) : std::as_bytes(from.rgba8));
            return gpu.picture({.size = {from.width, from.height}, .format = half ? rhi::Format::rgba16f : rhi::Format::rgba8, .label = label}, texels);
        }
        for (const auto& layer : from.layers)
            texels.push_back(std::as_bytes(std::span(layer.bytes)));
        const auto& first = from.layers.front();
        const auto count = unsigned(from.layers.size());
        return gpu.picture({.size = {first.width, first.height},
                            .format = first.format == render::Format::rgba16f ? rhi::Format::rgba16f
                                      : first.format == render::Format::srgb8 ? rhi::Format::srgb8
                                                                              : rhi::Format::rgba8,
                            .label = label, .levels = first.levels, .shape = count > 1 ? rhi::Shape::layers : rhi::Shape::flat, .depth = count},
                           texels);
    }

    std::vector<typename Gpu::Image> pictures;
    typename Gpu::Kernel kernel;
    typename Gpu::Block constants;
    rhi::LiveTables<Gpu> tables;
};
} // namespace raysynapse::gpu::passes::resolve
