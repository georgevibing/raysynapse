// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "lighting.hpp"
#include <array>

namespace raysynapse::gpu::passes::lighting {

// The sample count of the depth image is part of the binding.
template<bool four>
inline constexpr std::array<rhi::Slot, 4> pointSlots{{
    {0, rhi::BindingAccess::uniform},
    {.number = 1, .access = rhi::BindingAccess::sample, .texel = rhi::Texel::exact, .multisampled = four},
    {3, rhi::BindingAccess::storageReadWrite}, // The light buffer, from which the camera reads the points.
    {7, rhi::BindingAccess::sampler},
}};

// Lighting at sparse screen-space points, for smooth probe light, ambient occlusion or both. Compute passes between the
// depth and the colour of a view. Disabled terms have no cost. See shaders/light-points.slang.
template<rhi::EffectDevice Gpu>
class PointPass {
  public:
    // Creates the programs for a camera with this sample count, for the terms that the pipeline reserves.
    void add(Gpu& gpu, unsigned views, unsigned samples, bool probes, bool occlusion) {
        const bool four = samples > 1;
        const std::span<const rhi::Slot> slots = four ? pointSlots<true> : pointSlots<false>;
        constexpr auto bytes = unsigned(sizeof(detail::PointFrame));
        if (!tables.ready())
            tables.create(gpu, views, 1, slots, bytes);
        const auto program = [&](const char* file) {
            return gpu.kernel({file, "pointPass", "Light points", slots, bytes, rhi::Edge::clamp, rhi::Filter::nearest});
        };
        Kind made;
        made.place = program(four ? "point-place4" : "point-place");
        if (probes)
            made.probes = program(four ? "point-probes4" : "point-probes");
        if (occlusion) {
            made.shade = program(four ? "point-shade4" : "point-shade");
            made.smooth = program("point-smooth");
        }
        made.ready = true;
        kinds[four] = std::move(made);
    }
    [[nodiscard]] bool ready(unsigned samples) const { return kinds[samples > 1].ready; }

    // Call after the depth draws of the view.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned view, unsigned samples, const typename Gpu::Lent& depth,
                const typename Gpu::Lent& light, const detail::PointFrame& frame, const PointDraws& draws) {
        const auto& kind = kinds[samples > 1];
        const std::array sources{depth.source, light.source};
        const auto table = tables.bind(gpu, view, 0, kind.place, std::as_bytes(std::span(&frame, 1)), sources);
        const std::array loans{&depth, &light};
        recorder.borrow(loans);
        recorder.begin("Light points");
        // Each step reads the output of the previous one. The second layer has its own groups.
        draws.record(kind.place, kind.probes, kind.shade, kind.smooth,
                     [&](const auto& program, glm::uvec2 groups, unsigned layers, bool after) {
                         if (after)
                             recorder.again(light);
                         recorder.dispatch(program, tables.tables, table, {groups.x, groups.y, layers});
                     });
        recorder.end();
        recorder.give(loans);
    }
    void release(unsigned view) { tables.release(view); }
    void unbind() { tables.unbind(); } // Call when the light buffer is replaced.

  private:
    struct Kind {
        typename Gpu::Kernel place, probes, shade, smooth;
        bool ready = false;
    };
    std::array<Kind, 2> kinds; // For one sample, then for four.
    rhi::LiveTables<Gpu> tables;
};

} // namespace raysynapse::gpu::passes::lighting
