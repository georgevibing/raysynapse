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

template<class Gpu>
class Asked;

template<class Gpu>
struct Wish {
    Asked<Gpu>& at;
    std::uint64_t bytes;
    std::uint64_t more = 0; // To ask for instead, so that it lasts.
};

// A buffer that starts empty and gets longer when `fits` says yes. Its content does not move along.
template<class Gpu>
class Asked {
  public:
    // The one in use, as long as there are bytes().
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
                next.emplace(gpu.request({asked, label}));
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
