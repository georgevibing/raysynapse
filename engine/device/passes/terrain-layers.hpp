// SPDX-License-Identifier: MIT
#pragma once

#include "../terrain-layers.hpp"
#include "maps.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace engine::gpu::passes::terrain {

// Pipeline::setTerrainLayers: for each terrain material the maps of its layers, the weights that blend them and their factors.
// The adapters show them to the draws of the scene with tables of their own. Program: shaders/terrain-layers.slang.
template<rhi::EffectDevice Gpu>
class Layers {
  public:
    // Three pictures with a layer for each map, the weights and the factors, in the order of the program.
    using Sources = std::array<typename Gpu::Source, 5>;
    // The first slot is white. It is for a material without layers.
    static constexpr unsigned SLOTS = 1 + detail::maxTerrainMaterials;

    void create(Gpu& gpu, render::CompressionSupport support) {
        compression = support;
        const std::array texels{detail::terrainDefault(0), detail::terrainDefault(1), detail::terrainDefault(2)};
        detail::TerrainPack white{.placement = detail::terrainDefaultPlacement(), .columns = 1, .rows = 1, .weights = {255, 0, 0, 0}};
        for (std::size_t kind = 0; kind < texels.size(); ++kind)
            white.maps[kind] = {&texels[kind]};
        slots[0] = made(gpu, white);
    }
    explicit operator bool() const { return slots[0].size.width != 0; }

    // Between two frames. Waits for the graphics card, and the tables of the slot after this one have to follow, because what
    // they show is gone. A failure changes nothing. Returns the bytes sent.
    std::uint64_t place(Gpu& gpu, unsigned material, unsigned slot, const detail::TerrainPack& pack) {
        auto& old = slots.at(slot + 1);
        std::uint64_t bytes = pack.weights.size() + sizeof(pack.placement);
        for (const auto& maps : pack.maps) // A format that this graphics card cannot read is refused before anything is made.
            for (const auto* map : maps)
                bytes += detail::plannedTextureFormat(*map, compression, PATH).second;
        auto next = made(gpu, pack);
        next.material = material;
        gpu.idle();
        old = std::move(next);
        return bytes;
    }
    // Paints a part of the weights in the next frame, over what was painted before. Returns the bytes that takes.
    std::uint64_t paint(unsigned slot, const rhi::Area& where, std::span<const std::uint8_t> rgba) {
        auto& at = slots.at(slot + 1);
        if (!where.width || !where.height || where.left >= at.size.width || where.top >= at.size.height ||
            where.width > at.size.width - where.left || where.height > at.size.height - where.top ||
            rgba.size() != std::size_t(where.width) * where.height * 4)
            throw std::invalid_argument("Painted terrain weights lie outside of their map or have another size");
        Painted next{where, {rgba.begin(), rgba.end()}};
        at.painted.reserve(at.painted.size() + 1);
        strokes.reserve(at.painted.size() + 1);
        // Nobody sees what lies under it, so a game that paints without drawing does not pile up its strokes.
        std::erase_if(at.painted, [&](const Painted& under) {
            const auto& [left, top, width, height] = under.where;
            return left >= where.left && top >= where.top && left + width <= where.left + where.width && top + height <= where.top + where.height;
        });
        at.painted.push_back(std::move(next));
        return rgba.size();
    }
    // Before the draws of a frame. A frame that never gets to the graphics card leaves the strokes for the next one.
    template<class Recorder>
    void record(Gpu& gpu, Recorder&& recorder) {
        for (const auto& slot : slots) {
            if (slot.painted.empty())
                continue;
            strokes.clear();
            for (const auto& [where, rgba] : slot.painted)
                strokes.push_back({where, std::as_bytes(std::span(rgba))});
            recorder.load(gpu, slot.weights, strokes);
        }
    }
    [[nodiscard]] bool pending() const {
        return std::ranges::any_of(slots, [](const Slot& slot) { return !slot.painted.empty(); });
    }
    void submitted() {
        for (auto& slot : slots)
            slot.painted.clear();
    }

    // Which slot the draws of a material read, from 0 on, and what is in one.
    [[nodiscard]] unsigned slot(unsigned material) const {
        for (unsigned i = 1; i < SLOTS; ++i)
            if (slots[i].size.width && slots[i].material == material)
                return i;
        return 0;
    }
    [[nodiscard]] Sources sources(const Gpu& gpu, unsigned slot) const {
        const auto& white = slots[0];
        const auto& at = slots.at(slot).size.width ? slots[slot] : white;
        const auto maps = [&](unsigned kind) { return gpu.source((at.has[kind] ? at : white).maps[kind]); };
        return {maps(0), maps(1), maps(2), gpu.source(at.weights), gpu.source(at.factors)};
    }

  private:
    static constexpr const char* PATH = "Pipeline::setTerrainLayers";
    static constexpr const char* LABEL = "Terrain layers";
    struct Painted {
        rhi::Area where;
        std::vector<std::uint8_t> rgba;
    };
    struct Slot {
        unsigned material = 0;
        rhi::Extent size{}; // Of the weights. None without layers.
        std::array<bool, 3> has{};
        std::array<typename Gpu::Image, 3> maps;
        typename Gpu::Image weights;
        typename Gpu::Buffer factors;
        std::vector<Painted> painted; // Since the last submission.
    };
    render::CompressionSupport compression{};
    std::array<Slot, SLOTS> slots;
    std::vector<rhi::Stroke> strokes; // Of the slot that a frame records. Painting makes room for them.

    [[nodiscard]] Slot made(Gpu& gpu, const detail::TerrainPack& pack) const {
        Slot next;
        for (std::size_t kind = 0; kind < pack.maps.size(); ++kind)
            if (!pack.maps[kind].empty()) {
                const maps::Layered all(pack.maps[kind], unsigned(std::size(pack.placement.layers)), compression, PATH);
                next.maps[kind] = gpu.picture(all.desc, all.texels);
                next.has[kind] = true;
            }
        next.size = {pack.columns, pack.rows};
        const auto weights = std::as_bytes(std::span(pack.weights));
        next.weights = gpu.picture({.size = next.size, .format = rhi::Format::rgba8, .label = "Terrain weights", .copied = true}, {&weights, 1});
        next.factors = gpu.buffer({.bytes = sizeof(pack.placement), .label = LABEL});
        const rhi::Piece<Gpu> factors{.bytes = std::as_bytes(std::span(&pack.placement, 1))};
        gpu.load(next.factors, {&factors, 1}, LABEL);
        return next;
    }
};

} // namespace engine::gpu::passes::terrain
