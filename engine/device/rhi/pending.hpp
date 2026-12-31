// SPDX-License-Identifier: MIT
#pragma once

#include <bit>
#include <cstdint>
#include <utility>
#include <vector>

// What the graphics card may read until a submission is over. Each view counts its frames in flight for itself, so two of
// them can have the same number at once. The number of a submission says when it is over, and `finished` below asks that.
namespace engine::gpu::rhi {

template<class Thing>
class Pending {
  public:
    // Before a frame records. If the one before was given up, whatever went out of it is over with `latest`.
    void begin(std::uint64_t latest) { settle(latest), recording = true; }
    // After it was sent.
    void submitted(std::uint64_t serial) { settle(serial), recording = false; }
    // Something goes away. The frame that is being recorded may have used it, or else what was sent up to `latest`.
    void retire(Thing&& thing, std::uint64_t latest) { all.push_back({std::move(thing), latest, recording}); }
    // The frame that is being recorded uses this.
    Thing& use(Thing&& thing) { return all.emplace_back(Entry{std::move(thing), 0, true}).thing; }
    // One that nothing uses any more, for that frame.
    [[nodiscard]] Thing* again(auto&& finished, auto&& suits) {
        for (auto& each : all)
            if (!each.recorded && finished(each.serial) && suits(std::as_const(each.thing))) {
                each.recorded = true;
                return &each.thing;
            }
        return nullptr;
    }
    void free(auto&& finished) {
        std::erase_if(all, [&](const Entry& each) { return !each.recorded && finished(each.serial); });
    }
    [[nodiscard]] bool empty() const { return all.empty(); }

  private:
    struct Entry {
        Thing thing;
        std::uint64_t serial; // Of the last submission that can use it.
        bool recorded;        // By a frame that is not sent yet.
    };
    void settle(std::uint64_t serial) {
        for (auto& each : all)
            if (std::exchange(each.recorded, false))
                each.serial = serial;
    }
    std::vector<Entry> all;
    bool recording = true; // The first frame may have begun before this was made.
};

// Memory that the processor fills and one submission reads. The first frames find out how much that is.
template<class Memory>
class Staging {
  public:
    void begin(std::uint64_t latest) { parts.begin(latest); }
    void submitted(std::uint64_t serial) { parts.submitted(serial); }
    // At least this many bytes. `make` returns new memory of a size.
    [[nodiscard]] Memory& take(std::uint64_t bytes, auto&& finished, auto&& make) {
        if (auto* part = parts.again(finished, [&](const Part& each) { return each.bytes >= bytes; }))
            return part->memory;
        parts.free(finished); // All of it is too small.
        const auto room = std::bit_ceil(bytes);
        return parts.use({make(room), room}).memory;
    }

  private:
    struct Part {
        Memory memory;
        std::uint64_t bytes;
    };
    Pending<Part> parts;
};

} // namespace engine::gpu::rhi
