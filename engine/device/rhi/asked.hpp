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
    bool corners = false;  // Draws find their corners with it, by a program with `corners`. Or a block that is patched for one.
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
};

// A buffer that starts empty and gets longer when `fits` says yes. Its content does not move along. What it is for comes
// from `like`, with neither a size nor a label.
template<class Gpu>
class Asked {
  public:
    Asked() = default;
    explicit Asked(const BufferDesc& like) : desc(like) {}
    // The one in use, as long as there are bytes().
    [[nodiscard]] typename Gpu::Buffer& buffer() { return held; }
    [[nodiscard]] const typename Gpu::Buffer& buffer() const { return held; }
    [[nodiscard]] std::uint64_t bytes() const { return size; }
    explicit operator bool() const { return size; }
    // After a no, only a much smaller buffer is worth another question. Call this when something changed that may help.
    void retry() { refused = 0; }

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
    void take(Gpu& gpu) {
        if (size)
            gpu.retire(std::move(held));
        held = std::move(next->buffer);
        size = asked;
        next.reset();
    }

    BufferDesc desc{};
    typename Gpu::Buffer held;
    std::optional<typename Gpu::Request> next;
    std::uint64_t size = 0, asked = 0, refused = 0;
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
            all = std::max(all, wish.at.ask(gpu, label, wish.bytes, wish.more));
    for (const auto& wish : wishes)
        if (all == Fit::no)
            wish.at.next.reset();
        else if (all == Fit::yes && wish.at.size < wish.bytes)
            wish.at.take(gpu);
    return all;
}

} // namespace engine::gpu::rhi
