#pragma once
// Secondary motion for loose parts of a character, such as a ponytail, ears, a tail or straps. A part is named by the
// joint where it starts. It follows the body with inertia, gravity and wind, and collides with it.
//
//     stage.swing(hero, {{.joint = "hair.1"}, {.joint = "strap", .stiffness = 1.5f}});
//
// Stage moves them in every update. Without Stage, make a Swing for each character and call apply() after the clip, the
// graph and IK, and before the skin. The parts need joints of their own, each below the one before it. The motion is
// visual only: the parts push nothing in the world.
// See docs/swinging-parts.md.

#include "animation.hpp"
#include "limbs.hpp"

#include <initializer_list>

namespace raysynapse::animation {
// One loose part, from the joint where it starts down to its last joint.
struct SwingPart {
    std::string joint{};
    // Pull back to its pose, in multiples of its weight. 0 hangs freely, 5 hardly moves. Short links and long parts take less:
    // a straight part of n links has its largest effect at about 1500 * (length of a link in metres) / n, 18 for five of 6 cm.
    // Above it stiffness and gravity are reduced together.
    float stiffness = .6f;
    float drag = .12f;     // Fraction of its velocity relative to the body that it loses in 1/60 s, 0 to 1.
    float gravity = 1;     // Multiple of 9.81 m/s^2.
    float radius = .015f;  // Distance that it keeps from the body, in metres.
    float limit = glm::pi<float>(); // Maximum angle of each joint to its pose, in radians.
    bool collides = true;  // Collides with the body.
    bool operator==(const SwingPart&) const = default;
};

// Chains for these parts, over the capsules of the body: fitLimbs(rig, bodyTriangles(rig, triangles, parts)). Where
// a joint has several below it, each of them goes on as a part of its own. Throws std::invalid_argument, naming the
// joints that exist, for a joint that the rig does not have, and for numbers out of range.
[[nodiscard]] SwingSetup makeSwing(const Rig& rig, std::span<const SwingPart> parts, std::span<const Limb> body = {});
// The triangles that none of the parts move, so that a capsule around the head leaves out the ponytail.
[[nodiscard]] std::vector<std::uint32_t> bodyTriangles(const Rig& rig, std::span<const std::uint32_t> triangles, std::span<const SwingPart> parts);

class Swing final : public Finish {
  public:
    // Rig::swing holds what the model file says, for example a VRM avatar. Copies what it needs and allocates here
    // only. Throws std::invalid_argument for a setup that does not fit the rig.
    explicit Swing(const Rig& rig) : Swing(rig, rig.swing) {}
    Swing(const Rig& rig, const SwingSetup& setup);

    // Velocity of the air in world space, in metres per second. It stays until the next call. Vary it for gusts.
    void wind(const glm::vec3& metresPerSecond);
    [[nodiscard]] const glm::vec3& wind() const { return wind_; }
    // Drag of the air, in 1/s. It brings the parts to the velocity of the wind and limits a free fall to gravity / air,
    // about 6 m/s by default. 0 is no air, and no wind either.
    void air(float perSecond);
    [[nodiscard]] float air() const { return air_; }
    // Resets all motion. The parts continue from their pose. Use it, or Frame::jumped, when the character is moved to
    // another place: every other change of position is motion, at any speed.
    void rest() { fresh_ = true; }
    [[nodiscard]] std::size_t chains() const { return chains_.size(); }

    void apply(Player& player, const Frame& frame) override;

  private:
    struct Link {
        std::uint32_t bone = 0;
        float stiffness = 0, drag = 0, radius = 0, limit = 0;
        glm::vec3 pull{0};     // Gravity, in m/s^2.
        glm::vec3 support{0};  // Acceleration that balances gravity in the modelled shape, in the space of the base.
        float load = 0;        // Largest tension from these three, here and in the links after it, in m/s^2.
        std::uint32_t firstReach = 0; // In reach_, one for each body of the chain.
        // Of this frame, in the space of the base.
        glm::quat turn{1, 0, 0, 0}, own{1, 0, 0, 0}; // From the link before, and as the pose has it below its parent.
        glm::vec3 axis{0, 1, 0}, offset{0}; // Toward its end. The offset counts for the first link only.
        float length = 0;
        // Of the end of the link, in the world.
        glm::vec3 end{0}, speed{0};
        // Of one step.
        glm::vec3 next{0}, way{0, 1, 0}, along{0, 1, 0};
        float above = 0, tension = 0;
    };
    struct Chain {
        std::vector<Link> links;
        std::vector<std::uint32_t> bodies;
        int base = -1;  // Joint that carries it. -1: the character itself.
        int last = -1;  // Joint at the end of the last link, or none with a tip.
        glm::vec3 tip{0};
        bool anchored = true;
        bool feeds = false; // A later chain hangs from this one.
        glm::mat4 before{1};
    };
    struct Body {
        SwingBody shape;
        glm::vec3 a[2]{}, b[2]{}; // Before and now, in the world.
        float radius = 0;
    };
    std::vector<Chain> chains_;
    std::vector<Body> bodies_;
    std::vector<float> reach_;
    std::vector<int> parents_;
    glm::vec3 wind_{0};
    float air_ = 1.6f;
    bool fresh_ = true;
    void move(Chain& chain, const glm::mat4& base, float placed, float seconds, bool still);
};
} // namespace raysynapse::animation
