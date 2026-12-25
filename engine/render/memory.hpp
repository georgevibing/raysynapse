#pragma once

#include "console.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::render {
enum class MemoryKind : std::uint8_t {
    texture,
    buffer,
    transfer, // On its way between the processor and the graphics card.
};
[[nodiscard]] inline const char* memoryKindName(MemoryKind kind) {
    return kind == MemoryKind::texture ? "texture" : kind == MemoryKind::buffer ? "buffer" : "transfer";
}
// All that has one name.
struct MemoryUse {
    std::string name;
    MemoryKind kind = MemoryKind::buffer;
    std::uint64_t bytes = 0, peak = 0;
    unsigned count = 0;
};
[[nodiscard]] inline std::string describeBytes(std::uint64_t bytes) {
    char text[32];
    if (bytes < 1024 * 1024)
        std::snprintf(text, sizeof(text), "%.1f kB", double(bytes) / 1024);
    else
        std::snprintf(text, sizeof(text), "%.1f MB", double(bytes) / (1024 * 1024));
    return text;
}

// What lies in memory. See docs/memory.md.
struct MemoryReport {
    bool tracked = false;        // Without Config::trackMemory there are no names and no sums.
    std::vector<MemoryUse> uses; // The largest first.
    std::uint64_t bytes = 0, peak = 0; // Of the renderer in graphics memory. A browser gives no number, so there it is worked out.
    // What Windows counts for the whole program on this graphics card, and what it lets it have. Past that, it
    // moves textures over the bus and frames take far longer. Nothing in a browser.
    std::optional<std::uint64_t> used, budget;
    // Of the program in the memory of the computer. In a browser it is what WebAssembly has taken, which never shrinks.
    std::uint64_t program = 0;

    [[nodiscard]] std::string text(std::size_t most = 12) const {
        auto out = "Graphics memory " + (tracked ? describeBytes(bytes) + ", at most " + describeBytes(peak) : std::string("is not tracked"));
        if (used && budget)
            out += ", " + describeBytes(*used) + " of " + describeBytes(*budget) + " used by the program";
        out += "\nProgram memory " + describeBytes(program);
        std::uint64_t rest = 0;
        for (std::size_t i = 0; i < uses.size(); ++i)
            if (i < most)
                out += "\n" + describeBytes(uses[i].bytes) + "  " + uses[i].name + (uses[i].count > 1 ? " (" + std::to_string(uses[i].count) + ")" : "");
            else
                rest += uses[i].bytes;
        return rest ? out + "\n" + describeBytes(rest) + "  All others" : out;
    }
    [[nodiscard]] std::string json() const {
        const auto maybe = [](const std::optional<std::uint64_t>& value) { return value ? std::to_string(*value) : std::string("null"); };
        auto out = "{\"tracked\":" + std::string(tracked ? "true" : "false") + ",\"bytes\":" + (tracked ? std::to_string(bytes) : "null") +
                   ",\"peak\":" + (tracked ? std::to_string(peak) : "null") + ",\"used\":" + maybe(used) + ",\"budget\":" + maybe(budget) +
                   ",\"program\":" + std::to_string(program) + ",\"uses\":[";
        for (const auto& use : uses) {
            out += out.ends_with('[') ? "{\"name\":" : ",{\"name\":";
            detail::appendQuoted(out, use.name);
            out += ",\"kind\":\"" + std::string(memoryKindName(use.kind)) + "\",\"bytes\":" + std::to_string(use.bytes) + ",\"peak\":" + std::to_string(use.peak) +
                   ",\"count\":" + std::to_string(use.count) + "}";
        }
        return out + "]}";
    }
};

namespace detail {
// Sums by name, for a backend that hears of every creation and every end.
class MemoryBook {
  public:
    // The place of a name never changes.
    std::size_t add(std::string_view name, MemoryKind kind, std::uint64_t bytes) {
        auto found = std::ranges::find_if(uses, [&](const MemoryUse& use) { return use.kind == kind && use.name == name; });
        if (found == uses.end())
            found = uses.insert(uses.end(), {.name = std::string(name), .kind = kind});
        found->bytes += bytes, ++found->count;
        found->peak = std::max(found->peak, found->bytes);
        all += bytes, most = std::max(most, all);
        return std::size_t(found - uses.begin());
    }
    void remove(std::size_t place, std::uint64_t bytes) {
        uses[place].bytes -= bytes, --uses[place].count;
        all -= bytes;
    }
    void write(MemoryReport& report) const {
        report.tracked = true;
        report.bytes = all, report.peak = most;
        report.uses.clear();
        for (const auto& use : uses)
            if (use.count)
                report.uses.push_back(use);
        std::ranges::stable_sort(report.uses, std::ranges::greater{}, &MemoryUse::bytes);
    }

  private:
    std::vector<MemoryUse> uses;
    std::uint64_t all = 0, most = 0;
};
} // namespace detail
} // namespace engine::render
