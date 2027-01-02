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

// The images of one view, how a group of views shares memory, and the order of operations when they change. A backend
// creates an image from its description and owns the heaps, image views and framebuffers that its API needs.
namespace raysynapse::gpu::passes::view {

// The images of a view. Scene draws write `light` and `motion` together, the resolve alternates between the two images of
// `history`, and `shown` is the output of a render target for HUDs and monitors. A window shows an image of its own.
struct Picture {
    enum Name : unsigned { light, motion, history, shown = history + 2, depth, count };
};
[[nodiscard]] std::array<rhi::ImageDesc, Picture::count> pictures(rhi::Extent, unsigned samples);
// Images of a mirrored camera, in the order of the names above.
struct Reflected {
    enum Name : unsigned { light, motion, depth, count };
};
[[nodiscard]] std::array<rhi::ImageDesc, Reflected::count> mirrored(rhi::Extent, unsigned samples);

// First row of the front surfaces in an image shared with a mirrored view of this size. Always even, so that derivatives
// keep their 2 x 2 quads.
[[nodiscard]] constexpr unsigned frontRow(rhi::Extent mirror) { return mirror.height + (mirror.height & 1); }

// Memory of an image or a buffer, in bytes. The default is the sum of its texels, for a backend that does not query its
// driver.
class Sizes {
  public:
    virtual ~Sizes() = default;
    [[nodiscard]] virtual std::uint64_t of(const rhi::ImageDesc&) const;
    [[nodiscard]] virtual std::uint64_t of(const rhi::BufferDesc&) const;
};

// GPU memory as the driver reports it, with the optional parts of all views. A plan divides spare() among those that it
// creates. The images of an upscaler, the blur of skin in a render target and the images of optional effects are created on
// first use, when each of them takes from spare() as well.
using Card = detail::GpuMemory;

// What the views need, and the memory limits of the backend.
struct Room {
    unsigned samples = 1;
    bool reflections = false; // Each view traces reflections.
    bool mirrors = false;     // A view can have a mirrored camera.
    bool blends = false;      // The mirrored camera has its own history.
    bool finer = false;       // Views can have a temporal history of their own.
    TemporalHistory history{};
    std::uint64_t limit = 0;  // Largest buffer that a program can read, in bytes.
    std::uint64_t unit = 1;   // Allocation granularity of a buffer, in bytes.
    std::optional<Card> card; // If the driver reports it. Otherwise the fixed budgets of temporal.hpp and detail::mirrorBudget apply.
    unsigned joined = 0; // Longest side of an image that a mirrored camera shares with the front surfaces. Zero if they never share.
    bool again = false;  // For a part that was refused before. A quarter more than its size has to be free.
};

// Memory that one view of a group gets, in bytes.
struct Share {
    std::uint64_t pictures = 0; // Required images that do not exist yet, including those of its reflections.
    std::uint64_t history = 0;  // One of the two buffers of its temporal history. Zero for the stock resolve.
    std::uint64_t mirror = 0;   // The mirrored camera, or zero.
    std::uint64_t joined = 0;   // Additional bytes if it shares its images with the front surfaces.
    bool bare = false;          // Gets no history: an upscaler draws the view, or it keeps the pair that it has.
    bool mirrored = false;      // Gets no mirror, because it keeps the one that it has.
};

// Throws std::length_error, before any allocation, when the required images alone do not fit. `held`: bytes of the optional
// parts of the window, for the message.
[[nodiscard]] std::vector<Share> charge(std::span<const RenderTarget>, const Room&, const Sizes& = {}, std::uint64_t held = 0);
// Divides what the required images leave, in this order: small histories, mirrors, finer histories, shared mirror images.
// Each round serves the views in order, so an earlier view has priority.
void divide(std::span<const RenderTarget>, std::span<Share>, const Room&, const Sizes& = {});
// The same with the window before the render targets. Returns the share of the window. `own` has its flags and its required
// images.
[[nodiscard]] Share divide(rhi::Extent window, const Share& own, std::span<const RenderTarget>, std::span<Share>, const Room&, const Sizes& = {});
[[nodiscard]] Share windowShare(rhi::Extent, const Room&, const Sizes& = {}, const Share& own = {});

// Temporal history of one view that the plan or the device refused. The device is asked for the larger pair first and then
// for the compact one. After a refusal the stock resolve draws until the plan has had room for a number of views in a row.
class HistoryWait {
    visibility::MemoryWait wait;
    std::uint64_t larger = 0; // Bytes per buffer of the larger pair that the device refused.
    bool failed = false;      // The view has no pair because of its memory.

  public:
    // Bytes per buffer that can be allocated together with a new set of images, if `planned` fits the budget. A refused
    // pair makes the whole set fail, so a pair below a refused size is not included and is requested later.
    [[nodiscard]] std::uint64_t fits(std::uint64_t planned, rhi::Extent) const;
    // Call once per frame for each view without a pair, with its share in the current plan. Set Room::again of that plan to
    // refused(). Zero while the stock resolve draws. A share of zero counts as refused, so do not call it for a profile without
    // a finer history.
    [[nodiscard]] std::uint64_t next(std::uint64_t planned, rhi::Extent);
    // The device refused this pair. Returns the next size to request before the waiting time, or zero for the stock
    // resolve.
    [[nodiscard]] std::uint64_t refuse(std::uint64_t bytes, rhi::Extent);
    void granted() noexcept { failed = false; }
    // A scene edit, a new size or another view profile ends the waiting time.
    void retry() noexcept { wait.retry(), larger = 0; }
    [[nodiscard]] bool refused() const noexcept { return failed; }

    // Replaces next() if the device answers immediately. `make` returns whether the view has a pair of this size now.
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

// Mirrored camera that a view was configured without, because of its memory. It returns after the plan has had room for it
// for a number of views in a row. Starts with the configuration of the view.
class MirrorWait {
    visibility::MemoryWait wait;

  public:
    MirrorWait() noexcept { wait.refuse(); }
    // Call once per frame for each view that needs its mirror. `planned`: whether the current plan, with Room::again, has
    // room for it. `make` creates it, or returns false when the device refuses.
    template<class Make>
    void next(bool planned, Make&& make) {
        if (!planned || (!wait.next() && !make()))
            wait.refuse();
    }
};

// Order of operations for a new size, view profile or set of render targets, on an API that allocates immediately. `make`
// returns the complete new set. It throws if the device refuses a part, and the views keep what they have. After `settle`
// no frame in flight reads the old set, and after `forget` no pass does. `take` installs the new set, which starts without
// history.
template<class Make, class Settle, class Forget, class Take>
void replace(Make&& make, Settle&& settle, Forget&& forget, Take&& take) {
    auto next = make();
    settle();
    forget();
    take(std::move(next));
}

} // namespace raysynapse::gpu::passes::view
