#pragma once
// The farthest depth of every square of a picture, which tells the graphics card what is hidden.
// shaders/depth-pyramid.slang builds it and shaders/occluded.slang reads it. passes/depth-pyramid.hpp holds one for each view.

#include <glm/glm.hpp>

#include <array>

namespace engine::gpu::pyramid {
constexpr unsigned MIPS = 16;

// The sizes of a pyramid over a picture. Each texel covers whole pixels, also at an odd edge.
struct Pyramid {
    std::array<glm::uvec4, MIPS> mips{}; // Start, width, height.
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
    glm::vec4 screen{0}; // Pixels, and 1 with reversed depth.
    std::array<glm::uvec4, MIPS> mips{};
};
static_assert(sizeof(Constants) == 272);

// The pyramid of a view as a frame finds it.
struct Seen {
    std::array<glm::uvec4, MIPS> mips{};
    glm::mat4 before{1}; // The camera of the frame that built it.
    bool cut = true;     // Nothing of the last frame is of use, or the view has another size.
    bool fresh = false;  // Its depth is of use. Never after a cut, nor after a frame that did not look at it.
};
} // namespace engine::gpu::pyramid
