// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "lighting.hpp"
#include <algorithm>
#include <array>
#include <span>
#include <utility>

namespace engine::gpu::passes::lighting {

// The light list, the table of the shadow pages, the probes, the surface grid and room for one view, at fixed places of a
// buffer that all views share. The probes last, so a larger buffer takes over what the old one holds.
template<rhi::EffectDevice Gpu>
class LightBuffer {
    using Piece = rhi::Piece<Gpu>;

  public:
    // What a frame adds to its words.
    struct Extras {
        const typename Gpu::Source* sky = nullptr; // The light of an open sky, 64 bytes, for a list that has a place for it.
        float skyScale = 1;                        // What that light is times.
        bool clouds = false;                       // The solve gets a map of what clouds leave of the sun.
        Piece pages{};                             // The table of the shadow pages, on an API that keeps it here.
    };

    [[nodiscard]] std::uint64_t bytes() const { return wanted ? wanted : held; }
    // What this frame uses. Ask after reserve().
    [[nodiscard]] const typename Gpu::Buffer& buffer() const { return wanted ? next : live; }

    // Room for what the largest view so far keeps there, before the frame records anything. Says whether the buffer is another
    // one now. Nothing waits for it: the frame takes the content over, and earlier ones go on with the old one. Without memory
    // for both it throws and keeps the old one.
    bool reserve(Gpu& gpu, std::uint64_t size) {
        if (size <= bytes())
            return false;
        if (held) // Otherwise the first one stays until there is a larger one: no frame can draw without any.
            next = {}, wanted = 0;
        next = gpu.buffer({.bytes = size, .label = "Lights and bounce light", .zeroed = true});
        wanted = size;
        return true;
    }
    // Before anything reads the lights. `room` is where the space of the view begins.
    template<class Packet>
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, const Packet& packet, std::uint64_t room, const Extras& with) {
        const Upload upload(packet);
        std::array<Piece, 8> pieces;
        std::size_t count = 0;
        const auto put = [&](std::uint64_t at, auto words) { pieces[count++] = {.at = at, .bytes = std::as_bytes(words)}; };
        typename Gpu::Source old;
        if (wanted) {
            recorder.zero(next); // A probe must not find a key that nobody wrote.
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
    // After a frame with these lights was sent. An abandoned one leaves the old buffer, and the next frame fills the new one again.
    void submitted(Gpu& gpu) {
        if (!wanted)
            return;
        if (held)
            gpu.retire(std::move(live));
        live = std::move(next), held = std::exchange(wanted, 0);
    }

  private:
    typename Gpu::Buffer live, next;
    std::uint64_t held = 0, wanted = 0; // Their sizes. The second one is there from reserve() to submitted().
};

} // namespace engine::gpu::passes::lighting
