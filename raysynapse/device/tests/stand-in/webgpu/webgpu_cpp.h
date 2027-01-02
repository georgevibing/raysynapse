// SPDX-License-Identifier: MIT
#pragma once

#include "../../passes/draw-lists.hpp"
#include <cstdint>

// The part of the browser's header that a recorder of draws uses, for a test without a browser. It counts the calls and
// refuses a draw whose state does not fit.
namespace wgpu {
struct Handle {
    std::uint64_t id = 0;
    [[nodiscard]] std::uint64_t Get() const { return id; }
};
struct Buffer : Handle {};
struct BindGroup : Handle {};
struct RenderPipeline : Handle {};
enum class IndexFormat { Uint32 };
enum Known : std::uint64_t { vertices = 1, triangles, numbers, baked, expected, counted, tested, collected, gathered, corners, ahead };

struct RenderPassEncoder {
    struct State {
        raysynapse::gpu::test::Calls calls;
        unsigned meshes = 0; // Vertex buffers without the numbers.
        std::uint64_t program = 0, indices = 0, streams[3]{}, offset = 0, groups[4]{};
        unsigned commands = 0;
    };
    const raysynapse::gpu::test::DrawLists& lists;
    const raysynapse::gpu::hidden::Plan& plan = lists.plan;
    mutable State now{};
    bool dressed = false; // The programs read something beside the maps.

    void SetPipeline(const RenderPipeline& next) const { now.program = next.id, ++now.calls.programs; }
    void SetBindGroup(unsigned index, const BindGroup& next) const { now.groups[index] = next.id, ++(index == 2 ? now.calls.beside : now.calls.tables); }
    void SetVertexBuffer(unsigned slot, const Buffer& next, std::uint64_t offset = 0, std::uint64_t = ~0ull) const {
        now.streams[slot] = next.id;
        if (slot == 1)
            now.offset = offset, ++now.calls.numbers;
        else
            ++now.meshes;
    }
    void SetIndexBuffer(const Buffer& next, IndexFormat) const { now.indices = next.id, ++now.calls.indices; }
    void DrawIndexed(unsigned count, unsigned copies, unsigned first, int, unsigned base) const {
        using raysynapse::gpu::test::require;
        require(count == 300 && first % 300 == 0, "Other triangles");
        require(now.streams[1] == numbers || (now.streams[1] == expected && base + copies <= plan.list.size()),
                "A draw takes the wrong numbers");
        ready(now.streams[1] == numbers ? base : plan.list[base], false);
        ++now.calls.draws;
    }
    void DrawIndexedIndirect(const Buffer& arguments, std::uint64_t offset) const {
        using raysynapse::gpu::test::require;
        const bool tests = arguments.id == tested;
        if (arguments.id == ahead) { // Commands that name their first copy.
            require(offset == 20ull * now.commands++ && !now.streams[1], "A command was left out or drawn twice");
            require(now.program && now.groups[1] && now.indices == triangles && now.streams[0] == vertices, "A command without its state");
            ++now.calls.indirect;
            return;
        }
        if (tests) {
            const auto& asked = plan.commands.at(now.commands);
            ready(asked.first, false);
            require(now.streams[1] == counted && now.offset == 4ull * asked.region, "A counted draw takes the wrong numbers");
            require(offset == 20ull * now.commands++, "A command was left out or drawn twice");
        } else
            ready(lists.stands(offset), arguments.id == gathered);
        ++now.calls.indirect;
    }
    void ready(unsigned drawn, bool collects) const {
        using raysynapse::gpu::test::require;
        lists.fits(drawn, now.program, now.groups[1], collects);
        if (dressed)
            lists.fitsBeside(drawn, now.groups[2]);
        require(now.indices == (collects ? collected : triangles), "The wrong triangles are bound");
        require(collects ? now.groups[3] == corners : now.streams[0] == vertices && now.streams[2] == baked,
                "The corners of the triangles are not bound");
    }
    void done() const { raysynapse::gpu::test::require(now.commands == plan.commands.size(), "A counted draw was left out"); }
};
} // namespace wgpu
