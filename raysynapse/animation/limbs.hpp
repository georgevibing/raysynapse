#pragma once

#include "animation.hpp"
#include "../render/body-shade.hpp"

// Capsules that follow the joints of a character, for Pipeline::setBodyShade.
namespace raysynapse::animation {
struct Limb {
    std::uint32_t bone = 0; // Joint of the rig that carries it.
    glm::vec3 a{}, b{};     // Ends in the space of that joint.
    float radius = 0;       // In the scale of the rig.
};

// Wrap the mesh of a rig in at most `most` capsules, 1 to 16. Works on any skeleton: each joint
// gets the capsule that fits the surface it moves, clothes included. Neighbours that lose least
// shape join until few enough are left, so fingers end up in a hand. `triangles` holds three
// vertex indices each, as the mesh is drawn. A coarse level of the mesh does as well. Allocates
// and takes some milliseconds, so call it while loading. Throws std::invalid_argument for an
// invalid rig, triangles that do not fit it or another count.
[[nodiscard]] std::vector<Limb> fitLimbs(const Rig& rig, std::span<const std::uint32_t> triangles, unsigned most = 15);

// Add the capsules of one posed character. `model` places it in the world. Give every character
// in the list its own body number. False, with nothing added, for a player that is not bound or
// joints it does not have.
bool appendCapsules(std::span<const Limb> limbs, const Player& player, const glm::mat4& model, std::uint32_t body,
                    std::vector<render::shade::Capsule>& out);
} // namespace raysynapse::animation
