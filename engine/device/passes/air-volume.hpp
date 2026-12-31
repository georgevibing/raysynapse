// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "weather.hpp"
#include <array>
#include <cstddef>
#include <utility>

namespace engine::gpu::passes::weather {

// The one buffer that every camera program reads the air from: froxels of Quality::fogTile, then the parts of
// Quality::openSky and Quality::weather, behind a header that says what is there. Shared by all views and written again for
// each. Without any of them it stays a header of zeros, which costs a frame nothing. See AirTable in fog.hpp.
template<rhi::EffectDevice Gpu>
class AirVolume {
    using Source = typename Gpu::Source;

  public:
    void create(Gpu& gpu) { reserve(gpu, detail::fogSampleOffset); }
    [[nodiscard]] bool ready() const { return size != 0; }
    [[nodiscard]] const typename Gpu::Buffer& buffer() const { return volume; }
    // Whether the view that begin() started has anything in it.
    [[nodiscard]] bool lit() const { return shows; }
    // Counts how often the parts moved. While it stays, a part that nobody writes keeps what it holds.
    [[nodiscard]] unsigned moves() const { return moved; }

    // Starts a view. Returns true when the buffer was replaced, so that whoever bound it has to do that again.
    bool begin(Gpu& gpu, const detail::AirTable& table, bool froxels) {
        shows = froxels || table.bits;
        count = 0;
        cleared = false;
        const bool replaced = shows && size < table.bytes;
        if (replaced)
            reserve(gpu, table.bytes);
        if (shows && (replaced || table != last)) {
            last = table;
            ++moved;
        }
        // Also once after the last part went off. The fog then writes the words of its froxels over the first eight.
        if (marked || shows) {
            header = detail::airHeader(table);
            add(0, std::as_bytes(std::span(header)));
        }
        return replaced;
    }
    // What the clouds of this view leave of the sun.
    void clouds(const detail::AirTable& table, const Source& shadow) { add(cloudsAt(table), shadow, detail::cloudShadowBytes); }
    // More for this view, in ascending order. The bytes and what a source names stay until record().
    void add(std::uint64_t at, std::span<const std::byte> bytes) { pieces.at(count++) = {.at = at, .bytes = bytes}; }
    void add(std::uint64_t at, const Source& from, std::uint64_t bytes) {
        auto& source = sources.at(count) = from;
        pieces[count++] = {.at = at, .from = &source, .size = bytes};
    }
    // Before the passes that write froxels and the far air, and before the scene. A buffer rests as for a copy there.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder) {
        if ((cleared = std::exchange(blank, false)))
            recorder.zero(volume);
        if (count)
            recorder.load(gpu, volume, std::span(pieces).first(count));
        marked = shows; // Only now, because a view can end before this step.
        count = 0;
        sources = {}; // Another view may let go of them.
    }
    // The commands of the last view never ran.
    // Only a clear among them comes again: other views can still read what an earlier one left.
    void lost() noexcept { blank |= cleared, marked = true; }

  private:
    void reserve(Gpu& gpu, std::uint64_t bytes) {
        auto larger = gpu.buffer({.bytes = bytes, .label = "Air", .zeroed = true});
        if (size) // Passes before this one may have bound it.
            gpu.retire(std::move(volume));
        volume = std::move(larger);
        size = bytes;
        blank = true;
    }
    typename Gpu::Buffer volume;
    std::uint64_t size = 0;
    detail::AirTable last;
    std::array<std::uint32_t, detail::fogHeaderWords> header{};
    std::array<rhi::Piece<Gpu>, 8> pieces{};
    std::array<Source, 8> sources{};
    std::size_t count = 0;
    unsigned moved = 0;
    bool shows = false;
    bool marked = false; // The header names parts, or nobody knows what it holds.
    bool blank = false;  // Nobody wrote it.
    bool cleared = false; // This view did.
};

} // namespace engine::gpu::passes::weather
