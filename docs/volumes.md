# Live fire and smoke

Give the renderer a box, say where gas comes in, and a fire burns there. The flame licks around logs, leans in the wind, tears when somebody runs through it, lights its own smoke and drives the lamps beside it. One call a frame, up to sixteen fires, on Windows and in the browser.

## Turn it on

**Fire is off** until you reserve room for it, because each fire takes graphics memory. In `CMakeLists.txt` add `raysynapse_stage_volumes(game)` after `raysynapse_stage_fog(game)`. In `prepared()` of `raster.hpp` add `q.volumes = 4;` for up to four fires at once. In your loop set the same field before creating the Pipeline. Then call `pipeline->setVolumes` once a frame, after `setLights` and before `draw`. An empty list puts every fire out at once. Remove the field to give the memory back.

### A first fire

Everything is in metres and seconds, in the world. This burns on the ground at the origin and lights it.

```cpp
#include <raysynapse/device/pipeline.hpp>
using namespace raysynapse;

gpu::Quality q{.photometric = true};
q.volumes = 4;
gpu::Pipeline pipeline(scene, config, q);

// Each frame:
const render::lights::Light lamp{.position = {0, .5f, 0}, .range = 8, .intensity = {4, 1.6f, .4f}};
pipeline.setLights(std::span(&lamp, 1));

const gpu::VolumeSource gas{.a = {-.12f, .1f, 0}, .b = {.12f, .1f, 0}, .radius = .08f};
const unsigned lit = 0; // The lamp above follows this flame.
const gpu::Volume fire{.lower = {-.4f, 0, -.4f}, .upper = {.4f, 1.6f, .4f},
                       .sources = std::span(&gas, 1), .lamps = std::span(&lit, 1), .lampScale = 4};
pipeline.setVolumes(std::span(&fire, 1), seconds); // Seconds since the last frame.
pipeline.draw(view, light, fx);
```

The lists are read during the call. Fill them again each frame, or keep them. [Fires](../examples/fires/README.md) has a log fire, a yard of burning barrels and a car on burning tyres to copy from.

### Shape the fire

| Field of `Volume` | Default | What it changes |
| --- | --- | --- |
| `lower`, `upper` | 0.8 × 1.6 × 0.8 m | The box. Leave room for the smoke. It thins out towards the sides and the top |
| `sources` | none | Where gas comes in, at most 8: a line with a radius, a direction, a strength, and shares of fuel, heat and soot |
| `solids` | none | What stops the gas, at most 16: capsules, cylinders and turned boxes. `burn` lets their skin feed the flame |
| `pattern` | none | A small picture of where burning solids let gas out, for cracks in bark |
| `movers` | none | What pushes the gas: limbs, wheels, a falling beam. The 16 with the most effect count. `moversSkipped` in `volumeState()` has the number of others that reach the box |
| `wind` | 0 | Metres a second. Change it each frame for gusts |
| `scale` | from the box | Size of the fire. A barrel needs about 0.75. Set it when the box is wide only for the smoke |
| `rise`, `cooling` | 1 | More rise and less cooling make a taller flame |
| `turbulence`, `roll` | 1 | How much the gas is stirred, and how much smoke curls over |
| `fade` | 1 | How fast smoke thins out. Near zero for a column that hangs |
| `sharp` | on | Keeps thin flames sharp. Off costs less |

For smoke alone, use a source with `fuel = 0`, a little `heat` and `soot = 1`. To put a fire out, turn `strength` down to zero and keep the volume in the list until the smoke has gone. Raise it to light the fire again.

### Colour it

`flame` holds three colours from the cool edge to the hot core, the small blue flame at the foot, `brightness`, and `haze`, which bends what you see through hot air. `smoke` holds the `albedo`, the `density`, how much light goes on `forward`, and `firelight`, how strongly its own flame lights it. Turn `lampScale` up for a brighter floor and the smoke stays as it is. The defaults are a wood fire at night. Dark rubber smoke has an albedo near `.05f`, steam near 1.

The sun, the environment, the flame itself and the four strongest lamps nearby light the smoke. All of them reach it through the smoke in between, and the sun and lamps through their [shadows](sun-shadows.md) too.

### Light the ground with it

Name up to four lamps in `lamps`. Each takes its brightness from the flame around it on the graphics card, so the ground flickers with the fire you see. It keeps your position, range and colour. At a `lampScale` of 1 it gives the light of the flame as drawn, which is dim, because no screen shows a flame as bright as it is. Use 4 to 8 at night. Where fire does not draw, a lamp keeps the intensity you gave it.

### Sparks and ash

Set `sparks.count`, up to 1024, for glowing flecks and flakes of ash. They start where fuel comes in, ride the gas, bounce off solids, go dark and leave the box.

### Pause, step and repeat

Pass zero seconds to hold the gas still. It draws as before. Pass `1.f / 60` once for a single step. `reset` starts again with clean air. The same list and the same seconds give the same fire each time. Change `seed` for another one, and `id` when the order of the list changes, so each fire keeps its gas.

### Fires far away

A fire that is small on screen or out of sight takes half or a quarter of its steps. Set `steady` to keep them all, for a flame that must match in two places. `volumeState()` counts the slowed ones.

## Cost

Memory is about 58 bytes a cell. `Quality::volumeCells` is the most a fire may take, 524,288 by default, which is 30 MB each. `Volume::cells` lowers it for one fire. Graphics time follows the cells and the pixels that the box covers. On a fast desktop card the default costs about 1 ms for one fire that fills the view, and about as much for five across a yard. The [record](progress.md#live-fire-and-smoke-on-the-stock-pipeline) has the numbers.

On Direct3D 12 the distance to the solids takes two half-float channels, four bytes a cell. A volume then needs about 54 bytes a cell. Vulkan and WebGPU keep four channels there, with the same precision and result.

- **Start with fewer cells.** 65,536 is enough for a barrel ten metres away. Use the full number for a fire that the player stands beside.
- **Draw nothing for nothing.** An empty list costs no time. Memory comes with the first fire in each place.
- **Keep boxes tight.** Cells are cubes, so a wide box spends them on air.
- **Heat haze.** The renderer makes the scene copy only when a visible volume bends light. It costs eight bytes per scene pixel and stays available for later views. A larger view without haze leaves its size alone.

## Limits

The [volume schedule](../raysynapse/device/passes/volume.hpp) separates simulation from lighting and the final transparent layers. Each active simulation step includes nine pressure sweeps. A change to the distance order of two fires must keep each simulation in its own slot. Run `ctest -R "raysynapse-(volume|smoke)-schedule-tests" --output-on-failure` in a test build for the dispatch checks.

- **On a weaker device** the renderer draws the reduced version: the same gas in an eighth of the cells, at most 65,536, with fewer steps along a ray. It is softer and costs a quarter. Ask for it with `Quality::volumeTechnique`, for example at a low level. It also takes over when graphics memory runs out. With no room for that either nothing draws, and the lamps keep their own intensity. `Pipeline::volumeState()` gives the `technique` and the `reason`.
- **In a browser a new fire starts a few frames late.** The browser first says whether it has memory. `volumeState().waiting` counts such fires, and their lamps keep your intensity. `hazeWaiting` counts those that burn before their heat haze.
- **Boxes follow the axes of the world.** Turn the sources and the solids inside.
- **Smoke does not shade the ground.** It shades itself.
- **Nothing thinner than a cell stops gas.** A cell is 1.25 cm in the default box.
- **Reflections** show fire on glossy floors from what is on screen, as for glass. A floor of middling roughness can show grain near a bright flame. [Mirrored views](reflections.md) draw no fire.
- **Fire is a picture, not a forecast.** It cannot tell how a real fire spreads.

### Which features work together

For glass, sort each volume by the centre of its box. A plume behind a pane can reach the pane through the scene copy. A plume in front uses fresh depth. Separate the boxes on either side of a window if both parts of a flame must show. The shared copy cannot represent every interval between overlapping windows. See the [glass limits](surfaces.md#limits).

Weather fog and the clear-air atmosphere attenuate fire and smoke even when the local fog grid is disabled. A cloud shadow or wet ground alone does not dim the flame. To check a change in visibility, compare the same paused flame with the weather cleared.

Use photometric raster with one or four scene samples. Fire works with [bloom](finish.md), [automatic exposure](exposure.md), [temporal scaling](lighting-motion.md), [fog](fog.md), many lamps, shadow pages, sun cascades, blended surfaces before and behind it, [glass](surfaces.md), terrain, contact shade, indirect light, orthographic cameras and render targets. The camera may stand inside the box. Ray tracing, the planetary atmosphere, live material maps and a second raster profile are refused by name.

## When it fails

- **Nothing burns.** Read `pipeline.volumeState()`. `off` comes with a reason. With `full`, check that a source lies inside the box, has a `strength` and gets seconds above zero.
- **`Set Quality::volumes`.** The pipeline has no room for the list. Reserve as many as you send, up to 16.
- **`raysynapse-volume-shaders` or a missing `volume-step` program.** Call `raysynapse_stage_volumes(my_game)` in CMake.
- **`Volume::lamps names a lamp`.** Call `setLights` first, with the lamps the numbers point at.
- **A field is refused.** The message names it and its range. The last good list stays, so the next frame still draws.
- **The flame is a short clump.** The box is wide for the smoke and the fire took its size from it. Set `scale`.
- **The flame is cut off.** It reaches the edge of the box. Raise `upper`, or `cooling`.

[Compiled example](../examples/fires/main.cpp) · [How it works](engineering/how-it-works.md#live-fire-and-smoke) · [How this was measured](progress.md#live-fire-and-smoke-on-the-stock-pipeline)
