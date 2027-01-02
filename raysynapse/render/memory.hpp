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

namespace raysynapse::render {
enum class MemoryKind : std::uint8_t {
    texture,
    buffer,
    transfer, // Staging memory between CPU and GPU.
};
[[nodiscard]] inline const char* memoryKindName(MemoryKind kind) {
    return kind == MemoryKind::texture ? "texture" : kind == MemoryKind::buffer ? "buffer" : "transfer";
}
// The heap a resource was created on, independent of physical residency.
enum class MemoryHeap : std::uint8_t { unknown, device, upload, readback };
struct TransferMemory {
    std::uint64_t upload = 0, peakUpload = 0, readback = 0, peakReadback = 0;
};
// Total of all resources with the same name, kind and heap.
struct MemoryUse {
    std::string name;
    MemoryKind kind = MemoryKind::buffer;
    std::uint64_t bytes = 0, peak = 0;
    unsigned count = 0;
    MemoryHeap heap = MemoryHeap::unknown;
};
[[nodiscard]] inline std::string describeBytes(std::uint64_t bytes) {
    char text[32];
    if (bytes < 1024 * 1024)
        std::snprintf(text, sizeof(text), "%.1f kB", double(bytes) / 1024);
    else
        std::snprintf(text, sizeof(text), "%.1f MB", double(bytes) / (1024 * 1024));
    return text;
}

// Memory use of the renderer and the process. See docs/memory.md.
struct MemoryReport {
    bool tracked = false;        // False without Config::trackMemory. Names and sums are then missing.
    std::vector<MemoryUse> uses; // Largest first.
    std::uint64_t bytes = 0, peak = 0; // GPU memory of the renderer. Estimated in browsers, which do not report it.
    // GPU memory of the process and its budget from the operating system (DXGI). Above the budget, resources are paged
    // over the bus and frame times rise sharply. Empty in browsers.
    std::optional<std::uint64_t> used, budget;
    // CPU memory of the process. In a browser, the size of the WebAssembly memory, which never shrinks.
    std::uint64_t program = 0;
    // Independent Windows counters in bytes. Process, heap and adapter counters overlap and must not be added.
    std::optional<std::uint64_t> workingSet, privateWorkingSet, peakWorkingSet, peakCommit, sharedCommit;
    std::optional<std::uint64_t> nonLocalUsed, nonLocalBudget;
    // Default process heap only, without private heaps and direct virtual allocations.
    std::optional<std::uint64_t> heapAllocated, heapCommitted, heapReserved;
    // Transfer allocations are included in `bytes`. The peaks may occur at different times.
    std::optional<TransferMemory> transfers;
    std::optional<std::uint64_t> failedResourceAllocations;

    [[nodiscard]] std::string text(std::size_t most = 12) const {
        auto out = "Graphics memory " + (tracked ? describeBytes(bytes) + ", at most " + describeBytes(peak) : std::string("is not tracked"));
        if (used && budget)
            out += ", " + describeBytes(*used) + " of " + describeBytes(*budget) + " used by the program";
        out += "\nProgram memory " + describeBytes(program);
        if (workingSet) out += "\nWorking set " + describeBytes(*workingSet);
        if (privateWorkingSet) out += ", private " + describeBytes(*privateWorkingSet);
        if (nonLocalUsed) out += "\nNon-local adapter usage " + describeBytes(*nonLocalUsed);
        if (transfers)
            out += "\nUpload " + describeBytes(transfers->upload) + ", peak " + describeBytes(transfers->peakUpload) +
                   "\nReadback " + describeBytes(transfers->readback) + ", peak " + describeBytes(transfers->peakReadback);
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
                   ",\"program\":" + std::to_string(program) +
                   ",\"workingSet\":" + maybe(workingSet) + ",\"privateWorkingSet\":" + maybe(privateWorkingSet) +
                   ",\"peakWorkingSet\":" + maybe(peakWorkingSet) + ",\"peakCommit\":" + maybe(peakCommit) +
                   ",\"sharedCommit\":" + maybe(sharedCommit) + ",\"nonLocalUsed\":" + maybe(nonLocalUsed) +
                   ",\"nonLocalBudget\":" + maybe(nonLocalBudget) + ",\"heapAllocated\":" + maybe(heapAllocated) +
                   ",\"heapCommitted\":" + maybe(heapCommitted) + ",\"heapReserved\":" + maybe(heapReserved) +
                   ",\"failedResourceAllocations\":" + maybe(failedResourceAllocations) + ",\"transfers\":";
        if (transfers)
            out += "{\"upload\":" + std::to_string(transfers->upload) + ",\"peakUpload\":" + std::to_string(transfers->peakUpload) +
                   ",\"readback\":" + std::to_string(transfers->readback) + ",\"peakReadback\":" + std::to_string(transfers->peakReadback) + "}";
        else
            out += "null";
        out += ",\"uses\":[";
        for (const auto& use : uses) {
            out += out.ends_with('[') ? "{\"name\":" : ",{\"name\":";
            detail::appendQuoted(out, use.name);
            out += ",\"kind\":\"" + std::string(memoryKindName(use.kind)) + "\",\"bytes\":" + std::to_string(use.bytes) + ",\"peak\":" + std::to_string(use.peak) +
                   ",\"count\":" + std::to_string(use.count) + ",\"heap\":";
            out += use.heap == MemoryHeap::device ? "\"device\"}" : use.heap == MemoryHeap::upload ? "\"upload\"}" :
                   use.heap == MemoryHeap::readback ? "\"readback\"}" : "null}";
        }
        return out + "]}";
    }
};

namespace detail {
// Sums by name, for backends that report every allocation and release.
class MemoryBook {
  public:
    // A live allocation keeps its slot. Free slots are reused without moving others.
    std::size_t add(std::string_view name, MemoryKind kind, std::uint64_t bytes, MemoryHeap heap = MemoryHeap::unknown) {
        auto found = std::ranges::find_if(uses, [&](const MemoryUse& use) {
            return use.count && use.kind == kind && use.heap == heap && use.name == name;
        });
        if (found == uses.end()) {
            MemoryUse fresh{.name = std::string(name), .kind = kind, .heap = heap};
            found = std::ranges::find(uses, 0u, &MemoryUse::count);
            if (found == uses.end())
                found = uses.insert(uses.end(), std::move(fresh));
            else
                *found = std::move(fresh);
        }
        if (heap == MemoryHeap::upload) {
            transfers.upload += bytes;
            transfers.peakUpload = std::max(transfers.peakUpload, transfers.upload);
        } else if (heap == MemoryHeap::readback) {
            transfers.readback += bytes;
            transfers.peakReadback = std::max(transfers.peakReadback, transfers.readback);
        }
        found->bytes += bytes, ++found->count;
        found->peak = std::max(found->peak, found->bytes);
        all += bytes, most = std::max(most, all);
        return std::size_t(found - uses.begin());
    }
    void remove(std::size_t place, std::uint64_t bytes) {
        if (uses[place].heap == MemoryHeap::upload) transfers.upload -= bytes;
        if (uses[place].heap == MemoryHeap::readback) transfers.readback -= bytes;
        uses[place].bytes -= bytes, --uses[place].count;
        all -= bytes;
        if (!uses[place].count) {
            uses[place] = {};
            while (!uses.empty() && !uses.back().count)
                uses.pop_back();
        }
    }
    void write(MemoryReport& report) const {
        report.tracked = true;
        report.transfers = transfers;
        report.bytes = all, report.peak = most;
        report.uses.clear();
        for (const auto& use : uses)
            if (use.count)
                report.uses.push_back(use);
        std::ranges::stable_sort(report.uses, std::ranges::greater{}, &MemoryUse::bytes);
    }

  private:
    TransferMemory transfers;
    std::vector<MemoryUse> uses;
    std::uint64_t all = 0, most = 0;
};
} // namespace detail
} // namespace raysynapse::render
