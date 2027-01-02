#pragma once
// Hierarchical depth buffer with the farthest depth per texel, used for GPU occlusion tests.
// shaders/depth-pyramid.slang builds it and shaders/occluded.slang reads it.
// passes/depth-pyramid.hpp holds one per view.

#include <glm/glm.hpp>

#include <array>

namespace raysynapse::gpu::pyramid {
constexpr unsigned MIPS = 16;

// Level sizes of a pyramid over an image. Sizes round up, so each texel covers whole pixels at an
// odd edge.
struct Pyramid {
    std::array<glm::uvec4, MIPS> mips{}; // First texel, width, height.
    unsigned levels = 0, texels = 0;
    Pyramid() = default;
    explicit Pyramid(glm::uvec2 pixels) {
        glm::uvec2 size = pixels;
        do {
            size = (size + 1u) / 2u;
            mips[levels++] = {texels, size.x, size.y, 0};
            texels += size.x * size.y;
        } while (glm::max(size.x, size.y) > 1 && levels < MIPS);
    }
};
struct Constants {
    glm::vec4 screen{0}; // Size in pixels, and 1 with reversed depth.
    std::array<glm::uvec4, MIPS> mips{};
};
static_assert(sizeof(Constants) == 272);

// State of a view's pyramid at the start of a frame.
struct Seen {
    std::array<glm::uvec4, MIPS> mips{};
    glm::mat4 before{1}; // View-projection of the frame that built it.
    bool cut = true;     // The history is invalid: camera cut or changed view size.
    bool fresh = false;  // The depth is valid. False after a cut and after a frame that did not use the pyramid.
};
} // namespace raysynapse::gpu::pyramid
