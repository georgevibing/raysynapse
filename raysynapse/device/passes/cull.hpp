// SPDX-License-Identifier: MIT
#pragma once

#include "../cull.hpp"
#include "../rhi/effects.hpp"
#include "../../render/console.hpp"
#include <array>
#include <optional>
#include <string>

namespace raysynapse::gpu::passes {

// Bounds follow animation, while index ranges stay tied to uploaded geometry.
// The CPU route uses the very same table as the indirect command generator.
class Cull {
  public:
    struct Buffers {
        std::uint64_t bounds, commands, arguments;
    };
    struct Dispatch {
        cull::Params params;
        std::uint32_t groups;
        std::size_t boundsBytes, commandBytes, argumentBytes;
    };

    template<class Warn>
    bool prepare(std::span<const render::Draw> source, std::span<const render::Draw> uploaded,
                 std::span<const unsigned> ids, std::uint32_t firstSkinned, std::size_t capacity,
                 bool instanceRuns, bool available, Warn warn) {
        if (source.size() != capacity || uploaded.size() != capacity)
            throw std::invalid_argument("Rebuild the device after scene topology changes");
        if (cull::refresh(source, firstSkinned, table))
            ++revision;
        if (!available) {
            plan.commands.clear();
            plan.runs.clear();
            return false;
        }
        if (plan.build(uploaded, ids, instanceRuns, capacity))
            return true;
        if (!warned) {
            warn();
            warned = true;
        }
        return false;
    }

    std::span<const unsigned> survivors(const glm::mat4& vp, std::span<const render::Instance> instances,
                                        std::span<const unsigned> ids) {
        cull::filter(vp, instances, table, ids, kept);
        return kept;
    }

    // Validate all input slices and the exact generated prefix before the
    // first host write. The forward batch checks the shared instance binding.
    [[nodiscard]] Dispatch dispatch(const glm::mat4& vp, std::uint32_t layout, std::size_t instances,
                                    Buffers room) const {
        const auto count = plan.commands.size();
        const auto params = cull::params(vp, count, layout, instances);
        const auto bounds = table.size() * sizeof(cull::Bounds);
        const auto commands = count * sizeof(cull::Command);
        const auto args = count * params.info.y * sizeof(std::uint32_t);
        if (instances != table.size() || !rhi::ByteRange{0, bounds}.fits(room.bounds) ||
            (count && (!rhi::ByteRange{0, commands}.fits(room.commands) || !rhi::ByteRange{0, args}.fits(room.arguments))))
            throw std::invalid_argument("Culling buffers too small");
        return {params, cull::groups(count), bounds, commands, args};
    }

    cull::Plan plan;
    std::vector<cull::Bounds> table;
    std::uint64_t revision = 0;

  private:
    std::vector<unsigned> kept;
    bool warned = false;
};

inline constexpr std::array cullSlots{rhi::Slot{0, rhi::BindingAccess::uniform, 0}, rhi::Slot{1, rhi::BindingAccess::storageRead, 0},
                                      rhi::Slot{2, rhi::BindingAccess::storageRead, 1}, rhi::Slot{3, rhi::BindingAccess::storageRead, 2},
                                      rhi::Slot{4, rhi::BindingAccess::storageWrite, 0}};

// GPU frustum culling for the window of a forward device. One dispatch writes the instance counts for the draws of all
// opaque surfaces, and the backend then draws with `arguments`. See shaders/cull.slang and docs/culling.md.
template<rhi::EffectDevice Gpu>
class CullPass {
  public:
    // `ids`: how a draw gets its object index, cull::ROOT_ID or cull::FIRST_INSTANCE_ID. If the GPU does not support this,
    // or there is nothing to cull, the CPU makes the same selection.
    void create(Gpu& gpu, const render::Scene& from, std::uint32_t ids, const cull::Limits& limits) {
        const auto draws = from.draws.size();
        const char* const why = cull::obstacle(draws, limits);
        if (!why) {
            room = {draws * sizeof(cull::Bounds), draws * sizeof(cull::Command), draws * stride(ids)};
            bounds = gpu.buffer({.bytes = room.bounds, .label = "Cull bounds"});
            commands = gpu.buffer({.bytes = room.commands, .label = "Cull commands", .written = true});
            counts = gpu.buffer({.bytes = room.arguments, .label = "Culled draw arguments", .indirect = true});
            program = gpu.kernel({.file = "cull", .entry = "cullMain", .label = "Cull", .slots = cullSlots, .constantBytes = constantBytes});
            tables.create(gpu, 1, 1, cullSlots, constantBytes);
        }
        if (why && draws)
            render::writeLog(render::LogLevel::warning, "Culling", std::string("Culling runs on the CPU. ") + why);
        layout = ids, scene = &from, obstacle = why ? why : "";
    }
    [[nodiscard]] static constexpr unsigned stride(std::uint32_t ids) {
        return ids == cull::ROOT_ID ? sizeof(cull::RootIndexed) : sizeof(cull::Indexed);
    }
    [[nodiscard]] bool enabled() const { return scene != nullptr; }
    // Why the CPU selects the objects. Empty if the GPU does.
    [[nodiscard]] const char* reason() const { return obstacle; }
    // Indirect arguments of the draws. Null if the CPU selects.
    [[nodiscard]] const typename Gpu::Buffer* arguments() const { return counts ? &*counts : nullptr; }
    [[nodiscard]] std::uint64_t argumentBytes() const { return room.arguments; }
    [[nodiscard]] const cull::Plan& selected() const { return selection.plan; }

    // Call before recording, so that a rejected packet leaves the frame unchanged. Returns false if this frame draws the
    // visible objects with direct draws instead.
    bool prepare(std::span<const render::Draw> uploaded, std::span<const unsigned> opaque, std::uint32_t firstSkinned, bool runs) {
        if (!enabled())
            throw std::logic_error("Enable Config::gpuCulling for gpuDriven frames");
        return selection.prepare(scene->draws, uploaded, opaque, firstSkinned, scene->draws.size(), runs, counts.has_value(), [] {
            render::writeLog(render::LogLevel::warning, "Culling", "GPU culling capacity exceeded. Culling this frame on the host");
        });
    }
    std::span<const unsigned> survivors(const glm::mat4& viewProjection, std::span<const render::Instance> instances,
                                        std::span<const unsigned> opaque) {
        return selection.survivors(viewProjection, instances, opaque);
    }

    // Call once the frame has its slot.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, const glm::mat4& viewProjection, const typename Gpu::Source& instances,
                std::size_t count) {
        const auto work = selection.dispatch(viewProjection, layout, count, room);
        if (!work.groups)
            return;
        if (sent != selection.revision) {
            const rhi::Piece<Gpu> all{.bytes = std::as_bytes(std::span(selection.table))};
            recorder.load(gpu, *bounds, std::span(&all, 1));
        }
        next = selection.revision;
        gpu.write(*commands, 0, std::as_bytes(std::span(selection.plan.commands)));
        const auto index = tables.bind(gpu, 0, 0, *program, std::as_bytes(std::span(&work.params, 1)).first(constantBytes),
                                       std::array{instances, gpu.source(*bounds), gpu.source(*commands), gpu.source(*counts)});
        recorder.begin("Cull");
        recorder.order(std::array{rhi::Change<Gpu>{.buffer = &*counts, .from = rhi::State::none, .to = rhi::State::write}});
        recorder.dispatch(*program, tables.tables, index, {work.groups});
        recorder.order(std::array{rhi::Change<Gpu>{.buffer = &*counts, .from = rhi::State::write, .to = rhi::State::arguments}});
        recorder.end();
    }
    // Call after a recorded frame was submitted. Otherwise the bounds are uploaded again.
    void submitted() { sent = next; }

  private:
    static constexpr unsigned constantBytes = offsetof(cull::Params, padding);
    Cull selection;
    Cull::Buffers room{};
    std::optional<typename Gpu::Kernel> program;
    std::optional<typename Gpu::Buffer> bounds, commands, counts;
    rhi::LiveTables<Gpu> tables;
    std::uint64_t sent = 0, next = 0; // Revision of the bounds in the last submitted frame, and in this one.
    std::uint32_t layout = 0;
    const render::Scene* scene = nullptr;
    const char* obstacle = "";
};

} // namespace raysynapse::gpu::passes
