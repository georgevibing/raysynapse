# Draw shapes and words in the world

See what your game thinks. Draw a guard's view, the way to a door, a blast radius or a name over each enemy, as lines or solid shapes, with one call each. Walls dim what is behind them, so you can tell where a shape is. Nothing blinks when physics runs slower than the picture.

## Turn it on

**Debug shapes are off by default** because a finished game rarely needs them. In `raster.hpp`, after `q.outputPass = true;` in `quality`, add `q.debugDraw = true;`. Add `raysynapse_stage_debug_draw(game)` to CMakeLists.txt. In `main.cpp`, include `<raysynapse/render/debug-draw.hpp>` and add the member `raysynapse::render::DebugDraw draws;` to the game. At the start of `update` add `draws.frame(seconds);` and `draws.sphere(position, 2);`. In `draw`, after the line that starts with `auto effects =`, add `effects.debugDraw = &draws;`. A ball of lines follows the player.

### Draw something

Call it anywhere in your game code. Every call takes a `DebugStyle` at the end:

```cpp
using raysynapse::render::DebugDepth;

draws.frame(seconds);                                              // Once, at the start of each frame.
draws.line(guard, player);                                         // One frame.
draws.sphere(blast, 6, {.color = {1, .3f, .2f, 1}, .fill = .3f});  // Solid, and you can look through it.
draws.arrow(from, to, {.width = 4, .seconds = 2});                 // Stays for two seconds.
draws.text(enemy + glm::vec3(0, 2, 0), "hungry\n12 hp");           // Faces the camera, as large near as far.
draws.box(low, high, world, {.depth = DebugDepth::always});        // Never dimmed.
```

| Call | Draws |
|---|---|
| `line`, `lines`, `arrow`, `ray` | Ways. `ray` marks where it hit and dims the rest |
| `cross`, `axes`, `grid` | Places and directions |
| `box`, `sphere`, `capsule`, `cylinder`, `cone` | Bodies. `cylinder` can narrow to a second radius |
| `circle`, `arc`, `plane`, `triangle`, `polygon` | Flat shapes. `arc` shows what somebody can see |
| `frustum`, `mesh` | What a camera sees, and your own triangles |
| `text` | Words in ASCII, with `\n` for a new line |
| `screenText`, `screenBox`, `screenLine` | The same at pixels of the picture, over everything else |
| `add` | Lines from elsewhere, or all shapes of another `DebugDraw` |

| Field of `DebugStyle` | Meaning |
|---|---|
| `color` | Red, green, blue and strength, 0 to 1 |
| `width` | Of the lines in pixels, up to 64. 0 leaves them out. The default is 2 |
| `fill` | How solid the faces are, 0 to 1. The default is 0, lines alone |
| `depth` | `faded` shows through walls dimmed, `tested` stops at them and `always` ignores them |
| `seconds` | How long it stays. 0 is one frame |
| `channel` | The group it belongs to |

### Draw from physics and other fixed steps

A fixed step does not run in every frame. Hold the result of `step()` while you draw from one:

```cpp
world.update(seconds, [&](float tick) {
    const auto inside = draws.step();       // What the last step drew goes now.
    draws.ray(muzzle, aim * 50.f, hit);     // Stays until the next step.
});
```

### See the colliders

```cpp
world.watch(true, true);                // Once. Also shows contacts, and rays that the game asks.
world.draw(draws, {.eye = camera.eye});
```

[Physics Yard](../examples/physics-yard/README.md) does this on key **4**. The colours are in the [physics guide](physics.md#see-it).

### See joints, lamps and sounds

One call shows what the engine already knows:

```cpp
#include <raysynapse/render/light-shapes.hpp>
#include <raysynapse/sound/debug-shapes.hpp>
#include <raysynapse/stage/inspect.hpp>

stage::drawJoints(draws, stage, hero, true); // Bones and joints as they stand now, with their names.
stage::drawBounds(draws, stage);             // A box around every object.
render::drawLights(draws, lamps);            // The list of setLights: how far each reaches, and the cone of a spot.
sound::drawVoices(draws, sounds);            // Every sound with a place: how loud, how far, or why nobody hears it.
```

### Switch groups

```cpp
const auto ai = draws.channel("ai"), sound = draws.channel("sound", false); // The second one starts hidden.
draws.line(guard, player, {.channel = ai});
draws.show(sound, true);
```

`channels()` lists them for a menu. `freeze(true)` keeps all shapes as they are while you fly around them. `enable(false)` turns everything off.

## Cost

A frame without shapes costs nothing on the graphics card. Shapes of all kinds go there in one draw, 48 bytes for each line or triangle. A box has 12 lines, a ball 96 and a letter about 5. Shapes outside the picture are left out before that. `Pipeline::debugDrawStats()` says how many were drawn.

A group that is hidden, and all calls after `enable(false)`, return at once. To leave the calls out of a release build, put your own `if constexpr` around them.

## Limits

- **65,536 lines and triangles, and 1,024 texts.** A shape that does not fit is left out whole and counted in `dropped`. What you draw on the screen has room of its own.
- **Letters are ASCII.** Every other character is a box. Use the [HUD](text.md) for real text.
- **Glass and smoke hide nothing**, because the picture keeps the distance of solid surfaces.
- **One thread for each `DebugDraw`.** Give each thread its own and `add` them once a frame. Between two WebAssembly modules, `take` and `put` hand over plain lists.
- **Not with ray tracing, a custom resolve or field programs.** Creating the pipeline fails and names the setting. The same drawing runs on Windows and in the browser, so nothing has to stand in for it. The forward `Device` has [lines on top of the picture](draw-tools.md) instead.

## When it fails

- **`Effects::debugDraw` names `Quality::debugDraw`.** Set it when you create the pipeline.
- **A shader file starting with `debug-draw-` is missing.** Add `raysynapse_stage_debug_draw` to CMakeLists.txt and build again.
- **Shapes pile up.** Call `draws.frame(seconds)` once a frame.
- **A shape is missing.** Look at `debugDrawStats()`. `refused` counts shapes with a number that cannot be drawn, such as a radius of 0, a colour above 1 or a position that is not a number. The game goes on without them. `culled` counts those outside the picture.
- **A shape never shows.** Its group is hidden, or `effects.debugDraw` is not set for this view.
