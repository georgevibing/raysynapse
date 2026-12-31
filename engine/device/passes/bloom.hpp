// SPDX-License-Identifier: MIT
#pragma once

#include "../output.hpp"
#include "../rhi/effects.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <vector>

namespace engine::gpu::passes::output {

// A step produces one complete image. Reads refer to previous steps, or to
// the incoming linear picture. The last result is the sum at half size.
class Bloom {
  public:
    static constexpr unsigned levels = 6, capacity = 2 * levels - 1;
    static constexpr unsigned picture = UINT32_MAX;
    struct Step {
        unsigned index, source, detail;
        rhi::Extent from, to;
        [[nodiscard]] bool up() const { return source != detail; }
        [[nodiscard]] rhi::Extent groups() const { return {(to.width + 7) / 8, (to.height + 7) / 8}; }
        [[nodiscard]] std::array<float, 8> constants() const {
            const float w = float(from.width), h = float(from.height);
            const float a = float(to.width), b = float(to.height);
            return {w, h, 1.f / w, 1.f / h, a, b, 1.f / a, 1.f / b};
        }
    };

    Bloom() = default;
    explicit Bloom(rhi::Extent view) {
        if (!view.width || !view.height || view.width > 16u * 65535 || view.height > 16u * 65535)
            throw std::invalid_argument("Invalid bloom extent");
        const auto count = detail::bloomLevels(view.width, view.height);
        if (!count || count > levels)
            throw std::logic_error("Bloom levels exceed the descriptor budget");
        auto add = [&](unsigned fine, rhi::Extent to) {
            work[size] = {size, size ? size - 1 : picture, fine, view, to};
            view = to;
            ++size;
        };
        for (unsigned i = 0; i < count; ++i)
            add(i ? i - 1 : picture, {(view.width + 1) / 2, (view.height + 1) / 2});
        for (unsigned i = count - 1; i > 0; --i)
            add(i - 1, work[i - 1].to);
    }
    [[nodiscard]] std::span<const Step> steps() const { return {work.data(), size}; }
    [[nodiscard]] bool matches(unsigned width, unsigned height) const {
        return size && work[0].from == rhi::Extent{width, height};
    }

  private:
    std::array<Step, capacity> work{};
    unsigned size = 0;
};

inline constexpr std::array<rhi::Slot, 5> bloomSlots{{
    {0, rhi::BindingAccess::uniform},
    {1, rhi::BindingAccess::sample, 0}, // The picture to reduce, or the coarser sum.
    {2, rhi::BindingAccess::sample, 1}, // The finer level that a sum adds to.
    {3, rhi::BindingAccess::store, 0, rhi::Format::rgba16f},
    {4, rhi::BindingAccess::sampler},
}};

// The pyramid of Finish::bloomFilter for every view of a pipeline. It exists only with Quality::bloomPyramid. It
// reads the linear picture of a view and leaves the sum of all levels at half its size for the display pass. It is
// linear, so it conserves light. See shaders/bloom.slang and docs/finish.md#bloom-pyramid.
template<rhi::EffectDevice Gpu>
class BloomPyramid {
  public:
    using Image = typename Gpu::Image;
    using Source = typename Gpu::Source;
    static constexpr unsigned pictures = 3; // A view reads its own picture or one of two histories.

    void create(Gpu& gpu, unsigned slots) {
        constexpr auto bytes = unsigned(sizeof(std::array<float, 8>));
        down = gpu.kernel({"bloom-down", "bloomDown", "Bloom downsample", bloomSlots, bytes, rhi::Edge::mirror});
        up = gpu.kernel({"bloom-up", "bloomUp", "Bloom upsample", bloomSlots, bytes, rhi::Edge::mirror});
        views.resize(slots);
    }
    [[nodiscard]] bool ready() const { return !views.empty(); }

    // Makes the images of a view on first use and again when its size changes, which waits for the graphics card
    // where the API needs it. Returns the sum of every level.
    const Image& prepare(Gpu& gpu, unsigned slot, const Source& picture, rhi::Extent size) {
        auto& view = views.at(slot);
        if (!view.plan.matches(size.width, size.height)) {
            View next{.plan = Bloom(size)};
            const auto steps = next.plan.steps();
            next.images.reserve(steps.size());
            next.tables = gpu.tables({pictures + unsigned(steps.size()) - 1, bloomSlots, sizeof(steps[0].constants())});
            for (const auto& step : steps) {
                next.images.push_back(gpu.image({step.to, rhi::Format::rgba16f, step.up() ? "Bloom sum" : "Bloom level"}));
                if (step.index)
                    fill(gpu, next, step, table(step), gpu.source(next.images[step.source]),
                         gpu.source(next.images[step.detail]));
            }
            release(gpu, slot);
            view = std::move(next);
        }
        // Only the first step reads the picture. Keep a table for each one that a view reads in turn.
        const auto known = std::ranges::find(view.read, std::optional(picture));
        view.current = unsigned(known - view.read.begin());
        if (known == view.read.end()) {
            view.current = view.oldest;
            if (view.read[view.current])
                gpu.idle();
            view.read[view.current].reset();
            fill(gpu, view, view.plan.steps().front(), view.current, picture, picture);
            view.read[view.current] = picture;
            view.oldest = (view.oldest + 1) % pictures;
        }
        return view.images.back();
    }
    // Let go of the pictures that a view read. Submitted work must not read them.
    void unbind(unsigned slot) { views.at(slot).read = {}; }
    void release(Gpu& gpu, unsigned slot) {
        auto& view = views.at(slot);
        if (!view.images.empty())
            gpu.idle();
        view = {};
    }

    // The picture has to be readable by compute programs. Every level is readable afterwards.
    void record(typename Gpu::Recorder& recorder, unsigned slot) const {
        const auto& view = views.at(slot);
        recorder.begin("Bloom pyramid");
        for (const auto& step : view.plan.steps()) {
            const auto* target = &view.images[step.index];
            const auto groups = step.groups();
            recorder.order(std::array{rhi::Change<Gpu>{.image = target, .from = rhi::State::none, .to = rhi::State::write}});
            recorder.dispatch(step.up() ? up : down, view.tables, step.index ? table(step) : view.current,
                              {groups.width, groups.height});
            recorder.order(std::array{rhi::Change<Gpu>{.image = target, .from = rhi::State::write, .to = rhi::State::read}});
        }
        recorder.end();
    }

  private:
    struct View {
        Bloom plan;
        std::vector<Image> images;
        typename Gpu::Tables tables;
        std::array<std::optional<Source>, pictures> read;
        unsigned current = 0, oldest = 0;
    };
    [[nodiscard]] static unsigned table(const Bloom::Step& step) { return pictures + step.index - 1; }
    void fill(Gpu& gpu, View& view, const Bloom::Step& step, unsigned index, const Source& source, const Source& detail) {
        const auto constants = step.constants();
        gpu.fill(view.tables, index, step.up() ? up : down, std::array{source, detail, gpu.source(view.images[step.index])});
        gpu.constants(view.tables, index, std::as_bytes(std::span(constants)));
    }
    typename Gpu::Kernel down, up;
    std::vector<View> views;
};

} // namespace engine::gpu::passes::output
