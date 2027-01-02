// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

// Resources that submitted work may still read. Each view counts its own frames in flight, so two views can have the same
// frame index at once. Completion is tracked by submission serial, which `finished` below checks.
namespace raysynapse::gpu::rhi {

template<class Thing>
class Pending {
  public:
    // Call at the start of a frame. What an abandoned frame retired is done with submission `latest`.
    void begin(std::uint64_t latest) { settle(latest), recording = false; }
    // Call when the command list of the frame opens.
    void open() { recording = true; }
    // Call after the frame is submitted.
    void submitted(std::uint64_t serial) { settle(serial), recording = false; }
    // Retires a resource. A frame that is being recorded may use it. Without one it is done with submission `latest`.
    void retire(Thing&& thing, std::uint64_t latest) { all.push_back({std::move(thing), latest, recording}); }
    // Registers a resource that the frame being recorded uses.
    Thing& use(Thing&& thing) { return all.emplace_back(Entry{std::move(thing), 0, true}).thing; }
    // The smallest free resource, or null, for the frame being recorded. `size` returns zero for an unsuitable one.
    [[nodiscard]] Thing* again(auto&& finished, auto&& size) {
        Entry* best = nullptr;
        for (auto& each : all)
            if (!each.recorded && finished(each.serial) && size(each.thing) && (!best || size(each.thing) < size(best->thing)))
                best = &each;
        if (!best)
            return nullptr;
        best->recorded = true;
        return &best->thing;
    }
    void free(auto&& finished) {
        free(finished, [](const Thing&, std::uint64_t) { return true; });
    }
    // Releases only what `spare` selects, given the resource and its last submission.
    void free(auto&& finished, auto&& spare) {
        std::erase_if(all, [&](const Entry& each) { return !each.recorded && finished(each.serial) && spare(each.thing, each.serial); });
    }
    [[nodiscard]] std::size_t size() const { return all.size(); }
    void each(auto&& visit) const {
        for (const auto& one : all)
            visit(one.thing);
    }

  private:
    struct Entry {
        Thing thing;
        std::uint64_t serial; // Last submission that can use it.
        bool recorded;        // Used by a frame that is not submitted yet.
    };
    void settle(std::uint64_t serial) {
        for (auto& each : all)
            if (std::exchange(each.recorded, false))
                each.serial = serial;
    }
    std::vector<Entry> all;
    bool recording = true; // The first frame can begin before this object exists.
};

// Upload memory that the CPU fills and one submission reads. Loading needs far more of it than steady frames, so a part is
// released after a number of submissions without use. Large parts are released sooner, because Vulkan limits the memory
// that frames in flight add and waits for them above that limit.
template<class Memory>
class Staging {
  public:
    static constexpr std::uint64_t REST = 300;          // Submissions.
    static constexpr std::uint64_t LARGE = 16ull << 20; // Bytes. Larger parts are kept for LARGE_REST only.
    // Submissions. Streaming cycles through one part more than there are frames in flight. With three of them, a window and
    // 16 render targets that is 4 * 17 submissions, at one submission per view. A view with DLSS or FSR takes three, which
    // leaves room for five views.
    static constexpr std::uint64_t LARGE_REST = 68;
    void begin(std::uint64_t latest, auto&& finished) {
        parts.begin(latest);
        parts.free(finished, [&](const Part& part, std::uint64_t serial) { return serial + (part.bytes > LARGE ? LARGE_REST : REST) < latest; });
    }
    void submitted(std::uint64_t serial) { parts.submitted(serial); }
    // At least this many bytes. `make` allocates memory of a size. Large parts serve large requests only, because small
    // requests in every frame would keep them alive.
    [[nodiscard]] Memory& take(std::uint64_t bytes, auto&& finished, auto&& make) {
        const auto suits = [&](const Part& each) { return each.bytes >= bytes && (each.bytes <= LARGE || bytes > LARGE); };
        if (auto* part = parts.again(finished, [&](const Part& each) { return suits(each) ? each.bytes : 0; }))
            return part->memory;
        parts.free(finished, [&](const Part& each, std::uint64_t) { return each.bytes < bytes; }); // Too small.
        const auto room = std::bit_ceil(bytes);
        return parts.use({make(room), room}).memory;
    }

    // Bytes beyond the largest part, which is what frames in flight add.
    [[nodiscard]] std::uint64_t extra() const noexcept {
        std::uint64_t sum = 0, most = 0;
        parts.each([&](const Part& each) { sum += each.bytes, most = std::max(most, each.bytes); });
        return sum - most;
    }

  private:
    struct Part {
        Memory memory;
        std::uint64_t bytes;
    };
    Pending<Part> parts;
};

} // namespace raysynapse::gpu::rhi
