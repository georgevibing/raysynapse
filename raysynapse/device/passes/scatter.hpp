// SPDX-License-Identifier: MIT
#pragma once

#include "../hud.hpp"
#include "../rhi/effects.hpp"
#include "../scatter.hpp"
#include "outside.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace raysynapse::gpu::passes::scatter {

// Whether a render target gets images for the blur. The window always does. `card` is the GPU memory that the driver reports,
// after dropping the images of this target that the new ones replace. Without it, all targets share `room`, and a replacement
// charges its new images once.
template<class Resident>
[[nodiscard]] bool fits(unsigned slot, bool resident, glm::uvec2 size, unsigned samples, std::size_t targets,
                        std::uint64_t room, Resident&& bytes, const std::optional<detail::GpuMemory>& card = {}) {
    if (slot > targets || targets > UINT32_MAX)
        throw std::invalid_argument("Unknown scattering target");
    if (!slot || resident)
        return true;
    if (card)
        return detail::scatterBytes(size.x, size.y, samples) <= card->spare();
    for (unsigned index = 0; index < targets; ++index) {
        const auto used = bytes(index, index + 1 == slot);
        if (used > room)
            return false;
        room -= used;
    }
    return detail::scatterBytes(size.x, size.y, samples) <= room;
}

// The camera lends the first two. The scene draws into the image, its motion and the next two at once, with the sample
// count of the camera. The last two have mip levels.
enum class Texture : unsigned { picture, motion, lit, pigment, light, blurred, count };
enum class Kernel : unsigned { gather, across, along, halve };

// Inputs of the blur from the frame, in the order of Texture.
inline constexpr std::array outside{
    Outside{"Camera picture", colour, colour, true},
    Outside{"Camera motion", sampled(graph::Stage::fragment), sampled(graph::Stage::fragment)},
};

// See shaders/scatter.slang. The first images have the sample count of the camera.
namespace bindings {
using enum rhi::BindingAccess;
inline constexpr rhi::Slot frame{.number = 0, .access = uniform, .block = true}, smooth{.number = 6, .access = sampler};
[[nodiscard]] constexpr rhi::Slot camera(unsigned number, bool four) {
    return {.number = number, .access = sample, .place = number, .texel = rhi::Texel::exact, .multisampled = four};
}
inline constexpr rhi::Slot first{.number = 4, .access = sample, .space = 2},
    second{.number = 5, .access = sample, .place = 1, .space = 2};
template<bool four>
inline constexpr std::array gather{camera(1, four), camera(3, four)};
template<bool four>
inline constexpr std::array across{frame, camera(1, four), camera(2, four), first, smooth};
template<bool four>
inline constexpr std::array along{frame, camera(1, four), camera(2, four), first, second, smooth};
inline constexpr std::array halve{frame, first};
template<Texture... images>
inline constexpr std::array<Texture, sizeof...(images)> list{images...};
} // namespace bindings

struct Program {
    const char *stem, *entry;
    std::array<std::span<const rhi::Slot>, 2> slots; // For a camera with one sample, and with four.
    std::span<const Texture> reads;                  // In slot order. A downsample step reads the previous level instead.
    bool perSample = true;                           // Uses a separate file for four samples.
};
// In the order of Kernel.
namespace bindings {
using enum Texture;
inline constexpr std::array programs{
    Program{"scatter-gather", "psGather", {gather<false>, gather<true>}, list<lit, motion>},
    Program{"scatter-across", "psAcross", {across<false>, across<true>}, list<lit, pigment, light>},
    Program{"scatter-along", "psAlong", {along<false>, along<true>}, list<lit, pigment, light, blurred>},
    Program{"scatter-halve", "psHalve", {halve, halve}, {}, false},
};
} // namespace bindings
using bindings::programs;

struct Step {
    Kernel kernel;
    Texture writes;
    unsigned level = 0;
};
[[nodiscard]] constexpr unsigned stepCount(unsigned levels) { return 2 * levels + 1; }
// Each axis starts from the result of the previous one, with its mip levels. The last step adds the difference to the
// image.
template<class Emit>
constexpr void each(unsigned levels, Emit&& emit) {
    for (const auto& [kernel, image] : {std::pair(Kernel::gather, Texture::light),
                                        std::pair(Kernel::across, Texture::blurred)}) {
        emit(Step{kernel, image});
        for (unsigned level = 1; level < levels; ++level)
            emit(Step{Kernel::halve, image, level});
    }
    emit(Step{Kernel::along, Texture::picture});
}

// Quality::scatterBlur: blurs the light that the scene stores separately for surfaces with subsurface scattering. A view
// has no images until it draws such a surface.
template<rhi::EffectDevice Gpu>
class ScatterPass {
  public:
    void create(Gpu& gpu, unsigned count, unsigned cameraSamples) {
        samples = cameraSamples;
        const bool four = samples > 1;
        for (unsigned i = 0; i < programs.size(); ++i) {
            const auto& program = programs[i];
            const bool adds = Kernel(i) == Kernel::along; // Its alpha is zero, so the light is added.
            const auto file = std::string(program.stem) + (four && program.perSample ? "4-ps" : "-ps");
            kernels[i] = gpu.screen({.vertex = "scatter-vs", .pixel = file.c_str(), .vertexEntry = "vsScatter",
                                     .pixelEntry = program.entry, .label = name, .slots = program.slots[four],
                                     .target = rhi::Format::rgba16f, .blend = adds ? rhi::Blend::layer : rhi::Blend::none,
                                     .samples = adds ? samples : 1, .clears = !adds});
        }
        views.resize(count);
    }
    [[nodiscard]] bool ready() const { return !views.empty(); }
    [[nodiscard]] bool fits(unsigned slot, unsigned width, unsigned height) const {
        const auto& view = views.at(slot);
        return view && view->size == glm::uvec2(width, height);
    }
    [[nodiscard]] std::uint64_t bytes(unsigned slot) const {
        if (!ready() || !views.at(slot))
            return 0;
        const auto& size = views[slot]->size;
        return detail::scatterBytes(size.x, size.y, samples);
    }

    // Call before the scene draws into the images. Another size blocks until the GPU is idle where the API needs it.
    void reserve(Gpu& gpu, unsigned slot, glm::uvec2 size) {
        if (fits(slot, size.x, size.y))
            return;
        auto& view = views.at(slot);
        if (view)
            gpu.idle();
        view.reset(); // The old images are released first. If the allocation fails, the next call starts again.
        View next{.size = size, .levels = detail::scatterLevels(size),
                  .block = gpu.block({sizeof(detail::ScatterFrame), name})};
        const auto image = [&](glm::uvec2 of, rhi::Format format, unsigned levels, unsigned count) {
            next.images.push_back(gpu.image({.size = {of.x, of.y}, .format = format, .label = name, .levels = levels,
                                             .drawn = true, .samples = count}));
        };
        const glm::uvec2 padded{detail::scatterPadded(size.x, size), detail::scatterPadded(size.y, size)};
        next.images.reserve(unsigned(Texture::count) - outside.size());
        image(size, rhi::Format::rgba16f, 1, samples);
        image(size, rhi::Format::rgba8, 1, samples);
        image(padded, rhi::Format::rgba16f, next.levels, 1);
        image(padded, rhi::Format::rgba16f, next.levels, 1);
        next.tables.create(gpu, 1, stepCount(next.levels), bindings::along<true>, 0);
        view = std::move(next);
    }
    // No submitted work may be reading the images.
    void release(unsigned slot) { views.at(slot).reset(); }
    // Forgets the borrowed motion of a view. Its owner keeps it alive for submitted work.
    void unbind(unsigned slot) {
        if (auto& view = views.at(slot))
            view->tables.unbind();
    }
    // The scene writes the light and the albedo of a surface separately. It clears both images and leaves them in `read`.
    [[nodiscard]] const typename Gpu::Image& lit(unsigned slot) const { return own(*views.at(slot), Texture::lit); }
    [[nodiscard]] const typename Gpu::Image& pigment(unsigned slot) const { return own(*views.at(slot), Texture::pigment); }

    // Call after the scene drew these surfaces into the first `area` of its images. Keeps the content of `picture`.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned slot, std::span<const glm::vec3> profiles,
                const glm::mat4& viewProjection, glm::uvec2 area, const typename Gpu::Lent& motion,
                const typename Gpu::Target& picture) {
        auto& view = views.at(slot);
        if (!view || !area.x || !area.y || area.x > view->size.x || area.y > view->size.y)
            throw std::invalid_argument("The skin light was not prepared for this picture");
        view->frame.profiles(profiles);
        view->frame.view(viewProjection, area, view->size);
        const auto constants = gpu.write(view->block, std::as_bytes(std::span(&view->frame, 1)), false);
        recorder.begin(name);
        recorder.borrow(std::array{&motion});
        unsigned index = 0;
        each(view->levels, [&](const Step& step) {
            const auto& kernel = kernels[unsigned(step.kernel)];
            std::array<typename Gpu::Source, bindings::along<true>.size()> sources;
            unsigned count = 0;
            if (step.kernel != Kernel::gather)
                sources[count++] = constants;
            if (step.kernel == Kernel::halve)
                sources[count++] = gpu.source(own(*view, step.writes), step.level - 1);
            for (auto image : programs[unsigned(step.kernel)].reads)
                sources[count++] = image == Texture::motion ? motion.source : gpu.source(own(*view, image));
            const auto table = view->tables.bind(gpu, 0, index++, kernel, {}, std::span(sources).first(count));
            recorder.draw(kernel, view->tables.tables, table,
                          step.writes == Texture::picture ? picture : gpu.target(own(*view, step.writes), step.level),
                          {0, 0, detail::scatterSide(area.x, step.level), detail::scatterSide(area.y, step.level)});
        });
        recorder.give(std::array{&motion});
        recorder.end();
    }

  private:
    struct View {
        glm::uvec2 size{};
        unsigned levels = 0;
        detail::ScatterFrame frame{};
        typename Gpu::Block block;
        std::vector<typename Gpu::Image> images; // From Texture::lit on.
        rhi::LiveTables<Gpu> tables;
    };
    static constexpr const char* name = "Scattered light";
    [[nodiscard]] static const typename Gpu::Image& own(const View& view, Texture image) {
        return view.images[unsigned(image) - outside.size()];
    }
    unsigned samples = 1;
    std::array<typename Gpu::Kernel, programs.size()> kernels;
    std::vector<std::optional<View>> views;
};

} // namespace raysynapse::gpu::passes::scatter
