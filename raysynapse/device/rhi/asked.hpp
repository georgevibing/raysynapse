// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <utility>

// Optional GPU memory. An allocation can fail, and WebGPU reports that only some frames later. Until it succeeds, and after
// a refusal, an effect keeps using the memory it has.
namespace raysynapse::gpu::rhi {

// Result of a memory request. The result of several requests is the largest of theirs.
enum class Fit : std::uint8_t { yes, later, no };
// Why memory is requested again after a refusal: something changed, such as a scene edit, or a waiting time has ended.
enum class Retry : std::uint8_t { change, pause };

struct BufferDesc {
    std::uint64_t bytes;
    const char* label;
    bool zeroed = false;   // As in ImageDesc.
    bool indirect = false; // Programs write indirect arguments into it.
    bool numbers = false;  // Draws read per-instance object indices from it.
    bool indices = false;  // Programs write indices into it, and draws read them.
    bool corners = false;  // The vertex stage of a program with `corners` reads it. Also for a block that is patched for one.
    bool constants = false; // Tables bind ranges of it as uniform blocks. The views of a frame can share it.
    bool written = false;  // Only the CPU writes it. Each frame in flight of a view has its own copy.
    bool returned = false; // Readback: the CPU reads what a copy wrote. No other use.
};

template<class Gpu>
class Asked;

template<class Gpu>
struct Wish {
    Asked<Gpu>& at;
    std::uint64_t bytes;
    std::uint64_t more = 0; // Larger size to ask for first, so that it lasts longer.
    const char* label = nullptr; // Replaces the label of the whole request.
};

// A buffer that starts empty and grows when `fits` succeeds. `like` gives its usage, without size and label. Growing loses
// the content unless `keeps` is set: see before().
template<class Gpu>
class Asked {
  public:
    Asked() = default;
    explicit Asked(const BufferDesc& like, bool keeps = false) : desc(like), moves(keeps) {}
    // The current buffer. Valid while bytes() is not zero.
    [[nodiscard]] typename Gpu::Buffer& buffer() { return held; }
    [[nodiscard]] const typename Gpu::Buffer& buffer() const { return held; }
    [[nodiscard]] std::uint64_t bytes() const { return size; }
    explicit operator bool() const { return size; }
    // After a refusal, only sizes up to 3/4 of the refused one are requested. Call this when more memory may be free. After a
    // pause a refusal that `fits` has not read is out of date and is discarded. After a change it stays: a game can edit its
    // scene in every frame, and `fits` has to read the refusal before it asks for less or reports it.
    void retry(Retry why = Retry::change) {
        refused = 0;
        if (why == Retry::pause && next && next->state() == Fit::no)
            next.reset();
    }

    // The smaller buffer that this one replaced and its size, as a source for the first piece of a `load`. Kept until
    // settled().
    struct Before {
        typename Gpu::Buffer buffer;
        std::uint64_t bytes;
    };
    [[nodiscard]] const std::optional<Before>& before() const { return old; }
    // Call after submitting a frame that wrote all of the content. Only then does growing preserve it.
    void settled(Gpu& gpu) {
        full = moves && size;
        leave(gpu);
    }
    // Releases the memory and any pending request.
    void release(Gpu& gpu) {
        next.reset();
        leave(gpu);
        if (std::exchange(size, 0))
            gpu.retire(std::move(held));
        full = false;
    }

  private:
    template<class Any>
    friend Fit fits(Any&, const char*, std::initializer_list<Wish<Any>>);

    [[nodiscard]] bool refuses(std::uint64_t bytes) const { return refused && bytes > refused / 4 * 3; }
    [[nodiscard]] Fit ask(Gpu& gpu, const char* label, std::uint64_t bytes, std::uint64_t more) {
        while (size < bytes) {
            if (!next) {
                asked = more < bytes || refuses(more) ? bytes : more;
                if (refuses(asked))
                    return Fit::no;
                desc.bytes = asked, desc.label = label;
                next.emplace(gpu.request(desc));
            }
            const auto answer = next->state();
            if (answer == Fit::no)
                refused = asked;
            else if (answer == Fit::later || asked >= bytes)
                return answer;
            next.reset(); // Refused, or too small by now.
        }
        return Fit::yes;
    }
    void leave(Gpu& gpu) {
        if (old)
            gpu.retire(std::move(old->buffer));
        old.reset();
    }
    void take(Gpu& gpu) {
        if (std::exchange(full, false))
            old.emplace(std::move(held), size);
        else if (size)
            gpu.retire(std::move(held));
        held = std::move(next->buffer);
        size = asked;
        next.reset();
    }

    BufferDesc desc{};
    typename Gpu::Buffer held;
    std::optional<typename Gpu::Request> next;
    std::optional<Before> old;
    std::uint64_t size = 0, asked = 0, refused = 0;
    bool moves = false, full = false; // `full`: all of the content was written.
};

// Whether all of these buffers have the size they need, for buffers that are only useful together. Otherwise requests
// memory, with one pending request per buffer. Call it before the frame records anything that uses them. A replaced buffer
// stays alive until submitted work is done.
template<class Gpu>
[[nodiscard]] Fit fits(Gpu& gpu, const char* label, std::initializer_list<Wish<Gpu>> wishes) {
    auto all = Fit::yes;
    for (const auto& wish : wishes)
        if (wish.at.size < wish.bytes && wish.at.refuses(wish.bytes))
            all = Fit::no;
    if (all == Fit::yes)
        for (const auto& wish : wishes)
            all = std::max(all, wish.at.ask(gpu, wish.label ? wish.label : label, wish.bytes, wish.more));
    for (const auto& wish : wishes)
        if (all == Fit::no)
            wish.at.next.reset();
        else if (all == Fit::yes && wish.at.size < wish.bytes)
            wish.at.take(gpu);
    return all;
}

} // namespace raysynapse::gpu::rhi
