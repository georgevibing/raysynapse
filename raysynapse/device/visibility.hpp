#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <stdexcept>
#include <vector>

// Portable host layout for shaders/visibility.slang. Coordinates use the same local origin as
// the camera. One block is a contiguous span in the caller's resident instance buffer.
namespace raysynapse::gpu::visibility {
constexpr uint32_t LANES = 128, LEVELS = 6, WORDS = LANES + 2 + LEVELS;
constexpr uint32_t MAX_BLOCKS = 32768, MAX_DRAWS = 4096;
enum class Kernel { classify, prefix, scatter };
inline constexpr std::array entries{"classify", "prefix", "scatter"};

// Empty views still write a zero instance count for every indirect draw.
template<class Submit>
void schedule(uint32_t blocks, uint32_t draws, Submit submit) {
    if (blocks > MAX_BLOCKS || !draws || draws > MAX_DRAWS)
        throw std::invalid_argument("Invalid visibility dispatch size");
    if (blocks)
        submit(Kernel::classify, blocks);
    submit(Kernel::prefix, draws);
    if (blocks)
        submit(Kernel::scatter, blocks);
}

using Block = std::array<uint32_t, 4>; // first slot, count, prototype, 1-based mask or zero
using Float4 = std::array<float, 4>;
struct Profile {
    // Instance has two float4s, a.xyz = anchor, a.w = scale and b = free parameters.
    // Centre offset is (0, x * scale, 0). For w=0 use spherical radius
    // |scale|*y. Otherwise y and w bound axial and radial half-extents,
    // with an additional radial multiplier |b.z|*length(b.xy).
    // Always enlarge by z*length(b.xy) plus options.x (world units). All zero skips frustum tests.
    Float4 sphere{};
    Float4 cutoffs{}; // increasing distance / vertical focal length in pixels
    Float4 tuning{};  // fifth cutoff, physical thinning start/end, relative jitter
    // Additive radius, distance multiplier, optional world-space start/end
    // of the transition to the coarsest level before a streaming boundary.
    Float4 options{};
    // x and y reserved. z is a fractional half-width on either side of
    // each cutoff. w selects the companion draw of a paired fade (0 or 1).
    // Only opt into this convention for a nonnegative per-instance b.w.
    Float4 transition{};
};
struct Prototype {
    Block range; // first block, block count, first draw, detail count
    Profile profile;
};
struct Mesh {
    uint32_t indexCount, firstIndex;
    int32_t baseVertex{};
    uint32_t prototype{};
};
struct Indexed {
    uint32_t indexCount, instances, firstIndex;
    int32_t baseVertex;
    uint32_t firstInstance;
};
static_assert(sizeof(Prototype) == 96 && sizeof(Mesh) == 16 && sizeof(Indexed) == 20);

struct Plan {
    std::vector<Prototype> prototypes;
    std::vector<Mesh> meshes;
    std::vector<Block> blocks, masks;

    // Storage views contain an absolute index for each mask, followed by the
    // masks themselves. Never overwrite the caller's 1-based mask references.
    [[nodiscard]] std::span<const Block> table(std::vector<Block>& packed) const {
        if (masks.empty())
            return blocks;
        packed.assign(blocks.begin(), blocks.end());
        for (auto& b : packed)
            if (b[3])
                b[3] += uint32_t(blocks.size()) - 1;
        packed.insert(packed.end(), masks.begin(), masks.end());
        return packed;
    }

    void add(Profile profile, std::span<const Mesh> lods) {
        const auto finite = [](const Float4& v) {
            return std::ranges::all_of(v, [](float x) { return std::isfinite(x); });
        };
        const float fade = profile.transition[2], companion = profile.transition[3];
        if (!finite(profile.transition) || profile.transition[0] != 0 || profile.transition[1] != 0 ||
            fade < 0 || fade >= 1 || (fade && lods.size() < 2) ||
            (companion != 0 && (companion != 1 || !fade)))
            throw std::invalid_argument("Invalid detail transition");
        if (lods.empty() || lods.size() > LEVELS || meshes.size() + lods.size() > MAX_DRAWS ||
            !finite(profile.sphere) || !finite(profile.cutoffs) || !finite(profile.tuning) ||
            !finite(profile.options) || profile.options[0] < 0 || profile.options[1] < 0 ||
            profile.options[2] < 0 || profile.options[3] < profile.options[2] || profile.tuning[1] < 0 ||
            profile.tuning[2] < profile.tuning[1] || profile.tuning[3] < 0 || profile.tuning[3] >= 1 ||
            profile.sphere[1] < 0 || profile.sphere[2] < 0 || profile.sphere[3] < 0)
            throw std::invalid_argument("Invalid visibility profile");
        float previous = 0;
        for (size_t i = 0; i < lods.size(); ++i) {
            const auto& mesh = lods[i];
            if (!mesh.indexCount || mesh.indexCount % 3 || mesh.firstIndex > UINT32_MAX - mesh.indexCount)
                throw std::invalid_argument("Invalid visibility mesh");
            if (i + 1 < lods.size()) {
                const auto d = i < 4 ? profile.cutoffs[i] : profile.tuning[0];
                if (!(d > previous) || d * (1 - fade) <= previous * (1 + fade))
                    throw std::invalid_argument("Invalid detail thresholds");
                previous = d;
            }
        }
        const auto id = uint32_t(prototypes.size());
        prototypes.push_back({{0, 0, uint32_t(meshes.size()), uint32_t(lods.size())}, profile});
        for (auto mesh : lods) {
            mesh.prototype = id;
            meshes.push_back(mesh);
        }
    }
    void add(Profile profile, std::initializer_list<Mesh> lods) {
        add(profile, std::span<const Mesh>{lods.begin(), lods.size()});
    }

    // Validate before altering the live dispatch. Allow an empty residency set.
    // A set bit in the optional 128-bit mask suppresses that lane. This lets
    // a mutable resident catalog hide obsolete instances without moving slots.
    void assign(std::span<const Block> active, uint32_t sourceCapacity, uint32_t maxBlocks,
                std::span<const Block> hidden = {}) {
        if (!maxBlocks || maxBlocks > MAX_BLOCKS || active.size() > maxBlocks || hidden.size() > maxBlocks ||
            prototypes.empty() || !sourceCapacity || sourceCapacity > MAX_BLOCKS * LANES)
            throw std::invalid_argument("Visibility dispatch exceeds capacity");
        uint32_t last = 0;
        for (const auto& b : active) {
            if (b[0] >= sourceCapacity || b[1] == 0 || b[1] > LANES || b[1] > sourceCapacity - b[0] ||
                b[2] >= prototypes.size() || b[2] < last || b[3] > hidden.size())
                throw std::invalid_argument("Invalid or unsorted visibility block");
            last = b[2];
        }
        if (active.data() != blocks.data())
            blocks.assign(active.begin(), active.end());
        else
            blocks.resize(active.size());
        if (hidden.data() != masks.data())
            masks.assign(hidden.begin(), hidden.end());
        else
            masks.resize(hidden.size());
        uint32_t cursor = 0;
        for (uint32_t id = 0; id < prototypes.size(); ++id) {
            auto& range = prototypes[id].range;
            range[0] = cursor;
            while (cursor < blocks.size() && blocks[cursor][2] == id)
                ++cursor;
            range[1] = cursor - range[0];
        }
    }
};
} // namespace raysynapse::gpu::visibility
