# Break a wall

Throw a ball through a wall, shoot at a vase and blow up what is left. See [things that break](../breaking.md).

```cpp
#include <raysynapse/physics/stage.hpp>

#include <vector>

struct Site {
    raysynapse::physics::World& world;
    raysynapse::stage::Stage& stage;
    raysynapse::physics::Props props;
    raysynapse::physics::Breakables things;
    raysynapse::physics::Shards pictures;

    Site(raysynapse::physics::World& world, raysynapse::stage::Stage& stage) : world(world), stage(stage), props(world, stage), things(world), pictures(things, stage) {}

    // A wall of bricks that stands on `at`. `brick` is one metre wide, half as high, with its origin in the middle.
    raysynapse::physics::Thing wall(raysynapse::stage::Model brick, glm::vec3 at) {
        std::vector<raysynapse::stage::Object> bricks;
        for (int row = 0; row < 5; ++row)
            for (int i = 0; i < 6; ++i)
                bricks.push_back(stage.spawn(brick, glm::translate(glm::mat4(1), at + glm::vec3(float(i) - 2.5f, .25f + .5f * float(row), 0))));
        const raysynapse::physics::Cracks cracks(raysynapse::physics::piecesOf(stage, bricks, {at}));
        const auto thing = things.add(cracks, {.strength = 60, .carries = 2000}, {.at = at, .motion = raysynapse::physics::Motion::still, .mass = 900});
        pictures.add(thing, bricks);
        return thing;
    }
    void throwBall(raysynapse::stage::Model ball, glm::vec3 from, glm::vec3 way) {
        props.add(stage.spawn(ball, glm::translate(glm::mat4(1), from)), {.mass = 20, .velocity = way * 18.f});
    }
    void shoot(glm::vec3 from, glm::vec3 way) {
        if (const auto hit = world.ray(from, way * 100.f))
            things.hit(hit->body, way * 80.f, hit->at);
    }

    // Once a frame, before stage.update(). `crash` plays a sound and raises dust.
    template <class Crash> void update(float seconds, Crash&& crash) {
        world.update(seconds);
        things.update(seconds);
        for (const auto& one : things.broke())
            crash(one.at, one.impulse, one.pieces);
        props.show();
        pictures.show();
    }
};
```

## What you should see

The ball leaves a hole and flies on, slower. The bricks above the hole stay while others still hold them. When too few are left at the foot, the rest comes down.

## Likely mistakes

- **Nothing breaks**: `things.update` does not run, or the ball is too light for the strength. A ball of 20 kg at 18 m/s hits with 360 newton seconds.
- **The whole wall comes down at the first hit**: `strength` is far below the blow, or `carries` is below what the lowest bricks hold up.
- **Bricks float in the air**: they still hang on their neighbours. Lower `carries`.
