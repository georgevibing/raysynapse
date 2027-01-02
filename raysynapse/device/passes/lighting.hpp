// SPDX-License-Identifier: MIT
#pragma once

#include "../diffuse-cache.hpp"
#include "../light-points.hpp"
#include "../../render/shadow-pages.hpp"
#include "../rhi/types.hpp"

namespace raysynapse::gpu::passes::lighting {

struct Program {
    const char* name;
    const char* entry;
    bool clouds = false;
};
enum Kernel : unsigned { seed, step, back, filter, wide, field, snapshot, count };
inline constexpr std::array<Program, count> programs{{
    {"diffuse-seed", "captureDiffuse", true},
    {"diffuse-step", "propagateDiffuse"},
    {"diffuse-return", "propagateDiffuse"},
    {"diffuse-filter", "filterDiffuse"},
    {"diffuse-wide", "captureDiffuse", true},
    {"diffuse-field", "captureField", true},
    {"diffuse-snapshot", "snapshotField"},
}};

// The shader reads a persistent probe field or a surface grid. Snapshot and
// broad capture use a whole group per cell. Every step consumes the previous
// step's storage writes, including the first step of a subsequent round.
class Bounce {
    unsigned cells, rounds;
    bool coarse;
    [[nodiscard]] unsigned workgroups() const { return unsigned((cells + 63ull) / 64); }

  public:
    Bounce(unsigned cells_, unsigned rounds_, bool coarse_, unsigned limit = 65535)
        : cells(cells_), rounds(rounds_), coarse(coarse_) {
        if ((!cells && rounds) || rounds > 32 || (rounds && coarse))
            throw std::invalid_argument("Invalid diffuse update schedule");
        if ((rounds || coarse ? cells : workgroups()) > limit)
            throw std::length_error("Diffuse grid exceeds the compute dispatch limit");
    }

    // A ray-query seed takes the narrow dispatch regardless of scene density.
    [[nodiscard]] Bounce traced(bool query) const { return Bounce(cells, rounds, coarse && !query); }

    [[nodiscard]] std::uint64_t scratch() const {
        return rounds ? detail::probeSnapshotBytes(cells) : 0;
    }
    template<class Pipelines, class Run>
    std::uint64_t record(const Pipelines& kernels, bool reuse, Run run) const {
        if (!cells || reuse)
            return 0;
        bool after = false;
        const auto dispatch = [&](Kernel kernel, unsigned groups) {
            run(kernels[kernel], groups, after);
            after = true;
        };
        if (rounds) {
            for (unsigned i = 0; i < rounds; ++i) {
                dispatch(snapshot, cells);
                dispatch(field, cells);
            }
            return scratch();
        }
        dispatch(coarse ? wide : seed, coarse ? cells : workgroups());
        for (unsigned pair = 0; pair < 2; ++pair) {
            dispatch(step, workgroups());
            dispatch(back, workgroups());
        }
        dispatch(filter, workgroups());
        return 0;
    }
};

// CPU light words are contiguous. GPU words surround persistent data: local
// lights, shadow table and probes, triangle trees, grid, then temporary space.
// Upload only the changed tree suffix, preserving all other cached contents.
class Upload {
    using Words = std::span<const std::uint32_t>;
    struct Part {
        Words data;
        rhi::ByteRange output;
    };
    std::array<Part, 3> parts{};
    unsigned split;

  public:
    Upload(Words words, unsigned offset, unsigned trees, unsigned grid, unsigned scratch,
           Words triangles, unsigned destination) : split(offset) {
        if (offset > words.size() || (offset && offset == words.size()) || (!offset && !triangles.empty()))
            throw std::invalid_argument("Invalid diffuse grid offset");
        static constexpr std::array<std::uint32_t, 4> none{};
        if (words.empty())
            words = none;
        const auto prefix = offset ? words.first(offset) : words;
        if (prefix.size_bytes() > render::lights::MAX_BYTES)
            throw std::length_error("Local lights exceed their reservation");
        parts[0] = {prefix, {0, prefix.size_bytes()}};
        if (!offset)
            return;
        const auto header = words.subspan(offset);
        parts[1] = {header, {grid, header.size_bytes()}};
        parts[2] = {triangles, {destination, triangles.size_bytes()}};
        if ((grid | scratch | trees) % 4 || trees < render::lights::MAX_BYTES + render::shadows::MAX_BYTES ||
            trees > grid || !parts[1].output.fits(scratch) ||
            (!triangles.empty() && (destination % 4 || destination < trees || !parts[2].output.fits(grid))))
            throw std::length_error("Diffuse upload exceeds its reservation");
    }

    template<class Packet>
    explicit Upload(const Packet& frame)
        : Upload(frame.lightWords, frame.diffuseOffset, frame.diffuseBegin() - frame.reservation.trees,
                 frame.diffuseBegin(), frame.pointsBegin(), frame.diffuseUpload, frame.diffuseDestination) {
        checkPatches(frame.diffuseOffset + frame.bounceFlags, frame.distantWord, frame.distantWord + frame.distantScale);
    }

    [[nodiscard]] std::uint64_t prefixBytes() const { return parts[0].output.size; }

    // Sky harmonics, their scale and cloud flags patch the staged grid. Keep
    // their CPU address distinct from the final address consumed by shaders.
    [[nodiscard]] std::uint64_t gridAddress(unsigned word, unsigned length = 1) const {
        if (!split || !length || word < split || word - split + std::uint64_t(length) > parts[1].data.size())
            throw std::invalid_argument("Light patch outside the diffuse grid");
        return parts[1].output.offset + 4ull * (word - split);
    }

    void checkPatches(unsigned flags, unsigned sky, unsigned scale) const {
        if (split)
            (void)gridAddress(flags);
        if (sky) {
            (void)gridAddress(sky, 16);
            (void)gridAddress(scale);
        }
    }

    template<class Copy>
    void record(std::uint64_t capacity, Copy copy) const {
        for (const auto& part : parts)
            if (!part.data.empty() && !part.output.fits(capacity))
                throw std::length_error("Light upload exceeds buffer capacity");
        for (const auto& part : parts)
            if (!part.data.empty())
                copy(part.data, part.output);
    }
};

// Whether a frame can overwrite the previous surface grid, which is stored directly after the light words. A frame that is
// not displayed still solves its own light there, and a WebGPU queue write of longer light words takes effect even if the
// command list is abandoned. The previous light must then not be reused. A frame that reuses it has the same words and
// overwrites nothing.
template<class Packet>
[[nodiscard]] bool replacesGrid(const Packet& frame) { return frame.diffuseOffset && (frame.diffuseField || !frame.diffuseReuse); }

// A view can use points for either term independently. Traced occlusion
// consumes the placed points but does its own filtering later in the camera.
struct PointDraws {
    glm::uvec2 groups{};
    bool probes = false, horizon = false;

    template<class Pipeline, class Run>
    void record(const Pipeline& place, const Pipeline& light, const Pipeline& shade,
                const Pipeline& smooth, Run run) const {
        if (!groups.x || !groups.y)
            return;
        run(place, groups, 1, false);
        if (probes)
            run(light, groups, detail::pointLayers, true);
        if (horizon) {
            run(shade, groups, detail::pointLayers, true);
            run(smooth, groups, detail::pointLayers, true);
        }
    }
};

using Points = detail::LightPointSelection;

[[nodiscard]] inline PointDraws draws(const Points& points) {
    return {points.groups, points.selected.probes, points.selected.occlusion && !points.traced};
}

// Check the largest reserved prefix, not merely today's triangle allocation.
// A later scene edit must not change the lighting quality of the same view.
struct Room {
    std::uint64_t first, full, limit;
    [[nodiscard]] std::uint64_t remaining(std::uint64_t at) const {
        if (at < first || first > full || full > limit || at - first > limit - full)
            return 0;
        return limit - full - (at - first);
    }
    [[nodiscard]] bool fits(std::uint64_t bytes) const {
        return first <= full && full <= limit && bytes <= limit - full;
    }
};

template<class Settings, class Depth>
Points points(const Settings& effects, glm::uvec2 size, const AmbientOcclusion& occlusion,
              bool available, bool probes, bool shade, Room room, Depth complete) {
    if (!available || effects.lightPoints != LightPoints::automatic || effects.jointFiltering ||
        effects.finish.debug == decltype(effects.finish)::layers)
        return {};
    const bool traced = occlusion.quality == OcclusionQuality::traced;
    const bool samples = shade && occlusion.enabled && (!traced || detail::pointsCarryRays(size.x, size.y)) && complete();
    if (!probes && !samples)
        return {};

    // pointOcclusion packs the block counts and first word into two floats.
    const auto blocks = detail::pointLayout(size.x, size.y);
    const auto bytes = std::uint64_t(blocks.across) * blocks.down * detail::pointLayers * detail::pointWords * 4;
    const auto packed = blocks.across + 8192ull * blocks.down;
    if (!bytes || !room.fits(bytes) || room.first % 4 || blocks.across >= 8192 ||
        double(float(room.first / 4)) != double(room.first / 4) || double(float(packed)) != double(packed))
        return {};
    return {{probes, samples}, samples && traced, {(blocks.across + 7) / 8, (blocks.down + 7) / 8}, bytes};
}

} // namespace raysynapse::gpu::passes::lighting
