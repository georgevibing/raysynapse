#pragma once

// Header-only. Places an object on an animated joint without linking the
// animation runtime. GLM only.

#include <glm/glm.hpp>

#include <cmath>
#include <concepts>
#include <span>
#include <stdexcept>
#include <utility>

namespace raysynapse::animation {
namespace attachment_detail {
inline bool affine(const glm::mat4& m) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!std::isfinite(m[c][r]))
                return false;
    return m[0][3] == 0 && m[1][3] == 0 && m[2][3] == 0 && m[3][3] == 1;
}
} // namespace attachment_detail

// World matrix of an attachment: actorWorld * joints[bone] * offset.
// joints holds actor-space joint matrices, for example Player::joints().
// offset is the attachment's pose in joint space. A negative or
// out-of-range bone throws std::out_of_range. A nonfinite or projective
// input or result throws std::invalid_argument. Mirroring is allowed.
template <std::integral Index>
    requires(!std::same_as<Index, bool>)
[[nodiscard]] glm::mat4 attachment(const glm::mat4& actorWorld, std::span<const glm::mat4> joints, Index bone,
                                   const glm::mat4& offset = glm::mat4(1)) {
    if (std::cmp_less(bone, 0) || std::cmp_greater_equal(bone, joints.size()))
        throw std::out_of_range("Attachment bone index is outside the joint array");
    const auto& joint = joints[static_cast<std::size_t>(bone)];
    if (!attachment_detail::affine(actorWorld) || !attachment_detail::affine(joint) ||
        !attachment_detail::affine(offset))
        throw std::invalid_argument("Attachment matrices must be finite and affine");
    const auto world = actorWorld * joint * offset;
    if (!attachment_detail::affine(world))
        throw std::invalid_argument("Attachment result is not finite");
    return world;
}
} // namespace raysynapse::animation
