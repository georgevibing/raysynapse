# Pause the game and look at one thing

Stop the game, move it on by one frame at a time or play it in slow motion, and fly around in the frozen scene. Point at any object and read what it is: its model, part, triangles, material, images and clip.

## Use it

### Pause, step and slow down

Give a `TimeControl` the real seconds of each frame, and move your game by what comes back:

```cpp
#include <raysynapse/render/time-control.hpp>

raysynapse::render::TimeControl clock;

// In each frame:
const float gameSeconds = clock.advance(realSeconds);
move(gameSeconds);            // Physics, animation, enemies.
camera.update(realSeconds);   // Still moves while the game stands still.
```

`clock.pause()` stops it, `clock.step()` moves a paused game by one sixtieth of a second, and `clock.speed(0.2f)` is slow motion.

With the [input module](input.md), one line gives it two keys, **P** to pause and **N** for the next frame:

```cpp
#include <raysynapse/input/time-keys.hpp>

raysynapse::input::drive(clock, devices);
```

### Ask what a thing is

```cpp
#include <raysynapse/stage/inspect.hpp>

if (const auto ray = camera.ray(.5f, .5f))          // The middle of the picture.
    if (const auto hit = stage.pick(*ray))
        raysynapse::stage::draw(shapes, stage, *hit);   // Your DebugDraw.
```

A box appears around the object, and the words stand in a corner:

```text
Wall
Part 1 of 2, 20.52 m away
At 0.62 0.01 -13.88
4 triangles
Material Concrete
Roughness 0.85, metal 0.00
Colour image 256 x 256, srgb8
```

`describe(stage, hit)` returns the words alone. `stage.info(object)` and `stage.part(object, number)` return the same as data. [Shapes and words](debug-draw.md) says how to turn on `DebugDraw`.

### In the console

With a [console](console.md), these add the commands `pause`, `step`, `speed` and `what`:

```cpp
raysynapse::render::addCommands(console, clock);
raysynapse::stage::addCommands(console, stage, [&] { return camera.ray(.5f, .5f); });
```

Try all of it in [Physics Yard](../examples/physics-yard/README.md) with **P**, **N** and **I**. The backtick key starts the free camera.

## Cost

`TimeControl` costs nothing. `pick` reads each triangle of the objects whose box the ray crosses, so ask once a frame and not a thousand times.

## Limits

- **Only what uses the game's seconds stops.** An effect that reads the clock of the computer goes on.
- **A step has a fixed length.** Set `stepSeconds` when your game runs at another rate.
- **A high speed makes long steps.** Divide what `advance` returns when your simulation needs short ones.
- **Only a stage can be asked.** Terrain, particles and your own draws are not on it. The [physics](physics.md) has its own rays.
- **`what` sees the finest triangles**, also when a simpler version is drawn far away.

## When it fails

- **The game jumps after a pause.** Something counts the real seconds. Give it those that `advance` returns.
- **`Nothing`.** The ray met no object on the stage. Hidden and clear ones are passed over.
- **`A model without a name`.** Give `stage.load` a name as its second argument.
- **`TimeControl::speed must be finite and not negative`.** Time does not run backwards here. [Physics saves](physics-saves.md) can.
