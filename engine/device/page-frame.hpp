#pragma once
#include <glm/glm.hpp>
#include <cstddef>

namespace engine::gpu::detail {
// What the programs of a shadow page read: one offset-aligned uniform per resident depth layer in the current
// submission. Marks of outlines and a weather shelter draw with the same programs.
struct alignas(16) PageFrame {
    glm::mat4 matrix;
    glm::vec4 motion; // The packed step since the last frame and the time in seconds.
    std::byte padding[176]{};
};
static_assert(sizeof(PageFrame) == 256 && offsetof(PageFrame, motion) == 64);
} // namespace engine::gpu::detail
