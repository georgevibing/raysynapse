// SPDX-License-Identifier: MIT
#pragma once

#include "../../cull.hpp"
#include "../../hidden.hpp"
#include "../../rhi/draws.hpp"
#include <stdexcept>
#include <vector>

// Records what the loop over a scene asks for, and refuses what a graphics card would only show as a wrong picture. The
// tests of the adapters refuse what goes wrong below that: triangles or numbers that are not bound.
namespace raysynapse::gpu::test {

class RecordedDraws {
  public:
    struct Program {
        int id = 0, layout = 0; // No program has the number 0.
        bool collects = false;  // Draws collected triangles.
        bool operator==(const Program&) const = default;
    };
    struct Table {
        int id = 0, layout = 0;
    };
    enum class Kind { program, table, scene, expected, counted, gathered, end };
    struct Call {
        Kind kind;
        std::uint64_t what = 0; // The program, the table, the first object, the command or its byte.
        unsigned copies = 0;
        bool operator==(const Call&) const = default;
    };
    std::vector<Call> calls;

    explicit RecordedDraws(const hidden::Plan* tests = nullptr, std::uint64_t collected = 0) : plan(tests), bytes(collected) {}
    explicit RecordedDraws(const cull::Plan& ahead) : plan(nullptr), named(&ahead), bytes(0) {}

    bool program(const Program& next) {
        current = next, fits = {};
        if (next.id)
            calls.push_back({Kind::program, std::uint64_t(next.id)});
        return next.id;
    }
    void table(const Table& next) {
        require(current.id, "A table without a program");
        require(next.layout == current.layout, "A table of another program");
        fits = next;
        calls.push_back({Kind::table, std::uint64_t(next.id)});
    }
    void draw(const rhi::SceneDraw& draw, rhi::Numbers of) {
        ready(false);
        require(draw.copies && draw.indexCount, "An empty draw");
        const bool listed = of == rhi::Numbers::expected;
        if (listed)
            require(plan && draw.base + draw.copies <= plan->list.size() && plan->list[draw.base] >= draw.object,
                    "A draw takes numbers that nobody wrote for it");
        else
            require(draw.base == draw.object, "A draw of the scene starts at another object");
        calls.push_back({listed ? Kind::expected : Kind::scene, draw.object, draw.copies});
    }
    void counted(unsigned command, rhi::ByteRange places) {
        ready(false);
        require(named ? command < named->commands.size() : plan && command < plan->commands.size(), "A counted draw without a command");
        if (named) {
            require(!places.size, "A command that names its first copy gets numbers");
            calls.push_back({Kind::counted, command});
            return;
        }
        const auto& asked = plan->commands[command];
        require(places == rhi::ByteRange{4ull * asked.region, 4ull * asked.copies}, "A counted draw takes the numbers of another");
        calls.push_back({Kind::counted, command});
    }
    void gathered(std::uint64_t at) {
        ready(true);
        require(rhi::ByteRange{at, hidden::Storage::stride}.fits(bytes), "Collected triangles without a command");
        calls.push_back({Kind::gathered, at});
    }
    void end() {
        open = false;
        calls.push_back({Kind::end});
    }
    void done() const { require(!open, "A list without an end"); }

  private:
    static void require(bool ok, const char* message) {
        if (!ok)
            throw std::logic_error(message);
    }
    void ready(bool collected) {
        require(current.id, "A draw without a program");
        require(fits.id, "A draw without the table of its material");
        require(current.collects == collected, "A program draws triangles that it cannot read");
        open = true;
    }
    const hidden::Plan* plan;
    const cull::Plan* named = nullptr; // Instead of it: commands that name their first copy.
    std::uint64_t bytes;
    Program current;
    Table fits;
    bool open = false;
};
static_assert(rhi::DrawRecorder<RecordedDraws>);

} // namespace raysynapse::gpu::test
