// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "lighting.hpp"
#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <utility>

namespace raysynapse::gpu::passes::lighting {

// Every step binds the view constants and the light buffer. Steps that shade ray hits also bind the sun transmittance of
// the clouds. The last three are for hardware rays.
inline constexpr std::array<rhi::Slot, 6> bounceSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
    {1, rhi::BindingAccess::storageReadWrite},
    {2, rhi::BindingAccess::storageRead, 1},
    {3, rhi::BindingAccess::storageRead, 0}, // The scene, its vertices and its indices.
    {4, rhi::BindingAccess::storageRead, 2},
    {5, rhi::BindingAccess::storageRead, 3},
}};

// Quality::diffuseGrid: indirect diffuse light with one or more bounces. All views share the light buffer, which holds the
// probes and the surface grid. See shaders/diffuse.slang and docs/indirect-light.md.
template<rhi::EffectDevice Gpu>
class BouncePass {
    using Bound = typename Gpu::Source;
    using Kernel = typename Gpu::Kernel;

  public:
    struct Loans {
        Bound frame; // View constants.
        typename Gpu::Lent light;
        Bound clouds{};                 // For programs that support clouds.
        std::span<const Bound> scene{}; // For hardware rays, three buffers. Otherwise the triangles in the light buffer are used.
    };

    // `prefix` selects the programs that shade ray hits. `clouds`: they read the clouds of an open sky.
    void create(Gpu& gpu, std::string prefix, bool clouds) {
        air = std::move(prefix), shaded = clouds;
        kernels[field] = make(gpu, field); // Created in advance, because compiling this large program would delay a switch to probes.
        tables.create(gpu, 1, 2, std::span(bounceSlots).first(3), 0);
    }
    [[nodiscard]] bool ready() const { return tables.ready(); }
    // Creates the other programs for the probes, or those for the surface grid. Repeated calls have no effect.
    void add(Gpu& gpu, bool probes) {
        auto& there = probes ? probing : surface;
        if (there)
            return;
        if (probes)
            kernels[snapshot] = make(gpu, snapshot);
        else
            for (const auto one : {seed, step, back, filter, wide})
                kernels[one] = make(gpu, one);
        there = true;
    }
    // The hardware ray version of the first step, if the API has one.
    void addTraced(Gpu& gpu, bool probes) {
        if (tracing[probes])
            return;
        if (!tracedTables.ready())
            tracedTables.create(gpu, 1, 1, bounceSlots, 0);
        traced[probes] = gpu.kernel({.file = (air + (probes ? "diffuse-field-trace" : "diffuse-trace")).c_str(),
                                     .entry = programs[probes ? field : seed].entry, .label = "Bounce light", .slots = bounceSlots});
        tracing[probes] = true;
    }

    // Forgets the resources of the last solves, or only the scene for hardware rays. Submitted work must not be reading
    // them.
    void unbind() { tables.unbind(), releaseScene(); }
    void releaseScene() { tracedTables.unbind(); }

    // Call after the uploads to the light buffer. Returns the number of scratch bytes used after the grid.
    std::uint64_t record(Gpu& gpu, typename Gpu::Recorder& recorder, const Loans& in, const Bounce& all) {
        const bool probes = all.scratch() != 0, hardware = !in.scene.empty();
        const auto work = all.traced(hardware);
        std::array<Bound, 6> bound{};
        bound[0] = in.frame, bound[1] = in.light.source, bound[2] = in.clouds;
        std::ranges::copy(in.scene, bound.begin() + 3);
        if (hardware && bound[2] == Bound{})
            bound[2] = in.scene[1]; // Their table has a slot for the clouds even if the program does not read them.
        unsigned plain = 0, rays = 0;
        bool begun = false;
        const typename Gpu::Lent* const loans[]{&in.light};
        constexpr std::array<lighting::Kernel, lighting::count> steps{seed, step, back, filter, wide, field, snapshot};
        const auto used = work.record(steps, false, [&](lighting::Kernel one, unsigned groups, bool after) {
            if (after)
                recorder.again(in.light);
            else {
                plain = tables.bind(gpu, 0, 0, kernels[probes ? snapshot : step], {}, std::span(bound).first(2));
                rays = hardware ? tracedTables.bind(gpu, 0, 0, traced[probes], {}, bound)
                                : tables.bind(gpu, 0, 1, kernels[probes ? field : seed], {}, std::span(bound).first(lit().size()));
                recorder.borrow(loans);
                recorder.begin("Bounce light");
            }
            if (hardware && programs[one].clouds)
                recorder.dispatch(traced[probes], tracedTables.tables, rays, {groups, 1, 1});
            else
                recorder.dispatch(kernels[one], tables.tables, programs[one].clouds ? rays : plain, {groups, 1, 1});
            begun = true;
        });
        if (begun) {
            recorder.end();
            recorder.give(loans);
        }
        return used;
    }

  private:
    [[nodiscard]] std::span<const rhi::Slot> lit() const { return std::span(bounceSlots).first(shaded ? 3 : 2); }
    [[nodiscard]] Kernel make(Gpu& gpu, lighting::Kernel one) const {
        const auto file = (programs[one].clouds ? air : "") + programs[one].name;
        return gpu.kernel({.file = file.c_str(), .entry = programs[one].entry, .label = "Bounce light", .slots = programs[one].clouds ? lit() : lit().first(2)});
    }

    std::string air;
    bool shaded = false, probing = false, surface = false;
    std::array<bool, 2> tracing{};
    std::array<Kernel, lighting::count> kernels;
    std::array<Kernel, 2> traced; // For the surface grid, then for the probes.
    rhi::LiveTables<Gpu> tables, tracedTables;
};

} // namespace raysynapse::gpu::passes::lighting
