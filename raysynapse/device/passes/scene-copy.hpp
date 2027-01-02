// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "transparency.hpp"
#include <array>
#include <bit>
#include <optional>
#include <vector>

namespace raysynapse::gpu::passes::transparency {

// The sample count of the camera images is part of the binding.
template<bool four>
inline constexpr auto cameraTexel = four ? rhi::Texel::exact : rhi::Texel::filtered;
template<bool four>
inline constexpr std::array<rhi::Slot, 3> copySlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 1, .access = rhi::BindingAccess::sample, .place = 1, .texel = cameraTexel<four>, .multisampled = four},
    {.number = 3, .access = rhi::BindingAccess::sample, .place = 2, .texel = cameraTexel<four>, .multisampled = four},
}};
template<bool four>
inline constexpr std::array<rhi::Slot, 2> distanceSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {.number = 1, .access = rhi::BindingAccess::sample, .place = 1, .texel = rhi::Texel::exact, .multisampled = four},
}};
inline constexpr std::array<rhi::Slot, 2> levelSlots{{
    {.number = 1, .access = rhi::BindingAccess::sample, .place = 1},
    {.number = 2, .access = rhi::BindingAccess::uniform, .place = 1},
}};

// A copy of the solid scene for glass and for shaders that read the background, with Quality::lobes or a host shader of
// that kind. Created between the solid surfaces of a view and the draws that read it. See shaders/lobes-mip.slang and
// shaders/behind-depth.slang.
template<rhi::EffectDevice Gpu>
class SceneCopy {
  public:
    struct Picture {
        typename Gpu::Image colour;   // Light, over the clear colour. Each mip level averages the previous one.
        typename Gpu::Image distance; // View-space depth, only for background readers.
        rhi::Extent size{};
        unsigned levels = 0;
        [[nodiscard]] explicit operator bool() const { return levels != 0; }
    };
    // Borrowed from the scene: its constants and the images of its camera pass.
    struct Loans {
        typename Gpu::Source frame;
        typename Gpu::Lent colour, motion, depth;
        // With reflections, the target of the next resolve holds the motion of the copied surfaces until then.
        std::optional<typename Gpu::Lent> travel{};
        typename Gpu::Target beside{}; // The same image.
    };

    // Creates the programs for a camera with this sample count. `pair` copies the motion together with the light, and
    // `apart` separately, into an image of another size.
    void add(Gpu& gpu, unsigned slots, unsigned samples, bool pair, bool apart, bool behind) {
        using enum rhi::Format;
        const bool four = samples > 1;
        rhi::ScreenDesc desc{.vertex = "lobes-mip-vs", .vertexEntry = "vsMip", .label = label, .target = rgba16f,
                             .later = true, .needed = true};
        const auto program = [&](const char* pixel, const char* entry) {
            desc.pixel = pixel, desc.pixelEntry = entry;
            return gpu.screen(desc);
        };
        Kind made;
        desc.slots = four ? std::span<const rhi::Slot>(copySlots<true>) : copySlots<false>;
        made.copy = program(four ? "lobes-copy-ms-ps" : "lobes-copy-ps", "psCopy");
        if (apart)
            made.motion = program(four ? "lobes-motion-ms-ps" : "lobes-motion-ps", "psMotion");
        desc.second = rgba16f;
        if (pair)
            made.pair = program(four ? "lobes-pair-ms-ps" : "lobes-pair-ps", "psCopyMotion");
        desc.second = none;
        if (behind) {
            desc.slots = four ? std::span<const rhi::Slot>(distanceSlots<true>) : distanceSlots<false>;
            desc.target = rg16f;
            made.distance = program(four ? "behind-depth-ms-ps" : "behind-depth-ps", "psBehind");
        }
        kinds[four] = std::move(made);
        paired |= pair;
        if (!views.empty())
            return;
        desc.slots = levelSlots, desc.target = rgba16f, desc.constantBytes = sizeof(Limit);
        reduce = program("lobes-mip-ps", "psMip");
        views.resize(slots);
    }

    [[nodiscard]] bool ready() const { return !views.empty(); }
    // Whether the motion can be copied together with the light.
    [[nodiscard]] bool pairs() const { return paired; }

    [[nodiscard]] static Picture picture(Gpu& gpu, rhi::Extent size, bool behind) {
        Picture made{.size = size, .levels = unsigned(std::bit_width((std::max)(size.width, size.height)))};
        made.colour = gpu.image({size, rhi::Format::rgba16f, "Picture behind glass", made.levels, true});
        if (behind)
            made.distance = gpu.image({size, rhi::Format::rg16f, "Distance of the solid scene", 1, true});
        return made;
    }
    [[nodiscard]] static std::uint64_t bytes(rhi::Extent size, bool behind) {
        std::uint64_t texels = 0;
        for (unsigned i = 0; (std::max)(size.width, size.height) >> i; ++i)
            texels += std::uint64_t((std::max)(1u, size.width >> i)) * (std::max)(1u, size.height >> i);
        return texels * rhi::texelBytes(rhi::Format::rgba16f) +
               (behind ? std::uint64_t(size.width) * size.height * rhi::texelBytes(rhi::Format::rg16f) : 0);
    }

    // Call outside of the scene pass. The mip chain has to be allocated for this picture size.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned view, unsigned samples, const Picture& picture,
                const Pyramid& chain, const Loans& lent, bool distance) {
        if (chain.paired && !lent.travel)
            throw std::invalid_argument("A scene copy has nowhere to keep its motion");
        const auto& kind = kinds[samples > 1];
        auto& tables = views.at(view);
        if (!tables.ready())
            tables.create(gpu, 1, STEPS, every, sizeof(Limit));
        const auto draw = [&](unsigned step, const typename Gpu::Kernel& program, std::span<const typename Gpu::Source> sources,
                              const typename Gpu::Target& target, rhi::Extent size, std::span<const std::byte> constants = {}) {
            const auto table = tables.bind(gpu, 0, step, program, constants, sources);
            recorder.draw(program, tables.tables, table, target, {0, 0, size.width, size.height});
        };
        const std::array<const typename Gpu::Lent*, 3> images{&lent.colour, &lent.motion, lent.travel ? &*lent.travel : nullptr};
        const auto loans = std::span(images).first(lent.travel ? 3 : 2);
        const std::array scene{lent.frame, lent.colour.source, lent.motion.source};
        recorder.borrow(loans);
        recorder.begin(label);
        if (lent.travel && !chain.paired)
            draw(MOTION, kind.motion, scene, lent.beside, chain.viewport);
        chain.record([&](const Level& next) {
            const auto i = next.index;
            if (next.paired)
                return draw(i, kind.pair, scene, gpu.target(picture.colour, i, lent.beside), next.extent);
            if (!i)
                return draw(i, kind.copy, scene, gpu.target(picture.colour, i), next.extent);
            const Limit limit{next.last};
            draw(i, reduce, std::array{gpu.source(picture.colour, i - 1)}, gpu.target(picture.colour, i), next.extent,
                 std::as_bytes(std::span(limit)));
        });
        recorder.give(loans);
        if (distance) {
            const std::array depth{&lent.depth};
            recorder.borrow(depth);
            draw(DISTANCE, kind.distance, std::array{lent.frame, lent.depth.source}, gpu.target(picture.distance), chain.viewport);
            recorder.give(depth);
        }
        recorder.end();
    }
    void unbind() { // Call when the images are replaced.
        for (auto& tables : views)
            tables.unbind();
    }
    void release(unsigned view) {
        if (view < views.size())
            views[view] = {};
    }

  private:
    using Limit = std::array<std::uint32_t, 4>; // The last texel that the previous level contains, then padding.
    static constexpr const char* label = "Opaque copy";
    static constexpr unsigned LEVELS = 17, DISTANCE = LEVELS, MOTION = LEVELS + 1, STEPS = LEVELS + 2;
    static constexpr std::array every{copySlots<true>[0], copySlots<true>[1], copySlots<true>[2], levelSlots[1]};
    struct Kind {
        typename Gpu::Kernel copy, pair, motion, distance;
    };
    std::array<Kind, 2> kinds; // For one sample, then for four.
    typename Gpu::Kernel reduce;
    bool paired = false;
    std::vector<rhi::LiveTables<Gpu>> views; // Created when a view first copies.
};

} // namespace raysynapse::gpu::passes::transparency
