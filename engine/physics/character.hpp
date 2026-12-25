#pragma once
// Somebody who walks: up stairs, along slopes, on lifts and under low ceilings, without catching or trembling.
//
//     engine::physics::Character hero(world, {.at = start});
//
//     world.update(seconds, [&](float tick) {
//         const auto& now = player.step(tick);        // engine::input
//         hero.move(way(now.stick(Do::move)) * 4.f);  // Metres a second.
//         if (now.pressed(Do::jump))
//             hero.jump();
//     });
//     draw(hero.where());
//
// The game says what the character wants and the world moves it in each of its steps. It keeps what it wants until it is
// told something else, so calling once a frame works too.

#include "physics.hpp"

namespace engine::physics {
struct CharacterSettings {
    glm::vec3 at{0};         // Of the feet.
    float height = 1.8f, radius = .3f, crouched = 1.1f; // Metres.
    float stair = .4f;       // The highest step it walks up, and down without a fall.
    float slope = .87f;      // Radians. It slides down what is steeper. .87 is 50 degrees.
    float mass = 80;         // Kilograms. Presses on what it stands on.
    float strength = 400;    // Newtons it pushes with.
    float speedUp = 40, slowDown = 50, inAir = 10; // Metres a second in each second.
    float gravity = 1, fall = 1; // Factors, on the way up and on the way down. A `fall` of 1.5 feels heavier.
    float late = .1f, early = .1f; // Seconds. A jump counts this long after an edge, and before the ground.
    float smooth = .07f;     // Seconds in which where() glides over a stair.
    Id layer{}, material{};
    std::uint64_t tag = 0;   // Yours.
};
struct Ground {
    Body body;               // Empty in the air.
    glm::vec3 at{0}, normal{0, 1, 0};
    Id material{};           // For the sound of steps.
    bool steep = false;      // Too steep to stand on.
    [[nodiscard]] explicit operator bool() const noexcept { return bool(body); }
};

class Character {
  public:
    explicit Character(World& world, const CharacterSettings& settings = {});
    ~Character(); // Before or after the world.
    Character(Character&&) noexcept;
    Character& operator=(Character&&) noexcept;

    // What it wants.
    void move(glm::vec3 velocity); // Along the ground. Up and down count while it flies.
    void jump(float height = 1.1f); // Metres. Counts once, as soon as it can.
    void cut();                    // Ends the way up. Call it when the button is let go, and a short press jumps less high.
    void crouch(bool on);          // It stands up again as soon as there is room.
    void fly(bool on);             // Without gravity: ladders, water, a free look around.
    void push(glm::vec3 impulse);  // Newton seconds: a blast, a blow. Upwards it leaves the ground.
    void place(glm::vec3 feet);    // At once.
    void settings(const CharacterSettings& settings); // Speeds, strength and times. The size stays.

    // How it is.
    [[nodiscard]] glm::vec3 where() const; // The feet, to draw. Glides between steps and over stairs.
    [[nodiscard]] glm::vec3 exact() const; // In the last step.
    [[nodiscard]] glm::vec3 velocity() const; // How it really moved, with the lift it stands on.
    [[nodiscard]] glm::vec3 walking() const;  // The same without the lift. For the animation.
    [[nodiscard]] bool grounded() const;
    [[nodiscard]] const Ground& ground() const;
    [[nodiscard]] float airborne() const; // Seconds since it left the ground.
    [[nodiscard]] bool jumped() const;    // In the last update.
    [[nodiscard]] float landed() const;   // How fast it hit the ground in the last update, or 0.
    [[nodiscard]] float turned() const;   // Radians that the ground turned it in the last update. Add them to its heading.
    [[nodiscard]] bool crouched() const;
    [[nodiscard]] float height() const;
    [[nodiscard]] Body body() const;      // Stands for it in the world: rays and triggers find it. Give it to Filter::ignore.
    [[nodiscard]] const CharacterSettings& settings() const;
    // Its outline, green on the ground and yellow in the air, where it goes, what it stands on, and its speed in words.
    void draw(render::DebugDraw& draws, const Picture& picture = {}) const;

  private:
    struct Walker;
    std::unique_ptr<Walker> walker;
};
} // namespace engine::physics
