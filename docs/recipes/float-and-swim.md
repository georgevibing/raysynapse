# Float and swim

Drop crates into a lake with waves, and let the player swim through it. See [things that float](../floating.md).

```cpp
#include <raysynapse/physics/character.hpp>
#include <raysynapse/physics/stage.hpp>
#include <raysynapse/physics/water.hpp>

#include <algorithm>
#include <cmath>

// Draw the surface with the same function.
inline float ripples(glm::vec2 at, double seconds) {
    return .12f * float(std::sin(at.x * .7 + seconds * 1.4)) + .08f * float(std::sin(at.y * 1.1 - seconds * 1.9));
}

struct Lake {
    raysynapse::physics::World& world;
    raysynapse::physics::Props props;
    raysynapse::physics::Water water;
    raysynapse::physics::Character hero;

    Lake(raysynapse::physics::World& world, raysynapse::stage::Stage& stage, glm::vec3 shore)
        : world(world), props(world, stage), water(world, {.minimum = {-40, -6, -40}, .maximum = {40, 0, 40}, .waves = ripples}), hero(world, {.at = shore}) {}

    void drop(raysynapse::stage::Object crate) { props.add(crate, {.mass = 300}); }

    // Once a frame, before stage.update(). `way` is where the player wants to go, up to one metre long.
    template <class Splash> void update(float seconds, glm::vec3 way, Splash&& splash) {
        const float depth = water.depth(hero.exact());
        const bool swims = depth > 1.2f;
        hero.fly(swims);
        way *= swims ? 1.8f : 4.f;
        if (swims)
            way.y = std::clamp(depth - 1.4f, -1.f, 1.f) * 3;
        hero.move(way);
        world.update(seconds);
        for (const auto& one : water.splashes())
            if (one.entered && one.speed > 1)
                splash(one.at, one.speed);
        props.show();
    }
};
```

## What you should see

Crates of one cubic metre splash in, come up again and bob with three tenths of them under water. The player walks into the lake, starts to swim where it is deep, and walks out on the other side.

## Likely mistakes

- **Crates sink**: they weigh more than water. A crate of one cubic metre floats up to 1,000 kg.
- **The player walks on the ground of the lake**: the box of the water ends above it. Its `minimum` must be below the ground.
- **Crates do not follow the waves on the screen**: draw them at `water.seconds()`.
