# Walk through a level that is solid

Make every wall, stair and floor of the level that `game.json` names solid, and walk through it with a character that climbs steps, jumps and crouches. See [a character that walks](../walking.md).

```cpp
#include "host/world.hpp"

#include <raysynapse/physics/character.hpp>
#include <raysynapse/physics/stage.hpp>

struct Walk {
    raysynapse::physics::World solid;
    raysynapse::physics::Props props;
    raysynapse::physics::Character hero;

    // Once, after the host::World is there. The level must be loaded.
    Walk(host::World& world, glm::vec3 start) : props(solid, world.stage), hero(solid, {.at = start}) {
        raysynapse::physics::LevelBodies bodies(world.level->file(), solid);
        bodies.make();
        bodies.add(solid);
        bodies.follow(props, *world.level, solid); // What has a mass or is driven moves its object.
    }

    // Once a frame. `way` is where the stick points, seen from the camera: views->way(player.stick(Do::move)).
    glm::vec3 update(const host::Input& input, glm::vec3 way, float seconds) {
        hero.move(way * (input.down(host::Key::shift) ? 6.f : 3.5f));
        if (input.pressed(host::Key::space))
            hero.jump(1.2f);
        hero.crouch(input.down(host::Key::e));
        solid.update(seconds);
        props.show();
        return hero.where(); // The feet. Put the model and the camera here.
    }
};
```

Link `RaySynapse::physics` and set `RAYSYNAPSE_BUILD_PHYSICS` as the [guide](../physics.md#use-it) shows.

## What you should see

The player walks up stairs without a jolt, stops at walls, falls off edges and slides down what is too steep. A crate with `mass` set to 20 in Blender moves when you walk against it.

## Likely mistakes

- **Drawing at `exact()`**: it moves 60 times a second. `where()` moves with every frame.
- **Falling at the start**: `start` is inside the floor. Put it a little above.
- **Making it before the level is loaded**: `world.level` is null without `"level"` in `game.json`.
- **A tree or a fence stops the player where nothing is**: set `collider` to `none` or `box` in Blender.
