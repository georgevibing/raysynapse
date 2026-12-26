#pragma once
// Which part of the light volume of the clouds a frame renews, and where the rays of a frame stand. Mirrors the
// constants of open-sky-cloud-light.slang. GPU-free. See docs/open-sky.md.

#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <vector>

namespace engine::gpu::detail {

// Three levels around the camera. The texels rest in the moving air, and what leaves a level on one side comes in on
// the other, so nothing moves in it when the camera does.
struct CloudDepths {
    static constexpr unsigned wide = 128, high = 32, levels = 3; // Texels of a level. The levels stand on each other.
    static constexpr unsigned side = 32, pile = 4;               // Texels along a block of columns, blocks that one image holds.
    static constexpr unsigned across = wide / side, blocks = across * across * levels;
    static constexpr std::array<float, levels> widths{12, 48, 192}; // Kilometres.

    // A pass writes a block into the image of side x side x (high * pile) texels, at layer high * place. Then it is
    // copied to `to`. `block` belongs into CloudLamp::block, and the pass runs once for side x side x 1.
    struct Block {
        glm::vec4 block{0};
        glm::uvec3 from{0}, to{0};
    };

    // CloudLamp::place. `origin`: kilometres from the start of the world to the start of the air frame, x and z.
    static std::array<glm::vec4, levels> place(glm::dvec2 origin) {
        std::array<glm::vec4, levels> all;
        for (unsigned i = 0; i < levels; ++i) {
            const double w = widths[i];
            all[i] = {float(origin.x - std::floor(origin.x / w) * w), float(origin.y - std::floor(origin.y / w) * w), widths[i], 0};
        }
        return all;
    }
    // The blocks of a frame, at most `pile` of them. They come in an order that jumps, so no edge travels through the
    // sky. A turn takes blocks / count frames.
    static std::vector<Block> due(unsigned frame, unsigned count = 1) {
        std::vector<Block> some;
        for (unsigned i = 0; i < std::min(count, pile); ++i)
            some.push_back(at((frame * count + i) * 7 % blocks, i));
        return some;
    }
    // All of them, for the first frame and after a cut. Run and copy them in groups of `pile`.
    static std::vector<Block> everything() {
        std::vector<Block> all;
        for (unsigned i = 0; i < blocks; ++i)
            all.push_back(at(i, i % pile));
        return all;
    }

  private:
    static Block at(unsigned index, unsigned place) {
        const unsigned x = index % across * side, z = index / across % across * side, level = index / (across * across);
        return {{x, z, place, level}, {0, 0, high * place}, {x, z, high * level}};
    }
};

// How a tier draws clouds.
struct CloudTier {
    unsigned ratio;   // Pixels of the view that share a ray, along each axis.
    unsigned rebuilt; // Pixels of the view that a rebuilt one is wide.
    glm::vec4 march;  // CloudLamp::march.
    float kept;       // CloudLamp::rebuilt.w once history is there.
    unsigned blocks;  // Of the light volume in each frame.
};

// Which of the rebuilt pixels under a ray it stands for in this frame, from 0 to 1 in both directions: CloudLamp::trace.zw.
// Rays that follow each other lie far apart.
inline glm::vec2 cloudRay(const CloudTier& tier, unsigned frame) {
    static constexpr std::array<unsigned, 1> one{0};
    static constexpr std::array<unsigned, 4> four{0, 3, 1, 2};
    static constexpr std::array<unsigned, 16> sixteen{0, 10, 2, 8, 5, 15, 7, 13, 1, 11, 3, 9, 4, 14, 6, 12};
    const unsigned across = tier.ratio / tier.rebuilt;
    const std::span<const unsigned> order = across == 4 ? std::span<const unsigned>(sixteen) : across == 2 ? std::span<const unsigned>(four) : std::span<const unsigned>(one);
    const unsigned spot = order[frame % order.size()];
    return (glm::vec2(spot % across, spot / across) + .5f) / float(across);
}

} // namespace engine::gpu::detail
