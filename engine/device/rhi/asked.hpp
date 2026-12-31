// SPDX-License-Identifier: MIT
#pragma once

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <utility>

// Memory that a picture can do without. A graphics card may have none left, and a browser says so only some frames later.
// Until it says yes, and after a no, an effect goes on with what it has.
namespace engine::gpu::rhi {

// Whether there is memory for something. The largest of several answers is that of all of them.
enum class Fit : std::uint8_t { yes, later, no };

struct BufferDesc {
    std::uint64_t bytes;
    const char* label;
    bool zeroed = false;   // As an image.
    bool indirect = false; // A program writes counts there that a dispatch or a draw then takes.
    bool numbers = false;  // Draws take the numbers of their copies from it.
    bool indices = false;  // A program writes the triangles there that a draw then takes.
    bool corners = false;  // Draws find their corners with it, by a program with `corners`. Or a block that is patched for one.
    bool constants = false; // Tables bind parts of it where a program takes a block. The views of a frame can share them.
    bool written = false;  // The processor writes it, and nothing else. Each frame in flight of one view has its own bytes.
    bool returned = false; // The processor reads what a copy left there. Nothing else uses it.
};

template<class Gpu>
class Asked;

template<class Gpu>
struct Wish {
    Asked<Gpu>& at;
    std::uint64_t bytes;
    std::uint64_t more = 0; // To ask for instead, so that it lasts.
    const char* label = nullptr; // Instead of the one that all of them share.
};

// A buffer that starts empty and gets longer when `fits` says yes. What it is for comes from `like`, with neither a size nor a
// label. Its content stays behind, unless it `keeps` that: see before().
template<class Gpu>
class Asked {
  public:
    Asked() = default;
    explicit Asked(const BufferDesc& like, bool keeps = false) : desc(like), moves(keeps) {}
    // The one in use, as long as there are bytes().
    [[nodiscard]] typename Gpu::Buffer& buffer() { return held; }
    [[nodiscard]] const typename Gpu::Buffer& buffer() const { return held; }
    [[nodiscard]] std::uint64_t bytes() const { return size; }
    explicit operator bool() const { return size; }
    // After a no, only a much smaller buffer is worth another question. Call this when something changed that may help.
    void retry() { refused = 0; }

    // The shorter buffer that this one replaced and its bytes, for the first piece of a `load`. It stays until settled().
    struct Before {
        typename Gpu::Buffer buffer;
        std::uint64_t bytes;
    };
    [[nodiscard]] const std::optional<Before>& before() const { return old; }
    // Once a frame that wrote all of the content was sent. Only then has a longer buffer something to take over from this one.
    void settled(Gpu& gpu) {
        full = moves && size;
        leave(gpu);
    }
    // Gives its memory back, and any question. Nothing uses it from now on.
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
            next.reset(); // Refused, or too short by now.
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
    bool moves = false, full = false; // The second one: it holds all of its content.
};

// Buffers that are of use only together: whether each of them has its bytes now. If not, this asks for them, one question at
// a time for a buffer. Call it before the frame records anything that uses them. What a longer buffer replaces stays until
// submitted work is over.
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

} // namespace engine::gpu::rhi
