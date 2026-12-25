#pragma once
// Water that carries what is lighter than itself, takes it along and slows it down.
//
//     engine::physics::Water lake(world, {.minimum = {-50, -8, -50}, .maximum = {50, 0, 50}});
//
//     world.update(seconds);
//     for (const auto& splash : lake.splashes()) spray(splash.at, splash.speed);
//     hero.fly(lake.depth(hero.where()) > 1.3f);
//
// It has no picture. Draw a surface of yours at surface().
//
// CMake: engine::physics.
#include "physics.hpp"

namespace engine::physics {
struct WaterSettings {
    glm::vec3 minimum{-1e4f, -1e3f, -1e4f}, maximum{1e4f, 0, 1e4f}; // The surface is at the top. By default, a sea at 0.
    float density = 1000;  // Kilograms in a cubic metre. The sea has 1025, oil 850.
    glm::vec3 flow{0};     // Metres a second: a river.
    float drag = .5f;      // How much it slows down what moves through it. A ship has less, a crate more.
    float spinDrag = .3f;  // The same for what turns.
    // How far the surface is above the top at this place and time. Draw the same waves at seconds(). It runs often in each
    // step and must give the same answer for the same question. After World::shift it is asked for the old places.
    std::function<float(glm::vec2 at, double seconds)> waves{};
    Layers layers{};       // What it carries.
};
struct Splash {
    Body body{};
    std::uint64_t tag = 0;
    glm::vec3 at{0};
    float speed = 0;       // Metres a second towards the surface.
    bool entered = true;   // Or it came out.
};

class Water {
  public:
    explicit Water(World& world, const WaterSettings& settings = {});
    ~Water(); // Before or after the world.
    Water(Water&&) noexcept;
    Water& operator=(Water&&) noexcept;

    void level(float height);  // Of the surface: a tide, a lock, a cellar that fills up.
    void flow(glm::vec3 velocity);
    [[nodiscard]] float surface(glm::vec3 at) const; // Its height above or below this place, with the waves.
    // How many metres `at` is under water. 0 or less in the air and beside the water.
    [[nodiscard]] float depth(glm::vec3 at) const;
    [[nodiscard]] double seconds() const; // The time for the waves in the picture of now.
    [[nodiscard]] std::span<const Splash> splashes() const; // Since the last update.
    [[nodiscard]] std::vector<Body> inside() const; // Who is in it now, also when it sleeps.
    [[nodiscard]] const WaterSettings& settings() const;
    // The surface with its waves near the eye, and who is in it.
    void draw(render::DebugDraw& draws, const Picture& picture = {}) const;

  private:
    struct Pool;
    std::unique_ptr<Pool> pool;
};
} // namespace engine::physics
