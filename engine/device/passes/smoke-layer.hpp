// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "volume.hpp"
#include <optional>
#include <string>

namespace engine::gpu::passes::volume {

// What the programs of shaders/volume-draw.slang read. `many` is for a scene with four samples.
namespace slots {
using enum rhi::BindingAccess;
inline constexpr rhi::Slot domain{.number = 0, .access = uniform, .block = true}, view{.number = 13, .access = uniform, .place = 1, .block = true};
[[nodiscard]] constexpr rhi::Slot cells(unsigned number, unsigned place, rhi::Texel texel = rhi::Texel::filtered) {
    return {.number = number, .access = sample, .place = place, .texel = texel, .shape = rhi::Shape::volume};
}
inline constexpr rhi::Slot air{.number = 12, .access = storageRead, .place = 8, .space = 1};
[[nodiscard]] constexpr rhi::Slot scene(bool many) {
    return {.number = 14, .access = sample, .place = 10, .texel = rhi::Texel::exact, .multisampled = many};
}
[[nodiscard]] constexpr std::array<rhi::Slot, 2> depth(bool many) { return {view, scene(many)}; }
[[nodiscard]] constexpr std::array<rhi::Slot, 1> copy(bool many) { return {scene(many)}; }
inline constexpr std::array march{domain, air, view, scene(false), rhi::Slot{15, sampler, 3}, cells(16, 11), cells(17, 12), cells(18, 13), cells(19, 14)};
[[nodiscard]] constexpr std::array<rhi::Slot, 7> join(bool many) {
    return {view, scene(many), rhi::Slot{15, sampler, 3}, rhi::Slot{.number = 16, .access = sample, .place = 11, .texel = rhi::Texel::exact},
            rhi::Slot{17, sample, 12}, rhi::Slot{18, sample, 13}, rhi::Slot{19, sample, 14}};
}
[[nodiscard]] constexpr std::array<rhi::Slot, 6> sparks(bool many) {
    return {domain, air, view, scene(many), rhi::Slot{17, sample, 12}, rhi::Slot{20, storageRead, 15}};
}
} // namespace slots

// Puts the gas of a view over its picture, one run of volumes after the other from the back. A run goes into a layer of the
// size of the view or of half of it, and the layer over the scene. Heat bends the scene behind it, and sparks fly on top. All
// views share the images, for each is a submission of its own.
template<rhi::EffectDevice Gpu>
class SmokeLayer {
    using Source = typename Gpu::Source;
    using Lent = typename Gpu::Lent;
    using Kernel = typename Gpu::Kernel;
    using Tables = rhi::LiveTables<Gpu>;

  public:
    // Lent by a view, with nothing drawing into it. The target is the colour again.
    struct Scene {
        Source frame;              // The constants of the camera.
        std::optional<Source> air; // Its fog, where it has one.
        Lent colour, depth;
        typename Gpu::Target target;
    };

    // `prefix` names the programs that stand in the air of the open sky or of weather, or is empty.
    void create(Gpu& gpu, unsigned views, unsigned count, const std::string& prefix, unsigned samples) {
        const bool many = samples > 1;
        const std::string four = many ? "4" : "";
        const auto screen = [&](const std::string& pixel, const char* entry, const char* label, std::span<const rhi::Slot> read, rhi::ScreenDesc desc) {
            desc.vertex = desc.corners ? "volume-spark-vs" : "volume-vs", desc.vertexEntry = desc.corners ? "vsSpark" : "vsVolume";
            desc.pixel = pixel.c_str(), desc.pixelEntry = entry, desc.label = label, desc.slots = read;
            desc.later = desc.needed = true;
            return gpu.screen(desc);
        };
        using enum rhi::Format;
        const auto toDepth = slots::depth(many);
        const auto toCopy = slots::copy(many);
        const auto toJoin = slots::join(many);
        const auto toSparks = slots::sparks(many);
        distance = screen("volume-layer" + four, "psLayer", "Depth of the smoke layer", toDepth, {.target = r32f});
        copy = screen("volume-scene" + four, "psBehind", "Scene behind the heat", toCopy, {.target = rgba16f});
        march = screen(prefix + "volume-march", "psMarch", "Smoke layer", slots::march, {.target = rgba16f, .blend = rhi::Blend::through, .second = rg16f});
        join = screen("volume-join" + four, "psJoin", "Smoke over the scene", toJoin, {.target = rgba16f, .blend = rhi::Blend::stack, .samples = samples});
        fly = screen(prefix + "volume-spark-ps" + four, "psSpark", "Sparks over the scene", toSparks,
                     {.target = rgba16f, .blend = rhi::Blend::stack, .samples = samples, .corners = true});
        few.create(gpu, views * count, 2, toSparks, 0);
        full.create(gpu, views * count, 3, slots::march, 0);
        copies.create(gpu, views, 1, toCopy, 0);
        volumes = count;
    }
    [[nodiscard]] std::uint64_t bytes() const {
        return std::uint64_t(layer.size.x) * layer.size.y * 16 + std::uint64_t(behind.size.x) * behind.size.y * 8;
    }

    // Images for a view of this size. They only grow, and wait for the graphics card then. A browser answers later. Smoke waits
    // for the first ones and heat for its own. Larger ones take part before the answer, as all images of a view do there, or a
    // fire would go out while a window grows.
    [[nodiscard]] rhi::Fit reserve(Gpu& gpu, detail::VolumeFrame& frame, glm::uvec2 size) {
        const auto image = [](glm::uvec2 n, rhi::Format format, const char* label, float alpha = 0) {
            return rhi::ImageDesc{.size = {n.x, n.y}, .format = format, .label = label, .drawn = true, .alpha = alpha};
        };
        if (frame.any())
            grow(gpu, layer, layerSize(size, frame.layerScale), [&](glm::uvec2 n) {
                return std::array{image(n, rhi::Format::r32f, "Depth of the smoke layer"), image(n, rhi::Format::rgba16f, "Smoke layer", 1),
                                  image(n, rhi::Format::rg16f, "Bend of the smoke layer")};
            });
        if (frame.needsSceneCopy())
            grow(gpu, behind, size, [&](glm::uvec2 n) { return std::array{image(n, rhi::Format::rgba16f, "Scene behind the heat")}; });
        const auto here = answer(layer), there = answer(behind);
        if (there == rhi::Fit::later)
            for (auto& job : frame.jobs)
                job.view.up.w = 0;
        return there == rhi::Fit::no ? there : frame.any() || here == rhi::Fit::no ? here : rhi::Fit::yes;
    }
    // Gives the images back. No submitted work can read them any more.
    void clear() { layer = {}, behind = {}, unbind(); }
    // Before the first draw() of a view.
    void open(const detail::VolumeFrame& frame, glm::uvec2 size, auto now) { composition.open(frame, size, now); }
    // Opaque readers of the background can write depth between two runs of smoke.
    void depthChanged() noexcept { composition.depthChanged(); }

    // Puts the jobs [begin, end) of the frame over the scene. `gas` says where the images of a slot are.
    void draw(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned view, std::size_t begin, std::size_t end, const Scene& scene, const auto& gas) {
        const auto extent = [](glm::uvec2 n) { return rhi::Extent{n.x, n.y}; };
        const auto fill = [&](const Kernel& program, const Tables& tables, unsigned table, const detail::VolumeRect& r) {
            recorder.draw(program, tables.tables, table, rhi::Vertices{},
                          {unsigned(r.low.x), unsigned(r.low.y), unsigned(r.high.x - r.low.x), unsigned(r.high.y - r.low.y)});
        };
        const auto image = [&](unsigned i) -> const typename Gpu::Image& { return layer.held->images[i]; };
        const auto own = [&](unsigned slot) { return view * volumes + slot; };
        const auto air = scene.air.value_or(gas.nothing(gpu));
        const auto toDepth = [&](const Group& group, auto rects) {
            const auto slot = group.plumes[group.first].slot;
            const auto table = few.bind(gpu, own(slot), 0, distance, {}, std::array{gas.viewOf(gpu, slot), scene.depth.source});
            const auto target = gpu.target(image(DEPTH));
            recorder.open(target, extent(composition.extent()));
            for (const auto& r : rects)
                fill(distance, few, table, r);
            recorder.close(target);
        };
        const auto toLayer = [&](const Group& group) {
            const auto target = gpu.target(image(LIGHT), image(BEND));
            recorder.open(target, extent(composition.extent()));
            group.march([&](unsigned, const Plume& plume, const detail::VolumeRect& r) {
                const auto slot = plume.slot;
                const std::array sources{scene.frame, air, gas.viewOf(gpu, slot), gpu.source(image(DEPTH)), gpu.source(gas.gas(slot, plume.gas)),
                                         gpu.source(gas.flow(slot)), gpu.source(gas.lit(slot, 0)), gpu.source(gas.lit(slot, 1))};
                fill(march, full, full.bind(gpu, own(slot), plume.gas, march, {}, sources), r);
            });
            recorder.close(target);
        };
        const auto toCopy = [&](auto rects) {
            const std::array<const Lent*, 1> loan{&scene.colour};
            const auto target = gpu.target(behind.held->images[0]);
            recorder.borrow(loan);
            recorder.open(target, extent(composition.view()));
            const auto table = copies.bind(gpu, view, 0, copy, {}, std::array{scene.colour.source});
            for (const auto& r : rects)
                fill(copy, copies, table, r);
            recorder.close(target);
            recorder.give(loan);
        };
        const auto toScene = [&](const Group& group) {
            const auto speaker = group.plumes[group.speaker].slot;
            // Without heat nothing looks at the last one.
            const std::array sources{gas.viewOf(gpu, speaker), scene.depth.source, gpu.source(image(DEPTH)), gpu.source(image(LIGHT)),
                                     gpu.source(image(BEND)), gpu.source(group.haze ? behind.held->images[0] : image(LIGHT))};
            const auto table = full.bind(gpu, own(speaker), 2, join, {}, sources);
            recorder.open(scene.target, extent(composition.view()));
            for (const auto& r : group.here)
                fill(join, full, table, r);
            group.sparks([&](unsigned, unsigned slot, unsigned count) {
                const std::array lit{scene.frame, air, gas.viewOf(gpu, slot), scene.depth.source, gpu.source(image(LIGHT)), gpu.source(gas.sparks(slot))};
                const auto whole = extent(composition.view()); // They leave the box of the gas.
                recorder.draw(fly, few.tables, few.bind(gpu, own(slot), 1, fly, {}, lit), rhi::Vertices{6, count}, {0, 0, whole.width, whole.height});
            });
            recorder.close(scene.target);
        };
        const std::array<const Lent*, 1> loan{&scene.depth};
        recorder.begin("Smoke over the scene");
        recorder.borrow(loan);
        composition.record(begin, end, toDepth, toLayer, toCopy, toScene);
        recorder.give(loan);
        recorder.end();
    }

    // Let go of a view, or of one slot in all of them, or of what all views share.
    void release(unsigned view) {
        for (unsigned slot = 0; slot < volumes; ++slot)
            drop(view * volumes + slot);
        copies.release(view);
    }
    void drop(unsigned own) { few.release(own), full.release(own); }
    void unbind() { few.unbind(), full.unbind(), copies.unbind(); }

  private:
    static constexpr unsigned DEPTH = 0, LIGHT = 1, BEND = 2; // How far the scene is, what the smoke leaves of it, and how heat moves it.
    struct Images {
        std::optional<typename Gpu::Set> held;
        glm::uvec2 size{0};
        bool known = false; // That there was room for one of them.
    };
    [[nodiscard]] static rhi::Fit answer(Images& of) {
        const auto fit = of.held ? of.held->state() : rhi::Fit::yes;
        of.known |= of.held && fit == rhi::Fit::yes;
        return fit == rhi::Fit::later && of.known ? rhi::Fit::yes : fit;
    }
    void grow(Gpu& gpu, Images& of, glm::uvec2 size, auto describe) {
        if (glm::all(glm::lessThanEqual(size, of.size)))
            return;
        size = glm::max(size, of.size);
        if (of.held)
            gpu.idle(), unbind();
        of.held.reset(); // Before the larger ones, so that both never take memory at once.
        of.held.emplace(gpu.request(describe(size), {}));
        of.size = size;
    }

    Kernel distance, march, copy, join, fly;
    Tables few, full, copies; // Of each view and slot: the depth and the sparks, then the march through either gas and the join.
    Images layer, behind;
    Composition composition;
    unsigned volumes = 0;
};

} // namespace engine::gpu::passes::volume
