// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "fog.hpp"
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>

namespace raysynapse::gpu::passes::fog {

// Only the first six without shadow pages.
inline constexpr std::array<rhi::Slot, 10> injectSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform, .block = true}, // Camera constants of the scene.
    {.number = 3, .access = rhi::BindingAccess::sample, .place = 4, .texel = rhi::Texel::exact},
    {.number = 5, .access = rhi::BindingAccess::storageRead, .space = 1},
    {.number = 13, .access = rhi::BindingAccess::uniform, .place = 1, .block = true},
    {15, rhi::BindingAccess::storageWrite},
    {19, rhi::BindingAccess::storageReadWrite, 2}, // Cloud shadow.
    {.number = 7, .access = rhi::BindingAccess::storageRead, .place = 2, .space = 1},
    {.number = 8, .access = rhi::BindingAccess::sample, .place = 3, .texel = rhi::Texel::depth, .shape = rhi::Shape::layers, .space = 1},
    {.number = 9, .access = rhi::BindingAccess::sampler, .place = 1, .compare = true},
    {10, rhi::BindingAccess::sampler, 2},
}};
inline constexpr std::array<rhi::Slot, 4> temporalSlots{{
    {.number = 13, .access = rhi::BindingAccess::uniform, .place = 1, .block = true},
    {14, rhi::BindingAccess::storageRead, 6},
    {16, rhi::BindingAccess::storageRead, 7},
    {17, rhi::BindingAccess::storageWrite, 1},
}};
inline constexpr std::array<rhi::Slot, 3> integrateSlots{{
    {.number = 13, .access = rhi::BindingAccess::uniform, .place = 1, .block = true},
    {18, rhi::BindingAccess::storageRead, 8},
    {19, rhi::BindingAccess::storageReadWrite, 2},
}};

// Quality::fogTile: volumetric fog. Each view keeps two froxel buffers, the lit medium of this frame and of the previous
// one, so render targets do not share the history of the window. The integrated volume that the scene reads belongs to the
// caller and is written again for each view. See shaders/fog-passes.slang and docs/fog.md.
template<rhi::EffectDevice Gpu>
class VolumePass {
    using Source = typename Gpu::Source;
    using Lent = typename Gpu::Lent;
    using Buffer = typename Gpu::Buffer;
    using State = rhi::State;

  public:
    // Borrowed from the view. Pages only if the view has them.
    struct Loans {
        Source frame; // Camera constants.
        Lent lights, normals;
        Source pageTable;
        Lent pageDepth;
        Lent volume; // Has room for froxelBytes() after the header, then the other parts of the air.
        // Scratch space for the samples of this frame until the integration. Otherwise the fog allocates its own.
        std::optional<Lent> samples;
        std::optional<Lent> sky; // Ambient light in 12 bytes, if only the GPU knows it.
        unsigned skyAt = 0;
    };
    // The work of one frame, from prepare() to record().
    struct Work {
        unsigned view, inject, temporal, integrate, write;
        glm::uvec3 grid;
        bool keeping;
    };

    // `prefix` selects the programs with clouds of the open sky and weather, or is empty.
    void create(Gpu& gpu, const typename Gpu::SceneLayout& scene, unsigned count, const std::string& prefix, bool pages,
                unsigned pixels, unsigned depth) {
        tile = pixels, slices = depth, paged = pages;
        const auto lit = std::span(injectSlots).first(pages ? injectSlots.size() : 6);
        const auto program = [&](const char* file, const char* entry, const char* label, std::span<const rhi::Slot> slots) {
            return gpu.kernel({(prefix + file).c_str(), entry, label, slots, 0, rhi::Edge::clamp, rhi::Filter::nearest});
        };
        inject = program(pages ? "fog-pages-inject" : "fog-inject", "injectFog", "Fog lighting", lit);
        temporal = program("fog-temporal", "temporalFog", "Fog history", temporalSlots);
        integrate = program("fog-integrate", "integrateFog", "Fog integration", integrateSlots);
        behind = gpu.backdrop(scene, {"fog-sky-vs", (prefix + "fog-sky-ps").c_str(), "vsFogSky", "psFogSky", "Fog background", true},
                              nullptr);
        injectTables.create(gpu, count, 1, lit, 0);
        temporalTables.create(gpu, count, 2, temporalSlots, 0);
        integrateTables.create(gpu, count, 2, integrateSlots, 0);
        views.resize(count);
    }
    [[nodiscard]] bool ready() const { return !views.empty(); }

    // Bytes of the froxels in the volume of a view, without the header.
    [[nodiscard]] std::uint64_t froxelBytes(glm::uvec2 size) const {
        return detail::fogVolumeBytes(detail::fogGrid(size.x, size.y, tile, slices));
    }

    // Throws if the air of a view exceeds the size of one binding.
    void validate(glm::uvec2 size, std::uint64_t limit, const char* api) const {
        if (ready())
            detail::validateFogStorage(detail::fogGrid(size.x, size.y, tile, slices), limit, api);
    }

    // For a view without fog. Resources that submitted work reads stay alive.
    void disable(unsigned view, Pending& pending) { pending.disable(views.at(view)); }

    // Allocates the buffers and writes the tables of this frame.
    [[nodiscard]] Work prepare(Gpu& gpu, unsigned index, const Wanted& in, const Loans& loans, Pending& pending) {
        auto& view = views.at(index);
        auto plan = fog::prepare(in.medium, in.camera, {view.memory, view.grid, view.frames, view.parity, view.paired, view.stored},
                                 {in.size, tile, slices, in.gain, in.cut, in.ambient, in.parts});
        const auto froxels = [&] { return gpu.buffer({plan.bytes, "Fog froxels"}); };
        if (plan.release) {
            gpu.idle();
            unbind(); // The tables would keep the old buffer alive.
            view.scatter = {};
            view.paired = view.stored = false;
            view.grid = {}; // If the allocation fails, the next call starts again.
        }
        // A view that is drawn once, or cut in every frame, never allocates a history. On its first steady frame the
        // samples of the previous frame can become half of the pair.
        if (plan.reserve) {
            auto first = froxels();
            const bool reuse = loans.samples && rawBytes == plan.bytes;
            auto second = reuse ? std::move(raw) : froxels();
            if (reuse)
                rawBytes = 0;
            view.scatter[0] = std::move(first), view.scatter[1] = std::move(second);
            view.grid = plan.grid;
            view.paired = true, view.stored = false;
        }
        const bool lent = plan.keeping && loans.samples;
        if (!lent && rawBytes < plan.bytes) {
            if (std::exchange(rawBytes, 0))
                gpu.idle(), unbind();
            raw = froxels();
            rawBytes = plan.bytes;
        }
        plan.constants.weather = in.weather;
        if (!view.constants)
            view.constants = gpu.block({sizeof(detail::FogFrame), "Fog constants"});
        const auto constants = gpu.write(*view.constants, std::as_bytes(std::span(&plan.constants, 1)), loans.sky.has_value());
        const auto samples = lent ? loans.samples->source : gpu.source(raw);
        const auto& volume = loans.volume.source;
        Work out{index, 0, 0, 0, plan.write, plan.grid, plan.keeping};
        const std::array lit{loans.frame, loans.normals.source, loans.lights.source, constants, samples, volume,
                             loans.pageTable, loans.pageDepth.source};
        out.inject = injectTables.bind(gpu, index, 0, inject, {}, std::span(lit).first(paged ? lit.size() : 6));
        auto summed = samples;
        if (plan.keeping) {
            summed = gpu.source(view.scatter[plan.write]);
            // Without a history the program does not read this binding, so a buffer written by an earlier step is bound.
            const std::array blended{constants, plan.history ? gpu.source(view.scatter[plan.previous]) : samples, samples, summed};
            out.temporal = temporalTables.bind(gpu, index, plan.write, temporal, {}, blended);
        }
        const std::array column{constants, summed, volume};
        out.integrate = integrateTables.bind(gpu, index, plan.write, integrate, {}, column);
        pending.encoded(view, plan, in.size, in.medium, in.gain);
        return out;
    }

    // Call after the sun map and before the scene, with the same loans.
    void record(typename Gpu::Recorder& recorder, const Work& work, const Loans& loans) {
        using Change = rhi::Change<Gpu>;
        auto& view = views.at(work.view);
        const auto* const lent = work.keeping && loans.samples ? &*loans.samples : nullptr;
        const auto* const current = work.keeping ? &view.scatter[work.write] : nullptr;
        const auto samples = [&](State from, State to) {
            return lent ? Change{.from = from, .to = to, .lent = lent} : Change{.buffer = &raw, .from = from, .to = to};
        };
        if (loans.sky)
            recorder.patch(*view.constants, offsetof(detail::FogFrame, ambient), *loans.sky, loans.skyAt, 12);
        std::array<const Lent*, 5> list{&loans.lights, &loans.normals, &loans.volume};
        std::size_t count = 3;
        if (paged)
            list[count++] = &loans.pageDepth;
        if (lent)
            list[count++] = lent;
        const auto lends = std::span(list).first(count);
        recorder.borrow(lends);
        recorder.begin("Fog");
        const std::array open{Change{.buffer = current, .from = State::none, .to = State::write}, samples(State::none, State::write)};
        recorder.order(std::span(open).subspan(current ? 0 : 1, (current ? 1 : 0) + (lent ? 0 : 1)));
        fog::encode(work.grid, work.keeping,
            [&](glm::uvec3 n) {
                recorder.dispatch(inject, injectTables.tables, work.inject, {n.x, n.y, n.z});
                const std::array lit{samples(State::write, State::read)};
                recorder.order(lit);
            },
            [&](glm::uvec3 n) {
                recorder.dispatch(temporal, temporalTables.tables, work.temporal, {n.x, n.y, n.z});
                // All reads of the samples, including neighbours, are complete before the integration.
                const std::array blended{Change{.buffer = current, .from = State::write, .to = State::read}, samples(State::read, State::write)};
                recorder.order(std::span(blended).first(lent ? 2 : 1));
            },
            [&](glm::uvec3 n) {
                recorder.again(loans.volume); // The first step read its header.
                recorder.dispatch(integrate, integrateTables.tables, work.integrate, {n.x, n.y, n.z});
            });
        recorder.end();
        recorder.give(lends);
    }

    // The fog in front of the background, which has no surface to apply it. Call after the opaque draws, where the scene reads
    // the volume.
    void background(typename Gpu::Scene&& scene, bool reversed) const { scene.draw(behind, reversed); }

    // Call when the light buffer or the air volume is replaced.
    void unbind() { injectTables.unbind(), temporalTables.unbind(), integrateTables.unbind(); }
    // No submitted work may be reading the buffers of the view.
    void release(unsigned index) {
        views.at(index) = {};
        injectTables.release(index), temporalTables.release(index), integrateTables.release(index);
    }

  private:
    struct View : fog::State {
        std::array<Buffer, 2> scatter;
        std::optional<typename Gpu::Block> constants;
        glm::uvec3 grid{0}; // Size of the two buffers.
        bool paired = false;
    };
    typename Gpu::Kernel inject, temporal, integrate;
    typename Gpu::Backdrop behind;
    rhi::LiveTables<Gpu> injectTables, temporalTables, integrateTables;
    std::vector<View> views;
    Buffer raw; // Samples of a frame, shared by all views.
    std::uint64_t rawBytes = 0;
    unsigned tile = 0, slices = 0;
    bool paged = false;
};

} // namespace raysynapse::gpu::passes::fog
