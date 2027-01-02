# A character that walks

Your hero walks up stairs, along slopes, over edges and onto lifts, and never trembles or gets stuck. Crouching, jumping, ladders and shoving crates are included. The game says where to go, and the character does the rest. It is part of the physics module.

## Use it

Add [physics](physics.md#use-it), then make a character and tell it what to do in each step:

```cpp
#include <raysynapse/physics/character.hpp>

raysynapse::physics::Character hero(world, {.at = start});

world.update(seconds, [&](float tick) {
    const auto& now = player.step(tick);            // The actions of RaySynapse::input.
    hero.move(forward(now.stick(Do::move)) * 4.f);  // Metres a second, in the world.
    if (now.pressed(Do::jump)) hero.jump();
    if (now.released(Do::jump)) hero.cut();         // A short press jumps less high.
    hero.crouch(now.down(Do::crouch));
});
stage.move(robot, place(hero.where(), heading));
```

`where()` is the place of the feet to draw at. It glides over stairs, so follow it with the camera. [The recipe](recipes/walk-the-level.md) is a whole player in 40 lines.

### Set the feel

| Setting | Default | What it does |
|---|---|---|
| `height`, `radius`, `crouched` | 1.8, 0.3, 1.1 m | The size |
| `stair` | 0.4 m | The highest step it walks up, and down without a fall |
| `slope` | 50 degrees | It slides down what is steeper |
| `speedUp`, `slowDown`, `inAir` | 40, 50, 10 | How fast it reaches the speed you ask for |
| `inAirStop` | 2 | How fast a jump slows down when nobody steers. 0 keeps its speed |
| `gravity`, `fall` | 1, 1 | Factors on the way up and down. 1.5 for `fall` feels heavier |
| `late`, `early` | 0.1 s | A jump still counts this long after an edge, and this long before the ground |
| `strength`, `mass` | 400 N, 80 kg | How hard it shoves crates and presses on what it stands on |

`jump(1.1f)` reaches exactly 1.1 metres, whatever the length of a step.

### Animate it

`walking()` is its speed without the lift below it. Give its length to the [animation graph](animation-graph.md), so feet do not slide. `grounded()`, `jumped()`, `landed()` and `airborne()` start the other clips. `ground().material` picks the sound of a step.

### Ride a lift

Move the lift with `world.drive`. The character stands still on it, walks at its own speed and keeps the speed of the lift when it jumps off. On a turntable, add `hero.turned()` to its heading.

### Climb, swim and float

`fly(true)` turns gravity off. The character then goes where `move` points, also up and down. Turn it on inside a trigger at a ladder, or where the [water](floating.md#swim) is deep.

## Cost

Under 0.01 ms a step for one character on uneven ground, and nothing on the graphics card. Fifty of them take about 0.15 ms, in a browser too.

## Limits

- **It stands upright.** Gravity points down, and a character does not walk on walls or ceilings.
- **It is a capsule.** Arms and swords pass through walls. Ask `world.sweep` for those.
- **It is no body that falls.** Its [ragdoll](ragdolls.md) does that.
- **Finding the way** around a corner is up to your game.

## When it fails

- **It does not climb a step.** The step is higher than `stair`, or there is no room for its head.
- **It slides down.** The ground is steeper than `slope`. `ground().steep` tells.
- **It does not stand up again.** Something is above it. It gets up as soon as there is room.
- **It walks through a wall.** Their layers ignore each other. Look at the shapes with `world.draw`.
- **It moves in jerks.** Draw at `where()`, not at `exact()`.
- **Its own ray hits it.** Pass `hero.body()` as `Filter::ignore`.

[Recipe](recipes/walk-the-level.md) · [Example](../examples/physics-yard/README.md) · [How this was measured](progress.md#add-physics) · [How it works](engineering/how-it-works.md#physics)
