# Look back at what just happened

A guard walks through a wall, and before you can look, the moment is gone. This tool keeps the debug shapes of the last twenty seconds, with the values and notes that you give it. Press a key: the game pauses, and you go back frame by frame to the moment it went wrong.

## Turn it on

**It is off by default.** Turn on [debug shapes](debug-draw.md#turn-it-on) in `raster.hpp` and CMakeLists.txt first, and give your game a [`TimeControl`](pause-and-inspect.md#pause-step-and-slow-down). Include `<raysynapse/render/debug-history.hpp>` and `<raysynapse/input/time-keys.hpp>`, and add one member in `main.cpp`:

```cpp
raysynapse::render::DebugHistory before;
```

In `update`, give it its keys:

```cpp
raysynapse::input::drive(before, clock, *host::devices);
```

In `draw`, say what you want to know. Then draw what it returns instead of your own list:

```cpp
before.value("speed", speed);
if (sawPlayer)
    before.note("The guard saw the player");
auto& shown = before.show(draws, clock.seconds(), {width, height});
effects.debugDraw = &shown;
```

Hold **comma** to go back and **period** to go forward. **P** lets the game go on. The picture shows the shapes of that frame, and below it a bar for the time, a mark for each note and a graph for each value.

Try it in [Physics Yard](../examples/physics-yard/README.md): press **4** for the shapes and **1** to throw a ball at the wall, then hold comma.

### From the console or a script

`raysynapse::render::addCommands(console, before, clock)` adds `back 60`, `forward 10` and `now` to the [console](console.md). Each answers with the values and notes of the frame, so an agent can read them. `before.csv()` has all frames as a table.

### What to draw

Draw what the game believes and not only what is there: where a guard thinks the player is, the ray that asked if the ground is near, the way that was planned. [The shapes of the physics](physics.md) are a good start.

## Cost

Shapes that stay the same are kept once. A game with some hundred moving lines needs about 10 MB and a hundredth of a millisecond a frame. All solid shapes of Physics Yard, 60,000 lines and faces, take 64 MB and about 1.5 ms. The profiler shows it as `Debug history`.

## Limits

- **The game itself does not go back.** You see its shapes over the scene as it is now. To bring back bodies too, keep [physics saves](physics-saves.md), as Physics Yard does behind **Q**.
- **It keeps 1,200 frames and 64 MB.** The two numbers in its constructor change that. When the memory is full, some older frames lose their shapes and show those of the frame before. The bar then says how much older they are. Values and notes stay.
- **32 values, and 16 notes a frame.** `leftOut()` counts the rest. The bar shows as much of the notes as fits. `text()` and `csv()` have all of it.

## When it fails

- **Nothing happens on comma.** `drive` comes too late or not at all, or the player writes in the console.
- **It jumps back to now.** The time that you give to `show` goes on. Use `clock.seconds()`.
- **The shapes are missing.** They were drawn after `show`, or their group is hidden.
- **`back needs a whole number of frames from 1`.** Write `back 60`.
