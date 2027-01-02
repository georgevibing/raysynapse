// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "lighting.hpp"
#include <algorithm>
#include <array>
#include <span>
#include <utility>

namespace raysynapse::gpu::passes::lighting {

// A buffer shared by all views, with fixed sections: the light list, the table of the shadow pages, the probes, the surface
// grid and space for one view. The probes persist between frames, so a larger buffer gets a copy of the previous content.
template<rhi::EffectDevice Gpu>
class LightBuffer {
    using Piece = rhi::Piece<Gpu>;

  public:
    // Data that a frame adds to its light words.
    struct Extras {
        const typename Gpu::Source* sky = nullptr; // Lighting of an open sky, 64 bytes, for a light list that reserves space for it.
        float skyScale = 1;                        // Scale factor of that light.
        bool clouds = false;                       // The solver gets the cloud shadow map.
        Piece pages{};                             // The table of the shadow pages, on an API that stores it here.
    };

    [[nodiscard]] std::uint64_t bytes() const { return wanted ? wanted : held; }
    // The buffer of this frame. Valid after reserve().
    [[nodiscard]] const typename Gpu::Buffer& buffer() const { return wanted ? next : live; }

    // Call before the frame records anything. Ensures space for the largest view so far. Returns whether the buffer was
    // replaced. Does not block: this frame copies the content, and earlier frames keep the old buffer. If the allocation
    // fails it throws and keeps the old buffer.
    bool reserve(Gpu& gpu, std::uint64_t size) {
        if (size <= bytes())
            return false;
        if (held) // The first buffer is kept until a larger one exists, because no frame can draw without one.
            next = {}, wanted = 0;
        next = gpu.buffer({.bytes = size, .label = "Lights and bounce light", .zeroed = true});
        wanted = size;
        return true;
    }
    // Call before anything reads the lights. `room`: offset of the view's section.
    template<class Packet>
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, const Packet& packet, std::uint64_t room, const Extras& with) {
        const Upload upload(packet);
        std::array<Piece, 8> pieces;
        std::size_t count = 0;
        const auto put = [&](std::uint64_t at, auto words) { pieces[count++] = {.at = at, .bytes = std::as_bytes(words)}; };
        typename Gpu::Source old;
        if (wanted) {
            recorder.zero(next); // Probe lookups must not find uninitialized keys.
            if (held)
                old = gpu.source(live), pieces[count++] = {.from = &old, .size = held};
        }
        upload.record(std::min(room, bytes()), [&](auto words, rhi::ByteRange place) { put(place.offset, words); });
        const auto flags = packet.diffuseOffset + packet.bounceFlags;
        const std::uint32_t clouded = with.clouds && packet.diffuseOffset ? packet.lightWords[flags] | packet.bounceClouds : 0;
        if (clouded)
            put(upload.gridAddress(flags), std::span(&clouded, 1));
        if (with.sky && packet.distantWord) {
            put(upload.gridAddress(packet.distantWord + packet.distantScale), std::span(&with.skyScale, 1));
            pieces[count++] = {.at = upload.gridAddress(packet.distantWord, 16), .from = with.sky, .size = 64};
        }
        pieces[count++] = with.pages;
        recorder.load(gpu, buffer(), std::span<const Piece>(pieces).first(count));
    }
    // Call after submitting a frame with these lights. An abandoned frame keeps the old buffer, and the next one fills the new
    // buffer again.
    void submitted(Gpu& gpu) {
        if (!wanted)
            return;
        if (held)
            gpu.retire(std::move(live));
        live = std::move(next), held = std::exchange(wanted, 0);
    }

  private:
    typename Gpu::Buffer live, next;
    std::uint64_t held = 0, wanted = 0; // Sizes in bytes. `wanted` is set from reserve() to submitted().
};

} // namespace raysynapse::gpu::passes::lighting
