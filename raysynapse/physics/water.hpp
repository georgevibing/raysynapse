#pragma once
// A box of water: buoyancy, drag and flow for the bodies in it.
//
//     raysynapse::physics::Water lake(world, {.minimum = {-50, -8, -50}, .maximum = {50, 0, 50}});
//
//     world.update(seconds);
//     for (const auto& splash : lake.splashes()) spray(splash.at, splash.speed);
//     hero.fly(lake.depth(hero.where()) > 1.3f);
//
// The module draws nothing. Render a surface at the height that surface() returns.
//
// CMake: RaySynapse::physics.
#include "physics.hpp"

namespace raysynapse::physics {
struct WaterSettings {
    glm::vec3 minimum{-1e4f, -1e3f, -1e4f}, maximum{1e4f, 0, 1e4f}; // The surface is the top of the box. The default is a sea at y = 0.
    float density = 1000;  // Kilograms per cubic metre. Sea water has about 1025.
    glm::vec3 flow{0};     // Velocity of the water, m/s.
    float drag = .5f;      // Drag coefficient for linear motion. 0 is none.
    float spinDrag = .3f;  // Coefficient of the angular drag.
    // Height of the surface above maximum.y at a position and a time, m. Evaluated once in each step for every body above
    // or in the water and four more times for an awake one, so it must be a pure function of its arguments. Positions do
    // not include World::shift. Use seconds() to draw the same waves.
    std::function<float(glm::vec2 at, double seconds)> waves{};
    Layers layers{};       // Layers that the water acts on.
};
struct Splash {
    Body body{};
    std::uint64_t tag = 0;
    glm::vec3 at{0};
    float speed = 0;       // Downward speed on entry, m/s. 0 when the body left.
    bool entered = true;   // False when the body left the water.
};

class Water {
  public:
    explicit Water(World& world, const WaterSettings& settings = {});
    ~Water(); // May run before or after the destructor of the world.
    Water(Water&&) noexcept;
    Water& operator=(Water&&) noexcept;

    void level(float height);  // Sets the height of the surface without waves.
    void flow(glm::vec3 velocity);
    [[nodiscard]] float surface(glm::vec3 at) const; // World-space y of the surface at the x and z of `at`, with waves.
    // Depth of `at` below the surface, m. 0 or less above the water and outside the box.
    [[nodiscard]] float depth(glm::vec3 at) const;
    [[nodiscard]] double seconds() const; // Time to evaluate the waves at for the current frame.
    [[nodiscard]] std::span<const Splash> splashes() const; // Since the last update.
    [[nodiscard]] std::vector<Body> inside() const; // Bodies in the water, including sleeping ones.
    [[nodiscard]] const WaterSettings& settings() const;
    // Draws the surface near the camera and the bodies in the water.
    void draw(render::DebugDraw& draws, const Picture& picture = {}) const;

  private:
    struct Pool;
    std::unique_ptr<Pool> pool;
};
} // namespace raysynapse::physics
