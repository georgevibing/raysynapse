// SPDX-License-Identifier: MIT
#pragma once

#include "../focus.hpp"
#include "../rhi/effects.hpp"
#include "outside.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace engine::gpu::passes::focus {

// Compact defocus is part of resolve. Only the layered technique records extra work.
[[nodiscard]] constexpr FocusTechnique select(bool enabled, bool reserved) noexcept {
    return detail::focusTechnique(enabled, reserved);
}

// The first two belong to the resolve. The blur makes the others.
enum class Texture : unsigned {
    picture, feedback, level0, level1, level2, level3, shares, ranges, reach, behind, front, count
};
enum class Kernel : unsigned { half, level, tiles, spread, gather, composite };

inline constexpr unsigned textureCount = unsigned(Texture::count);
inline constexpr graph::State colour{graph::Stage::attachment, graph::Access::color, graph::Layout::color};
[[nodiscard]] constexpr graph::State sampled(graph::Stage stage) {
    return {stage, graph::Access::sample, graph::Layout::sampled};
}
// In the order of Texture.
inline constexpr std::array outside{
    Outside{"Focus picture", sampled(graph::Stage::compute), colour, true},
    Outside{"Focus feedback", sampled(graph::Stage::compute), sampled(graph::Stage::fragment)},
};
[[nodiscard]] constexpr bool integer(Texture image) { return image == Texture::shares; }
[[nodiscard]] constexpr rhi::Format format(Texture image) {
    return integer(image) ? rhi::Format::rgba16u : rhi::Format::rgba16f;
}
[[nodiscard]] constexpr const char* label(Texture image) {
    constexpr std::array labels{outside[0].name, outside[1].name, "Focus level", "Focus level", "Focus level",
                                "Focus level", "Focus silhouettes", "Focus tiles", "Focus reach", "Focus behind",
                                "Focus in front"};
    static_assert(labels.size() == textureCount);
    return labels.at(unsigned(image));
}

struct Program {
    const char* stem;
    const char* entry;
};
inline constexpr Program vertex{"output-vs", "vsOutput"};
inline constexpr std::array programs{
    Program{"focus-half", "focusHalf"}, Program{"focus-level", "focusLevel"},
    Program{"focus-tiles", "focusTiles"}, Program{"focus-spread", "focusSpread"},
    Program{"focus-gather", "focusGather"}, Program{"focus-ps", "psFocus"},
};

struct Step {
    unsigned index;
    Kernel kernel;
    unsigned occurrence;
    std::span<const Texture> reads, writes;

    [[nodiscard]] constexpr bool composite() const { return kernel == Kernel::composite; }
    [[nodiscard]] constexpr bool framed() const { return kernel != Kernel::level; } // Reads detail::FocusFrame.
    [[nodiscard]] constexpr bool blends() const { return kernel == Kernel::gather || composite(); } // Between texels.
    [[nodiscard]] constexpr bool usesFeedback() const {
        return std::ranges::find(reads, Texture::feedback) != reads.end();
    }
    [[nodiscard]] constexpr Program program() const { return programs[unsigned(kernel)]; }
};

// The order of the blur, with the images in the order of their shader slots. The composite blends into the picture and
// keeps its alpha for the meter. It neither samples the picture nor writes a storage image.
namespace bindings {
using enum Texture;
template<Texture... images>
inline constexpr std::array<Texture, sizeof...(images)> list{images...};
static_assert(detail::focusLevels == 4); // The gather shader binds four levels.
inline constexpr std::array steps{
    Step{0, Kernel::half,      0, list<picture, feedback>, list<level0, shares>},
    Step{1, Kernel::level,     0, list<level0>, list<level1>},
    Step{2, Kernel::level,     1, list<level1>, list<level2>},
    Step{3, Kernel::level,     2, list<level2>, list<level3>},
    Step{4, Kernel::tiles,     0, list<level0>, list<ranges>},
    Step{5, Kernel::spread,    0, list<ranges>, list<reach>},
    Step{6, Kernel::gather,    0, list<level0, level1, level2, level3, reach>, list<behind, front>},
    Step{7, Kernel::composite, 0, list<behind, front, reach, feedback, shares, level0>, {}},
};
} // namespace bindings
using bindings::steps;

// See shaders/focus.slang.
inline constexpr unsigned frameSlot = 0, firstRead = 1, firstWrite = 6, samplerSlot = 8;
inline constexpr unsigned maxReads = 6, maxWrites = 2;
struct Slots {
    std::array<rhi::Slot, 2 + maxReads + maxWrites> all{};
    unsigned count = 0;
    constexpr void add(rhi::Slot slot) { all[count++] = slot; }
    [[nodiscard]] constexpr operator std::span<const rhi::Slot>() const { return std::span(all).first(count); }
};
inline constexpr auto slots = [] {
    using enum rhi::BindingAccess;
    std::array<Slots, steps.size()> made{};
    for (const auto& step : steps) {
        auto& own = made[step.index];
        if (step.framed())
            own.add({.number = frameSlot, .access = uniform, .block = true});
        for (unsigned i = 0; i < step.reads.size(); ++i)
            own.add({.number = firstRead + i, .access = sample, .place = i,
                     .texel = integer(step.reads[i]) ? rhi::Texel::integer : rhi::Texel::filtered});
        for (unsigned i = 0; i < step.writes.size(); ++i)
            own.add({.number = firstWrite + i, .access = store, .place = i, .format = format(step.writes[i])});
        if (step.blends())
            own.add({.number = samplerSlot, .access = sampler});
    }
    return made;
}();

[[nodiscard]] inline glm::uvec2 extent(Texture image, const detail::FocusSizes& sizes, glm::uvec2 full) {
    switch (image) {
    case Texture::picture:
    case Texture::feedback:
        return full;
    case Texture::level0:
    case Texture::level1:
    case Texture::level2:
    case Texture::level3:
        return sizes.levels[unsigned(image) - unsigned(Texture::level0)];
    case Texture::shares:
    case Texture::behind:
    case Texture::front:
        return sizes.layer;
    case Texture::ranges:
    case Texture::reach:
        return sizes.tiles;
    default:
        throw std::invalid_argument("Unknown focus image");
    }
}

// Quality::focusBlur: near and far layers of their own, laid over the resolved picture before the display mapping. See
// docs/game-optics.md. A view has no images until its lens opens for the first time.
template<rhi::EffectDevice Gpu>
class FocusPass {
  public:
    using Lent = typename Gpu::Lent;
    static constexpr unsigned histories = 2;

    void create(Gpu& gpu, unsigned count) {
        for (const auto& step : steps) {
            const auto [file, entry] = step.program();
            if (step.composite())
                kernel(step) = gpu.screen({.vertex = vertex.stem, .pixel = file, .vertexEntry = vertex.entry,
                                           .pixelEntry = entry, .label = name, .slots = slots[step.index],
                                           .target = rhi::Format::rgba16f, .blend = rhi::Blend::layer});
            else if (!step.occurrence)
                kernel(step) = gpu.kernel({file, entry, name, slots[step.index]});
        }
        views.resize(count);
    }
    [[nodiscard]] bool ready() const { return !views.empty(); }

    // Before the frame records anything. Another size waits for the graphics card where the API needs it.
    void prepare(Gpu& gpu, unsigned slot, glm::uvec2 size) {
        auto& view = views.at(slot);
        if (view && view->size == size)
            return;
        if (view)
            gpu.idle();
        view.reset(); // The old images give way first. A failed allocation starts again.
        View next{.size = size, .frame = gpu.block({sizeof(detail::FocusFrame), name})};
        const auto sizes = detail::focusSizes(size.x, size.y);
        next.images.reserve(textureCount - outside.size());
        for (auto i = unsigned(outside.size()); i < textureCount; ++i) {
            const auto of = extent(Texture(i), sizes, size);
            next.images.push_back(gpu.image({{of.x, of.y}, format(Texture(i)), label(Texture(i))}));
        }
        for (const auto& step : steps)
            next.tables[step.index].create(gpu, step.usesFeedback() ? histories : 1, 1, slots[step.index], 0);
        view = std::move(next);
    }
    // Only while no submitted work reads the images.
    void release(unsigned slot) { views.at(slot).reset(); }
    // The owner of a history gives it up and keeps it until submitted work is over. Every frame in flight has its own
    // tables, so nothing waits.
    void forget(unsigned slot) {
        if (auto& view = views.at(slot))
            for (const auto& step : steps)
                for (unsigned turn = 0; step.usesFeedback() && turn < histories; ++turn)
                    view->tables[step.index].release(turn);
    }

    // `feedback` is the resolved history of this frame, one of two that take turns. `shown` draws into `picture`, which
    // then rests as it did before.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned slot, unsigned turn, const detail::FocusFrame& frame,
                const Lent& picture, const Lent& feedback, const typename Gpu::Target& shown) {
        auto& view = views.at(slot);
        if (!view || turn >= histories || glm::uvec2(frame.size) != view->size)
            throw std::invalid_argument("The focus blur was not prepared for this picture");
        const auto sizes = detail::focusSizes(view->size.x, view->size.y);
        const auto constants = gpu.write(view->frame, std::as_bytes(std::span(&frame, 1)), false);
        const auto own = [&](Texture image) -> const typename Gpu::Image& {
            return view->images[unsigned(image) - outside.size()];
        };
        const auto source = [&](Texture image) {
            return image == Texture::picture    ? picture.source
                   : image == Texture::feedback ? feedback.source
                                                : gpu.source(own(image));
        };
        recorder.begin(name);
        recorder.borrow(std::array{&picture, &feedback});
        for (const auto& step : steps) {
            std::array<typename Gpu::Source, 1 + maxReads + maxWrites> sources;
            unsigned count = 0;
            if (step.framed())
                sources[count++] = constants;
            for (auto image : step.reads)
                sources[count++] = source(image);
            for (auto image : step.writes)
                sources[count++] = source(image);
            const auto& program = kernel(step);
            auto& tables = view->tables[step.index];
            const auto index = tables.bind(gpu, step.usesFeedback() ? turn : 0, 0, program, {},
                                           std::span(sources).first(count));
            if (step.composite()) {
                recorder.give(std::array{&picture});
                recorder.draw(program, tables.tables, index, shown, {0, 0, view->size.x, view->size.y});
                continue;
            }
            const auto order = [&](rhi::State from, rhi::State to) {
                std::array<rhi::Change<Gpu>, maxWrites> changes;
                for (unsigned i = 0; i < step.writes.size(); ++i)
                    changes[i] = {.image = &own(step.writes[i]), .from = from, .to = to};
                recorder.order(std::span(changes).first(step.writes.size()));
            };
            order(rhi::State::none, rhi::State::write);
            const auto groups = (extent(step.writes.front(), sizes, view->size) + 7u) / 8u;
            recorder.dispatch(program, tables.tables, index, {groups.x, groups.y});
            order(rhi::State::write, rhi::State::read);
        }
        recorder.give(std::array{&feedback});
        recorder.end();
    }

  private:
    static constexpr const char* name = "Focus blur";
    struct View {
        glm::uvec2 size;
        typename Gpu::Block frame;
        std::vector<typename Gpu::Image> images;                 // From Texture::level0 on.
        std::array<rhi::LiveTables<Gpu>, steps.size()> tables{}; // Two for each step that reads a history.
    };
    [[nodiscard]] typename Gpu::Kernel& kernel(const Step& step) { return kernels[unsigned(step.kernel)]; }
    std::array<typename Gpu::Kernel, programs.size()> kernels;
    std::vector<std::optional<View>> views;
};

} // namespace engine::gpu::passes::focus
