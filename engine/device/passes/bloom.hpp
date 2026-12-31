// SPDX-License-Identifier: MIT
#pragma once

#include "../output.hpp"
#include "../rhi/effects.hpp"
#include <algorithm>
#include <array>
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

    void create(Gpu& gpu, unsigned slots) {
        constexpr auto bytes = unsigned(sizeof(std::array<float, 8>));
        down = gpu.kernel({"bloom-down", "bloomDown", "Bloom downsample", bloomSlots, bytes, rhi::Edge::mirror});
        up = gpu.kernel({"bloom-up", "bloomUp", "Bloom upsample", bloomSlots, bytes, rhi::Edge::mirror});
        views.resize(slots);
    }
    [[nodiscard]] bool ready() const { return !views.empty(); }

    // Makes the images of a view on first use and again when its size changes, which waits for the graphics card
    // where the API needs it. Returns the sum of every level.
    const Image& prepare(Gpu& gpu, unsigned slot, rhi::Extent size) {
        auto& view = views.at(slot);
        if (!view.plan.matches(size.width, size.height)) {
            View next{.plan = Bloom(size)};
            const auto steps = next.plan.steps();
            next.images.reserve(steps.size());
            next.first.create(gpu, 1, 1, bloomSlots, sizeof(steps[0].constants()));
            if (steps.size() > 1)
                next.others = gpu.tables({unsigned(steps.size()) - 1, bloomSlots, sizeof(steps[0].constants())});
            for (const auto& step : steps) {
                next.images.push_back(gpu.image({step.to, rhi::Format::rgba16f, step.up() ? "Bloom sum" : "Bloom level"}));
                if (!step.index)
                    continue;
                const auto constants = step.constants();
                gpu.fill(next.others, step.index - 1, step.up() ? up : down,
                         std::array{gpu.source(next.images[step.source]), gpu.source(next.images[step.detail]),
                                    gpu.source(next.images[step.index])});
                gpu.constants(next.others, step.index - 1, std::as_bytes(std::span(constants)));
            }
            release(gpu, slot);
            view = std::move(next);
        }
        return view.images.back();
    }
    // Let go of the picture that a view read last. Submitted work goes on with it as long as its owner keeps it.
    void unbind(unsigned slot) { views.at(slot).first.unbind(); }
    void release(Gpu& gpu, unsigned slot) {
        auto& view = views.at(slot);
        if (!view.images.empty())
            gpu.idle();
        view = {};
    }

    // The picture has to be readable by compute programs. Every level is readable afterwards. Only the first step reads the
    // picture, which can be another one in each frame.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned slot, const Source& picture) {
        auto& view = views.at(slot);
        const auto constants = view.plan.steps().front().constants();
        const auto first = view.first.bind(gpu, 0, 0, down, std::as_bytes(std::span(constants)),
                                           std::array{picture, picture, gpu.source(view.images.front())});
        recorder.begin("Bloom pyramid");
        for (const auto& step : view.plan.steps()) {
            const auto* target = &view.images[step.index];
            const auto groups = step.groups();
            recorder.order(std::array{rhi::Change<Gpu>{.image = target, .from = rhi::State::none, .to = rhi::State::write}});
            recorder.dispatch(step.up() ? up : down, step.index ? view.others : view.first.tables,
                              step.index ? step.index - 1 : first, {groups.width, groups.height});
            recorder.order(std::array{rhi::Change<Gpu>{.image = target, .from = rhi::State::write, .to = rhi::State::read}});
        }
        recorder.end();
    }

  private:
    struct View {
        Bloom plan;
        std::vector<Image> images;
        rhi::LiveTables<Gpu> first; // Of the step that reads the picture.
        typename Gpu::Tables others;
    };
    typename Gpu::Kernel down, up;
    std::vector<View> views;
};

} // namespace engine::gpu::passes::output
