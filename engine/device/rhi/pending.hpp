// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

// What the graphics card may read until a submission is over. Each view counts its frames in flight for itself, so two of
// them can have the same number at once. The number of a submission says when it is over, and `finished` below asks that.
namespace engine::gpu::rhi {

template<class Thing>
class Pending {
  public:
    // Before anything of a frame. If the one before was given up, whatever went out of it is over with `latest`.
    void begin(std::uint64_t latest) { settle(latest), recording = false; }
    // The list of that frame opens.
    void open() { recording = true; }
    // After it was sent.
    void submitted(std::uint64_t serial) { settle(serial), recording = false; }
    // Something goes away. A frame that is being recorded may have used it. Without one it goes with what was sent up to `latest`.
    void retire(Thing&& thing, std::uint64_t latest) { all.push_back({std::move(thing), latest, recording}); }
    // The frame that is being recorded uses this.
    Thing& use(Thing&& thing) { return all.emplace_back(Entry{std::move(thing), 0, true}).thing; }
    // The smallest that nothing uses any more, for that frame. `size` is zero for one that does not suit.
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
    // Only what `spare` names, by the thing and its last submission.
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

// Memory that the processor fills and one submission reads. The first frames find out how much that is. A crowd that arrives
// needs far more than the frames after it, so what no frame took for a while goes back. A large part goes sooner. Vulkan
// limits what frames in flight add, and one that nothing needs makes each of them wait until then.
template<class Memory>
class Staging {
  public:
    static constexpr std::uint64_t REST = 300;          // Submissions.
    static constexpr std::uint64_t LARGE = 16ull << 20; // Bytes. Above this a part stays for fewer of them.
    // A world that streams takes the same few parts in turn, one more than there are frames in flight. With three of them, a
    // window and 16 render targets that is every 4 * 17 submissions, with one submission a view. One with DLSS or AMD's
    // upscaler sends three, so there it holds for five views.
    static constexpr std::uint64_t LARGE_REST = 68;
    void begin(std::uint64_t latest, auto&& finished) {
        parts.begin(latest);
        parts.free(finished, [&](const Part& part, std::uint64_t serial) { return serial + (part.bytes > LARGE ? LARGE_REST : REST) < latest; });
    }
    void submitted(std::uint64_t serial) { parts.submitted(serial); }
    // At least this many bytes. `make` returns new memory of a size. A large part serves large loads alone, because a few
    // bytes in every frame would keep it for good.
    [[nodiscard]] Memory& take(std::uint64_t bytes, auto&& finished, auto&& make) {
        const auto suits = [&](const Part& each) { return each.bytes >= bytes && (each.bytes <= LARGE || bytes > LARGE); };
        if (auto* part = parts.again(finished, [&](const Part& each) { return suits(each) ? each.bytes : 0; }))
            return part->memory;
        parts.free(finished, [&](const Part& each, std::uint64_t) { return each.bytes < bytes; }); // Too small.
        const auto room = std::bit_ceil(bytes);
        return parts.use({make(room), room}).memory;
    }

    // What frames in flight add to the memory of a single one.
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

} // namespace engine::gpu::rhi
