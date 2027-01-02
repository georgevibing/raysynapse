#pragma once
// Facial animation: expressions, blinks, a gaze with small eye movements, a head that follows it, and mouth shapes
// for speech.
//
//     auto* face = stage.face(hero);
//     face->set("happy", .7f);        // An expression of the file, a shape key, or both sides: "mouthSmile".
//     face->look(player.eyes);        // A point in world space. lookAhead() ends it.
//     face->mouth(sounds.mouth(voice)); // Every frame during speech.
//
// Stage applies the face in every update, on top of the clip or graph that plays. Without Stage, call apply() after
// those and before the skin. The shape keys come from the model. findFace() knows the names of Apple's ARKit, of VRM
// avatars and of the usual 15 mouth shapes, and finds eyes, head and neck by the names of joints.
// See docs/faces.md.

#include "animation.hpp"

#include <optional>

namespace raysynapse::animation {
// The mouth shapes of speech (visemes), in the order that most tools use.
inline constexpr std::array<std::string_view, 15> MOUTH_SHAPES{"sil", "PP", "FF", "TH", "DD", "kk", "CH", "SS", "nn", "RR", "aa", "E", "ih", "oh", "ou"};

struct Blinking {
    float every = 4;     // Average seconds between two blinks. 0 is never.
    float close = .075f; // Seconds for the lids to close, to stay shut and to open.
    float shut = .035f;
    float open = .17f;
    float twice = .12f;  // Fraction of blinks that are double.
};
struct Gaze {
    float alone = glm::radians(8.f);  // Up to this angle only the eyes turn.
    float share = .8f;                // Fraction of the remaining angle that neck and head take over. 0 keeps the head still.
    float side = glm::radians(65.f);  // Maximum turn of the head to a side, and up or down.
    float tilt = glm::radians(30.f);
    float seconds = .45f;             // Time that the head takes to turn. The eyes arrive first.
    float restless = 1;               // Scale of the small eye movements around the target. 0 has none.
    float lost = glm::radians(115.f); // Beyond this angle to the side the character looks ahead.
};

// Maps a face to the joints and shape keys of a rig. findFace() fills it in. It can be corrected, or built from empty.
struct FaceSetup {
    std::vector<Expression> expressions; // Names that set() accepts besides the shape keys.
    int head = -1, neck = -1, leftEye = -1, rightEye = -1, jaw = -1; // Rig::bone(name). -1 is none. Left is the character's own.
    std::vector<ExpressionPart> blinkLeft, blinkRight;
    // Shape keys for eyes, or only their lids, that look toward the nose, away from it, up and down.
    std::array<std::vector<ExpressionPart>, 4> lookLeft, lookRight;
    std::array<GazeRange, 4> range{};
    std::array<std::vector<ExpressionPart>, 15> mouth; // In the order of MOUTH_SHAPES.
    float jawOpen = glm::radians(17.f);  // Turn of the jaw joint for the widest mouth, where no shape key opens it.
    float speech = 1; // Scale of the mouth movements.
    Blinking blink{};
    Gaze gaze{};
    glm::vec3 forward{0, 0, 1}, up{0, 1, 0}; // Of the model.
    std::uint32_t seed = 1; // Of blinks and small eye movements. The same seed gives the same sequence.
    float pixels = 5; // Distance between the eyes in the picture below which the shape keys of blinks, gaze and speech are left out. 0 never leaves them out.
};
[[nodiscard]] FaceSetup findFace(const Rig& rig);

class Face final : public Finish {
  public:
    // Copies what it needs of the rig and allocates here only. Throws std::invalid_argument for a shape key or a
    // joint that the rig does not have.
    explicit Face(const Rig& rig) : Face(rig, findFace(rig)) {}
    Face(const Rig& rig, FaceSetup setup);

    // Sets an expression or a shape key: 0 is off, 1 is full. It gets there in `seconds` and stays until it is set again.
    // A name without its side, such as "mouthSmile", moves left and right. Throws std::invalid_argument naming the ones
    // that exist.
    void set(std::string_view name, float amount, float seconds = .25f);
    void clear(float seconds = .25f); // Returns all of them to 0.
    [[nodiscard]] float amount(std::string_view name) const; // Its current value.
    [[nodiscard]] bool has(std::string_view name) const { return find(name) >= 0; }
    [[nodiscard]] std::vector<std::string> names() const; // Expressions first, then the shape keys.

    // Looks at a point in world space. Call it every frame for a target that moves.
    void look(const glm::vec3& at);
    void lookAhead(); // Removes the target. The small eye movements continue.
    [[nodiscard]] bool looking() const { return target_.has_value(); }
    void blink();     // Blinks now, in addition to the automatic blinks.
    // Sets each of MOUTH_SHAPES for speech, 0 to 1. Call it every frame. The mouth closes when the calls end.
    void mouth(std::span<const float> shapes);

    // Blinks, gaze and speech can change at run time. The rest is fixed.
    [[nodiscard]] Blinking& blinking() { return setup_.blink; }
    [[nodiscard]] Gaze& gaze() { return setup_.gaze; }
    void speech(float amount) { setup_.speech = amount; }
    [[nodiscard]] float speech() const { return setup_.speech; }

    void apply(Player& player, const Frame& frame) override;

  private:
    struct Key {
        std::uint32_t morph;
        float weight;
    };
    using Keys = std::vector<Key>;
    struct Look { // An expression, or a shape key by its own name.
        std::string name;
        Keys keys;
        float blink = 1, gaze = 1, speech = 1;
        float shown = 0, from = 0, to = 0, seconds = 0, passed = 0;
    };
    struct Eye {
        int bone = -1;
        glm::vec3 centre{0};  // Between the lids, in the space of the head.
        glm::mat3 rest{1};    // Turns the axes of the model into those of the joint at rest.
        std::array<Keys, 4> look;
        Keys lids;
        glm::vec2 shown{0}, off{0}; // Angles to the left and up, and what remains of the last eye movement.
    };
    FaceSetup setup_;
    std::vector<Look> looks_;
    std::array<Eye, 2> eyes_;
    std::array<Keys, 15> mouth_;
    std::array<float, 15> spoken_{}, wanted_{};
    glm::quat headRest_{1, 0, 0, 0}, jawAxis_{1, 0, 0, 0};
    glm::mat3 axes_{1}; // Left, up and forward of the model as columns.
    std::vector<float> added_;
    std::vector<int> parents_;
    std::optional<glm::vec3> target_;
    glm::vec2 head_{0}, headSpeed_{0}; // Angles to the left and up that the head has turned.
    glm::vec2 wander_{0};              // Offset of the gaze from its target in metres, or in radians without one.
    float fixed_ = 0;                  // Seconds until the next eye movement.
    float jump_ = 1, jumpSeconds_ = .03f; // Progress of the last eye movement, 0 to 1.
    glm::vec2 aimed_{0};
    float blinkIn_ = 2, blinkAt_ = -1;
    bool again_ = false, speaking_ = false, fresh_ = true, eyeKeysTurn_ = false;
    std::uint64_t random_;

    [[nodiscard]] int find(std::string_view name) const;
    [[nodiscard]] Keys keys(const Rig& rig, const std::vector<ExpressionPart>& parts) const;
    float chance();
    float lids(float seconds);
    void turnHead(Player& player, const Frame& frame, float amount);
    void turnEyes(Player& player, const Frame& frame, float amount);
};
} // namespace raysynapse::animation
