// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "weather.hpp"
#include <array>
#include <cstddef>
#include <utility>

namespace raysynapse::gpu::passes::weather {

// The buffer from which all camera programs read the air: the froxels of Quality::fogTile, then the parts of
// Quality::openSky and Quality::weather, after a header that lists them. Shared by all views and written again for each.
// Without any part the header stays zero and nothing is written. See AirTable in fog.hpp.
template<rhi::EffectDevice Gpu>
class AirVolume {
    using Source = typename Gpu::Source;

  public:
    void create(Gpu& gpu) { reserve(gpu, detail::fogSampleOffset); }
    [[nodiscard]] bool ready() const { return size != 0; }
    [[nodiscard]] const typename Gpu::Buffer& buffer() const { return volume; }
    // Whether the current view has any part.
    [[nodiscard]] bool lit() const { return shows; }
    // Incremented when the layout of the parts changes. Until then, parts that are not written keep their content.
    [[nodiscard]] unsigned moves() const { return moved; }

    // Starts a view. Returns true if the buffer was replaced, so that all bindings of it have to be updated.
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
        // Also once after the last part was disabled. The fog then writes its froxel data over the first eight words.
        if (marked || shows) {
            header = detail::airHeader(table);
            add(0, std::as_bytes(std::span(header)));
        }
        return replaced;
    }
    // Sun transmittance of the clouds in this view.
    void clouds(const detail::AirTable& table, const Source& shadow) { add(cloudsAt(table), shadow, detail::cloudShadowBytes); }
    // Adds data for this view, in ascending order of offset. Bytes and sources must stay valid until record().
    void add(std::uint64_t at, std::span<const std::byte> bytes) { pieces.at(count++) = {.at = at, .bytes = bytes}; }
    void add(std::uint64_t at, const Source& from, std::uint64_t bytes) {
        auto& source = sources.at(count) = from;
        pieces[count++] = {.at = at, .from = &source, .size = bytes};
    }
    // Call before the passes that write froxels and the far air, and before the scene. Source buffers must be ready for a
    // copy.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder) {
        if ((cleared = std::exchange(blank, false)))
            recorder.zero(volume);
        if (count)
            recorder.load(gpu, volume, std::span(pieces).first(count));
        marked = shows; // Set here because a view can end before this step.
        count = 0;
        sources = {}; // Another view may release them.
    }
    // The commands of the last view were abandoned. Only its clear is repeated, because other views can still read what an
    // earlier one wrote.
    void lost() noexcept { blank |= cleared, marked = true; }

  private:
    void reserve(Gpu& gpu, std::uint64_t bytes) {
        auto larger = gpu.buffer({.bytes = bytes, .label = "Air", .zeroed = true});
        if (size) // Earlier passes may have bound it.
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
    bool marked = false; // The header lists parts, or its content is unknown.
    bool blank = false;  // The content is undefined.
    bool cleared = false; // The current view has cleared it.
};

} // namespace raysynapse::gpu::passes::weather
