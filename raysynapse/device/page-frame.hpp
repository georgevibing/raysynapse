#pragma once
#include <glm/glm.hpp>
#include <cstddef>

namespace raysynapse::gpu::detail {
// Constants of the programs for shadow pages: one offset-aligned uniform per resident depth layer in the
// current submission. The outline masks and the weather shelter map use the same programs.
struct alignas(16) PageFrame {
    glm::mat4 matrix;
    glm::vec4 motion; // Packed displacement since the last frame, and the time in seconds.
    std::byte padding[176]{};
};
static_assert(sizeof(PageFrame) == 256 && offsetof(PageFrame, motion) == 64);
} // namespace raysynapse::gpu::detail
