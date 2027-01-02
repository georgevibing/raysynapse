// SPDX-License-Identifier: MIT
#pragma once

#include "../../render/bend.hpp"
#include "../rhi/effects.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

namespace raysynapse::gpu::passes::deform {

// The dispatch of one bend, and its destination in a vertex buffer of `destination` bytes.
struct Bend {
    static constexpr std::uint64_t VERTEX = sizeof(render::Vertex);
    unsigned groups;
    rhi::CopyRegion copy;
    Bend(const render::BendProfile& job, std::size_t source, std::size_t scratch,
         std::uint64_t offset, std::uint64_t destination)
        : groups(job.groups(source, scratch)), copy{job.outputBase * VERTEX, offset, job.count * VERTEX} {
        if (offset % VERTEX || !copy.fits(scratch * VERTEX, destination))
            throw std::invalid_argument("Invalid bend target");
    }
};

inline constexpr std::array<rhi::Slot, 3> bendSlots{{
    {.number = 0, .access = rhi::BindingAccess::uniform},
    {.number = 1, .access = rhi::BindingAccess::storageRead},
    {.number = 2, .access = rhi::BindingAccess::storageWrite},
}};

struct BendOptions {
    unsigned slots = 1; // Each slot has the constants of one range for every frame in flight.
    std::uint64_t binding = UINT64_MAX; // Largest buffer range that a program can bind, in bytes.
    std::uint64_t groups = UINT16_MAX;  // Largest number of groups in one dispatch.
};

// Bends ranges of a fixed pose about a collar and copies them into a vertex buffer. Used by Quality::computeBend and by a
// host's BendPass. Program: shaders/bend.slang.
template<rhi::EffectDevice Gpu>
class BendPass {
  public:
    // `most`: largest number of vertices of a range.
    void create(Gpu& gpu, std::span<const render::Vertex> pose, std::size_t most, const BendOptions& options) {
        if (vertices || !most || pose.empty() || pose.size() > UINT32_MAX || !options.slots)
            throw std::invalid_argument("Invalid bend allocation");
        if (pose.size_bytes() > options.binding || most > options.binding / Bend::VERTEX || most > options.groups * 128)
            throw std::invalid_argument("A bend of " + std::to_string(most) + " of " + std::to_string(pose.size()) + " vertices exceeds what this device binds");
        kernel.emplace(gpu.kernel({.file = "bend", .entry = "bendVertices", .label = LABEL, .slots = bendSlots, .constantBytes = sizeof(render::BendProfile)}));
        source = gpu.buffer({.bytes = pose.size_bytes(), .label = "Bend bind vertices"});
        result = gpu.buffer({.bytes = most * Bend::VERTEX, .label = "Bend result"});
        const rhi::Piece<Gpu> all{.bytes = std::as_bytes(pose)};
        gpu.load(source, std::span(&all, 1), "Bend bind vertices");
        tables.create(gpu, options.slots, 1, bendSlots, sizeof(render::BendProfile));
        vertices = pose.size(), capacity = most;
    }
    // Validates a range before recording. Its destination is `offset` in a vertex buffer of `size` bytes.
    void prepare(Gpu& gpu, unsigned slot, const render::BendProfile& job, std::uint64_t offset, std::uint64_t size) {
        work.reset();
        const Bend next(job, vertices, capacity, offset, size);
        table = tables.bind(gpu, slot, 0, *kernel, std::as_bytes(std::span(&job, 1)), std::array{gpu.source(source), gpu.source(result)});
        work = next;
    }
    // `to` is that vertex buffer. Its owner synchronizes the readers. `again`: follows another range in the same list.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, const typename Gpu::Lent& to, bool again = false) {
        if (!work)
            throw std::logic_error("Stale or unordered bend recording");
        using enum rhi::State;
        const auto change = [&](rhi::State from, rhi::State into) { return rhi::Change<Gpu>{.buffer = &result, .from = from, .to = into}; };
        const typename Gpu::Lent* const loan[] = {&to};
        recorder.begin(LABEL);
        recorder.order(std::array{change(again ? read : none, write)});
        recorder.dispatch(*kernel, tables.tables, table, rhi::Groups{work->groups});
        recorder.order(std::array{change(write, read)});
        recorder.borrow(loan);
        recorder.copy(gpu.source(result), to, std::span(&work->copy, 1));
        recorder.give(loan);
        recorder.end();
        work.reset();
    }

  private:
    static constexpr const char* LABEL = "Bend";
    std::optional<typename Gpu::Kernel> kernel;
    typename Gpu::Buffer source, result;
    rhi::LiveTables<Gpu> tables;
    std::size_t vertices = 0, capacity = 0;
    std::optional<Bend> work; // Set until it is recorded.
    unsigned table = 0;
};

} // namespace raysynapse::gpu::passes::deform
