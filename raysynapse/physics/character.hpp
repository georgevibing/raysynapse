#pragma once
// A kinematic character controller: stairs, slopes, moving platforms and crouching.
//
//     raysynapse::physics::Character hero(world, {.at = start});
//
//     world.update(seconds, [&](float tick) {
//         const auto& now = player.step(tick);        // RaySynapse::input
//         hero.move(way(now.stick(Do::move)) * 4.f);  // Metres a second.
//         if (now.pressed(Do::jump))
//             hero.jump();
//     });
//     draw(hero.where());
//
// The game sets the intended motion and every step of the world applies it. The intent stays until it changes, so
// calling move() once per frame is also valid.

#include "physics.hpp"

namespace raysynapse::physics {
struct CharacterSettings {
    glm::vec3 at{0};         // Position of the feet.
    float height = 1.8f, radius = .3f, crouched = 1.1f; // Metres.
    float stair = .4f;       // Maximum height of a step, up and down, m.
    float slope = .87f;      // Maximum walkable slope, radians. The character slides down steeper ones. 0.87 is 50 degrees.
    float mass = 80;         // Kilograms. Load on the body it stands on.
    float strength = 400;    // Maximum force on other bodies, N.
    float speedUp = 40, slowDown = 50, inAir = 10; // Acceleration, deceleration and acceleration in the air, m/s^2.
    float inAirStop = 2;     // Deceleration in the air without input, m/s^2. 0 keeps the horizontal speed of a jump.
    float gravity = 1, fall = 1; // Gravity factors while rising and while falling.
    float late = .1f, early = .1f; // Seconds. A jump is accepted this long after leaving an edge, and this long before landing.
    float smooth = .07f;     // Time constant with which where() smooths a stair, s.
    Id layer{}, material{};
    std::uint64_t tag = 0;   // User data.
};
struct Ground {
    Body body;               // Empty in the air.
    glm::vec3 at{0}, normal{0, 1, 0};
    Id material{};           // Material of the ground.
    bool steep = false;      // Steeper than CharacterSettings::slope.
    [[nodiscard]] explicit operator bool() const noexcept { return bool(body); }
};

class Character {
  public:
    explicit Character(World& world, const CharacterSettings& settings = {});
    ~Character(); // May run before or after the destructor of the world.
    Character(Character&&) noexcept;
    Character& operator=(Character&&) noexcept;

    // Input.
    void move(glm::vec3 velocity); // Velocity along the ground, m/s. The vertical component is used only while flying.
    void jump(float height = 1.1f); // Height in metres. Performed once, as soon as it is allowed.
    void cut();                    // Shortens the rise. Call it on release of the button for jumps of variable height.
    void crouch(bool on);          // Standing up is delayed until there is room.
    void fly(bool on);             // Disables gravity, for ladders, swimming and free flight.
    void push(glm::vec3 impulse);  // Impulse in N s. An upward component lifts the character off the ground.
    void place(glm::vec3 feet);    // Teleports the character.
    void settings(const CharacterSettings& settings); // Changes speeds, strength and times. The size does not change.

    // State.
    [[nodiscard]] glm::vec3 where() const; // Position of the feet for drawing. Interpolated between steps and smoothed over stairs.
    [[nodiscard]] glm::vec3 exact() const; // Position of the feet in the last step.
    [[nodiscard]] glm::vec3 velocity() const; // Actual velocity, including that of the ground.
    [[nodiscard]] glm::vec3 walking() const;  // Velocity relative to the ground, for animation.
    [[nodiscard]] bool grounded() const;
    [[nodiscard]] const Ground& ground() const;
    [[nodiscard]] float airborne() const; // Seconds since the last ground contact.
    [[nodiscard]] bool jumped() const;    // In the last update.
    [[nodiscard]] float landed() const;   // Landing speed in the last update, m/s, or 0.
    [[nodiscard]] float turned() const;   // Rotation of the ground in the last update, radians. Add it to the heading of the character.
    [[nodiscard]] bool crouched() const;
    [[nodiscard]] float height() const;
    [[nodiscard]] Body body() const;      // Body that represents the character in queries and triggers. Pass it to Filter::ignore.
    [[nodiscard]] const CharacterSettings& settings() const;
    // Draws the capsule (green on the ground, yellow in the air), the velocity, the ground contact and the speed as
    // text.
    void draw(render::DebugDraw& draws, const Picture& picture = {}) const;

  private:
    struct Walker;
    std::unique_ptr<Walker> walker;
};
} // namespace raysynapse::physics
