// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "temporal.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

// The images of one view, how the views of a group share the memory beside them, and what happens when they change. An
// adapter makes an image from its description and keeps the heaps, views and framebuffers that its API wants for it.
namespace engine::gpu::passes::view {

// A view has these. Draws of the scene fill `light` and `motion` together, the resolve turns the two pictures of `history`,
// and `shown` is what a render target gives to the HUD and to monitors. The window shows an image of its own.
struct Picture {
    enum Name : unsigned { light, motion, history, shown = history + 2, depth, count };
};
[[nodiscard]] std::array<rhi::ImageDesc, Picture::count> pictures(rhi::Extent, unsigned samples);
// Of a mirrored camera, in the order of the names above.
struct Reflected {
    enum Name : unsigned { light, motion, depth, count };
};
[[nodiscard]] std::array<rhi::ImageDesc, Reflected::count> mirrored(rhi::Extent, unsigned samples);

// Where the front surfaces start in an image that they share with a mirrored view of this size. An even row, so that
// derivatives keep their groups of two by two.
[[nodiscard]] constexpr unsigned frontRow(rhi::Extent mirror) { return mirror.height + (mirror.height & 1); }

// How much memory an image or a buffer takes. The sum of its texels, for an adapter that does not ask its driver.
class Sizes {
  public:
    virtual ~Sizes() = default;
    [[nodiscard]] virtual std::uint64_t of(const rhi::ImageDesc&) const;
    [[nodiscard]] virtual std::uint64_t of(const rhi::BufferDesc&) const;
};

// What the driver tells about the memory of the card. A new set is made while the old one is still there, so `leaving` is
// what the old one gives back, and `promised` is for others that come later.
struct Card {
    std::uint64_t budget = 0, used = 0, leaving = 0, promised = 0;
    [[nodiscard]] constexpr std::uint64_t free() const {
        const auto all = budget + leaving, gone = used + promised;
        return gone < all ? all - gone : 0;
    }
};

// What the views ask for and what the adapter says about its memory.
struct Room {
    unsigned samples = 1;
    bool reflections = false; // Each view traces them.
    bool mirrors = false;     // And can hold a mirrored camera.
    bool blends = false;      // Which has a history of its own.
    bool finer = false;       // Views can keep a finer history beside their pictures.
    TemporalHistory history{};
    std::uint64_t limit = 0;           // The largest buffer that a program reads.
    std::uint64_t unit = 1;            // The device rounds each buffer up to this many bytes.
    std::optional<std::uint64_t> free; // Of the Card, where the driver tells. Ask once the new pictures are made.
    unsigned joined = 0; // The longest side of an image that a mirrored camera shares with the front surfaces. Zero where they never do.
};

// What one view of a group gets.
struct Share {
    std::uint64_t pictures = 0; // The images that it holds in any case, with those of its reflections.
    std::uint64_t history = 0;  // Of one of the two buffers of its finer history, or zero for the stock resolve.
    std::uint64_t mirror = 0;   // The mirrored camera, or zero without one.
    std::uint64_t joined = 0;   // On top of that where it shares its images with the front surfaces.
    bool bare = false;          // An upscaler draws it. It has no use for a finer history.
};

// Throws std::length_error when the pictures alone need more than the budget. Nothing is made before that.
[[nodiscard]] std::vector<Share> charge(std::span<const RenderTarget>, const Room&, const Sizes& = {});
// Divides what is left: the small histories, then finer ones, then mirrors, then what joins a mirror to the front surfaces.
// Each round serves the views in order, so an earlier view never loses to a later one.
void divide(std::span<const RenderTarget>, std::span<Share>, const Room&, const Sizes& = {});

// The window does not share. These are its finer history and its mirrored camera.
[[nodiscard]] std::uint64_t windowHistory(rhi::Extent, const Room&);
[[nodiscard]] Share windowMirror(rhi::Extent, const Room&, const Sizes& = {});

// The finer history of one view on a card that refuses what the budget allows: the larger pair, then the compact one, and
// then a rest with the stock resolve before the view asks again.
class HistoryWait {
    visibility::MemoryWait wait;
    std::uint64_t larger = 0; // Of one buffer of a larger pair that the card refused.
    bool failed = false;      // And the compact one.

  public:
    // Bytes of one buffer that come together with another set of images, where `planned` fits the budget. A refused pair
    // takes the whole set with it. So one below a refused pair does not come along, and the view asks for it afterwards.
    [[nodiscard]] std::uint64_t fits(std::uint64_t planned, rhi::Extent) const;
    // Once for each view without a pair. Zero while the stock resolve draws.
    [[nodiscard]] std::uint64_t next(std::uint64_t planned, rhi::Extent);
    // The card refused this pair. Returns what to ask for instead, before the next rest. Zero for the stock resolve.
    [[nodiscard]] std::uint64_t refuse(std::uint64_t bytes, rhi::Extent);
    void granted() noexcept { failed = false; }
    // A scene edit, a new size or another view profile asks at once.
    void retry() noexcept { wait.retry(), larger = 0; }
    [[nodiscard]] bool refused() const noexcept { return failed; }

    // Instead of next() where the card answers at once. `make` says whether the view has a pair of this size now.
    template<class Make>
    [[nodiscard]] bool reserve(std::uint64_t planned, rhi::Extent size, Make&& make) {
        auto bytes = next(planned, size);
        while (bytes && !make(bytes))
            bytes = refuse(bytes, size);
        if (bytes)
            granted();
        return bytes != 0;
    }
};

// The one order for another size or view profile and for another set of render targets, where the device answers at once.
// `make` returns the full new set. It throws when the device refuses a part, and the views go on with what they have. After
// `settle` no frame in flight reads the old set, and after `forget` no pass does. `take` puts the new one in its place, and
// that starts without a past.
template<class Make, class Settle, class Forget, class Take>
void replace(Make&& make, Settle&& settle, Forget&& forget, Take&& take) {
    auto next = make();
    settle();
    forget();
    take(std::move(next));
}

} // namespace engine::gpu::passes::view
