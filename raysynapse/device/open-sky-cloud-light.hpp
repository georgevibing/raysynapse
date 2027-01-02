#pragma once
// Selects the part of the cloud light volume that a frame updates and the sample positions of its rays. Mirrors
// the constants of open-sky-cloud-light.slang. GPU-free. See docs/open-sky.md.

#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <vector>

namespace raysynapse::gpu::detail {

// Three levels around the camera. The texels are fixed in the moving air and addressed toroidally, so camera motion
// does not shift the content.
struct CloudDepths {
    static constexpr unsigned wide = 128, high = 32, levels = 3; // Texels of a level. The levels are stacked vertically.
    static constexpr unsigned side = 32;                         // Texels along a block of columns, the unit of one pass.
    static constexpr unsigned across = wide / side, blocks = across * across * levels;
    static constexpr std::array<float, levels> widths{12, 48, 192}; // Kilometres.

    // CloudLamp::place. `origin`: kilometres from the world origin to the origin of the air frame, x and z.
    static std::array<glm::vec4, levels> place(glm::dvec2 origin) {
        std::array<glm::vec4, levels> all;
        for (unsigned i = 0; i < levels; ++i) {
            const double w = widths[i];
            all[i] = {float(origin.x - std::floor(origin.x / w) * w), float(origin.y - std::floor(origin.y / w) * w), widths[i], 0};
        }
        return all;
    }
    // CloudLamp::block for the passes of a frame, side x side columns each, starting at update number `first`. The
    // order is scattered, so that no update front moves through the sky. The first frame and one after a cut update all
    // of them.
    static std::vector<glm::vec4> due(unsigned first, unsigned count = 1) {
        std::vector<glm::vec4> some;
        for (unsigned i = 0; i < std::min(count, blocks); ++i) {
            const unsigned k = (first + i) % blocks * 7 % blocks;
            some.push_back({k % across * side, k / across % across * side, 0, k / (across * across)});
        }
        return some;
    }
    static std::vector<glm::vec4> everything() { return due(0, blocks); }
    static constexpr float behind = 1.5;  // Maximum rotation of the light in degrees during one update of all blocks.
    static constexpr unsigned most = 12;  // Maximum blocks in a frame, for a light that turns fast or jumps.
};

// Cloud rendering parameters of a quality tier.
struct CloudTier {
    unsigned ratio;   // View pixels that share a ray, along each axis.
    unsigned rebuilt; // Width in view pixels of a history texel, which keeps one ray.
    glm::vec4 march;  // CloudLamp::march.
    float kept;       // CloudLamp::rebuilt.w once history is there.
    unsigned blocks;  // Blocks of the light volume updated in each frame.
    unsigned tall = 1; // Height of a history texel relative to its width. 2 halves the memory.
    // Period in frames of the update of a group of 8 x 8 rays. Groups are skipped only where the history covers every
    // cloud. With 1 every ray is traced in every frame.
    unsigned turns = 1;

    // Resolution of the history for a view: CloudLamp::rebuilt.xy.
    glm::uvec2 places(glm::uvec2 view) const { return (view + glm::uvec2(rebuilt, rebuilt * tall) - 1u) / glm::uvec2(rebuilt, rebuilt * tall); }
};

// Position within a ray's footprint that the ray samples in this frame, from 0 to 1 on both axes:
// CloudLamp::trace.zw. The order keeps consecutive samples far apart.
inline glm::vec2 cloudRay(const CloudTier& tier, unsigned frame) {
    static constexpr std::array<unsigned, 1> one{0};
    static constexpr std::array<unsigned, 2> two{0, 1};
    static constexpr std::array<unsigned, 4> four{0, 3, 1, 2};
    static constexpr std::array<unsigned, 8> eight{0, 6, 2, 4, 1, 7, 3, 5};
    static constexpr std::array<unsigned, 16> sixteen{0, 10, 2, 8, 5, 15, 7, 13, 1, 11, 3, 9, 4, 14, 6, 12};
    const unsigned across = tier.ratio / tier.rebuilt, down = across / tier.tall;
    std::span<const unsigned> order = one;
    if (across == 4)
        order = down == 4 ? std::span<const unsigned>(sixteen) : eight;
    else if (across == 2)
        order = down == 2 ? std::span<const unsigned>(four) : two;
    const unsigned spot = order[frame % order.size()];
    return (glm::vec2(spot % across, spot / across) + .5f) / glm::vec2(across, down);
}

} // namespace raysynapse::gpu::detail
