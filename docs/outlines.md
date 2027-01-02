# Outlines around objects

Draw a line around a character, a tool or a door, so the player finds it at once. Where a wall stands in front, the line and a tint can show the shape behind it. The line has the same width near and far, and light, exposure and bloom leave its colour alone.

## Turn it on

**Outlines are off by default** because each outlined object is drawn once more. In `raster.hpp`, after `q.outputPass = true;` in `quality`, add `q.outlineSamples = 4;`. After the line that starts with `fx.finish =` in `frame`, add `fx.outlines[0] = {.hiddenLine = {1, .5f, .1f, 1}, .hiddenFill = {1, .5f, .1f, .35f}};`. Add `raysynapse_stage_outlines(game)` to CMakeLists.txt. In `main.cpp`, at the end of the constructor and of `reload`, add `(void)world->stage.outline(world->models.front().object, 1);`. Walk behind something: the player's shape shows through it. Call `outline` with 0 to stop.

### In your own loop

Reserve the feature when you create the pipeline and stage its programs with `raysynapse_stage_outlines(my_game)`.

```cpp
raysynapse::gpu::Quality q{.photometric = true};
q.outlineSamples = 4; // Smooth edges. 1 is cheaper and keeps whole pixels.

raysynapse::gpu::Effects fx;
fx.outlines[0] = {.hiddenLine = {1, .5f, .1f, 1}, .hiddenFill = {1, .5f, .1f, .35f}}; // The player, behind things.
fx.outlines[1] = {.line = {1, 1, 1, 1}, .width = 3};                                 // What can be picked up.
```

Then say which objects have which outline. With [Stage](stage.md):

```cpp
stage.outline(player, 1); // fx.outlines[0]
stage.outline(lever, 2);  // fx.outlines[1]
stage.outline(lever, 0);  // None.
```

Without Stage, set `style.outline` to the same number in the `configure` of your draw policy. There are 7 outlines in a frame, and any number of objects can share one.

### Choose what shows

Colours are red, green, blue and strength, from 0 to 1, as on the [HUD](display.md). A strength of 0 leaves that part out, and all of them start at 0.

| Field | What it draws |
|---|---|
| `line` | The line where the object is in sight |
| `hiddenLine` | The line where something stands in front |
| `fill` | A tint over the object in sight, for example for a hit or a selection |
| `hiddenFill` | The shape behind what stands in front |
| `width` | Width of the line in pixels of the picture, 0.5 to 254. The default is 2 |

`Effects::outlineMargin` is how far in front something must stand to count, 0.05 metres by default. Raise it when feet in grass or a hand on a wall show as hidden.

Several objects with the same number share one line around all of them, so a character made of ten parts has one outline. Give two characters different numbers to keep a line between them. `Pipeline::outlineState()` says how many draws were outlined and which part of the picture that took.

## Cost

You pay for the triangles of the outlined objects a second time, and for three short passes over the rectangle of the picture that holds them. Far away that is close to nothing. An object that fills the screen, or two at opposite corners, takes the whole screen, still about a tenth of a millisecond at 1920 × 1080 on a fast card. A wider line reads more pixels.

The images are as large as that rectangle too: 22 bytes a pixel with four samples and 10 with one. A character 300 by 600 pixels takes about 6 MB. A frame without an outlined object in view skips all of it. [How it works](engineering/how-it-works.md#outlines-around-objects) describes the passes.

## Limits

- **Glass, smoke and other see-through surfaces hide nothing.** An object behind them counts as in sight.
- **A shape is what its shadow pages show.** Moved vertices and cutout holes are followed. A see-through object is outlined as if it were solid.
- **The line stops at the edge of the picture** and of a [second view](display.md).
- **Where two outlines meet, the higher number wins.** Inside a shape there is no line where one part covers another.
- **Not with ray tracing, a custom resolve or field programs.** Creating the pipeline fails and names the setting. There is no fallback to choose: the same passes run on Windows and in the browser. The forward `Device` draws without outlines.

## When it fails

- **`Effects::outlines` names `Quality::outlineSamples`.** Set it to 1 or 4 when you create the pipeline.
- **A shader file starting with `outline-` is missing.** Add `raysynapse_stage_outlines` to CMakeLists.txt and build again.
- **`Effects::outlines[0].width is 300. Use 0.5 to 254 pixels`** and messages like it name the entry and the field. Every entry is checked, also when no object uses it.
- **`DrawStyle::outline` or `Stage::outline` is refused.** Numbers go from 1 to 7, and 0 is none.
- **Nothing shows.** Every strength is 0, the object has another number, or `outlineState().draws` is 0 because it is out of view. An object in full sight shows only `line` and `fill`. In a browser outlines also wait until their programs are compiled, and `outlineState().draws` is 0 until then. `Pipeline::compiling()` counts the programs that are still on their way.
- **The outline of a character breaks up where it touches the ground.** Raise `Effects::outlineMargin`.
