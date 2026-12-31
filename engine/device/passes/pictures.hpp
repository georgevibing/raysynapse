// SPDX-License-Identifier: MIT
#pragma once

#include "../pictures.hpp"
#include "../rhi/effects.hpp"
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace engine::gpu::passes {

// Quality::hostPictures and Pipeline::paint: the pictures that the shaders of a host read. They are zero until the game paints.
// Where the graphics card can take texels at once, paint sends them. Elsewhere it writes into a copy in memory and the next
// frame loads what changed, so painting itself waits for nothing.
// The adapters show the pictures to the draws of the scene with tables of their own.
template<class Gpu>
class Pictures {
  public:
    void create(Gpu& gpu, std::span<const HostPicture> shapes) {
        std::vector<Entry> next;
        for (const auto& shape : shapes) {
            const auto format = shape.format == Picture::r8 ? rhi::Format::r8 : rhi::Format::rgba8;
            auto& entry = next.emplace_back(Entry{shape, gpu.image({.size = {shape.width, shape.height}, .format = format, .label = "Host picture",
                                                                    .zeroed = true, .copied = true, .stored = false})});
            if constexpr (!rhi::LoadsAtOnce<Gpu>)
                entry.texels.resize(std::size_t(shape.width) * shape.height * detail::texelBytes(shape.format));
        }
        strokes.reserve(detail::PaintedParts::MOST);
        entries = std::move(next);
    }
    explicit operator bool() const { return !entries.empty(); }

    // A part that `checkPaint` accepted, with its rows `stride` texels apart.
    void paint(Gpu& gpu, unsigned picture, const PictureRect& where, std::span<const std::uint8_t> pixels, unsigned stride) {
        auto& entry = entries.at(picture);
        const std::size_t texel = detail::texelBytes(entry.shape.format);
        if constexpr (rhi::LoadsAtOnce<Gpu>) {
            const rhi::Stroke stroke{area(where), std::as_bytes(pixels), unsigned(texel), stride * texel};
            gpu.load(entry.image, {&stroke, 1});
        } else {
            entry.changed.add(where);
            for (unsigned row = 0; row < where.height; ++row)
                std::memcpy(entry.texels.data() + entry.first(where) + row * entry.pitch(), pixels.data() + std::size_t(row) * stride * texel, where.width * texel);
        }
    }
    // Before the draws of a frame. One that never gets to the graphics card leaves its work for the next one.
    template<class Recorder>
    void record(Gpu& gpu, Recorder&& recorder) {
        for (const auto& entry : entries) {
            if (!entry.zeroed)
                recorder.zero(entry.image);
            strokes.clear();
            for (const auto& part : entry.changed.parts())
                strokes.push_back({area(part), std::as_bytes(std::span(entry.texels)).subspan(entry.first(part)), detail::texelBytes(entry.shape.format), entry.pitch()});
            if (!strokes.empty())
                recorder.load(gpu, entry.image, strokes);
        }
    }
    void submitted() {
        for (auto& entry : entries)
            entry.zeroed = true, entry.changed.clear();
    }

    // A table always has all places. No shader reads the ones without a picture, so they show the first.
    [[nodiscard]] typename Gpu::Source source(const Gpu& gpu, unsigned place) const {
        return gpu.source(entries.at(place < entries.size() ? place : 0).image);
    }

  private:
    struct Entry {
        HostPicture shape;
        typename Gpu::Image image;
        std::vector<std::uint8_t> texels{};
        detail::PaintedParts changed{};
        bool zeroed = false;

        [[nodiscard]] std::size_t pitch() const { return std::size_t(shape.width) * detail::texelBytes(shape.format); }
        [[nodiscard]] std::size_t first(const PictureRect& r) const { return r.y * pitch() + std::size_t(r.x) * detail::texelBytes(shape.format); }
    };
    std::vector<Entry> entries;
    std::vector<rhi::Stroke> strokes; // Of the picture that a frame records.

    [[nodiscard]] static rhi::Area area(const PictureRect& r) { return {r.x, r.y, r.width, r.height}; }
};

} // namespace engine::gpu::passes
