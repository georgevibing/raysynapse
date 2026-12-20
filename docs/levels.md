# Build a level in Blender

Lay out a level in Blender, or in any tool that writes glTF, save it into your game's `levels/` folder and play it. The level holds scenery, lights, cameras and custom properties such as where the player starts. Objects that share a mesh are loaded once and drawn as copies. While `./dev` or `./dev --web` runs, saving the `.glb` again updates the running game in under two seconds and keeps the player where it is.

A new starter project already has a level: `levels/yard.glb`, named by `"level": "yard.glb"` in `game.json`. [examples/starter/yard.mjs](../examples/starter/yard.mjs) wrote it from boxes. Open it in Blender with **File > Import > glTF 2.0** to see how it is laid out, then replace it with your own.

## Try it

1. `./dev new my-game`, then `cd my-game` and `./dev`. The robot stands in the yard. Press **C** to look through the level's cameras one after another and once more to return to the player's.
2. Open `levels/yard.glb` in Blender, move a crate, and export over the file with the settings below. The crate moves in the game while you keep playing.
3. Export a file that cannot be used, for example one with a skinned character in it. The game keeps the last level and shows the reason with the object's name. Fix it and export again.

## Set up the scene

- **Units and axes.** Use metric units with a unit scale of 1, so 1 Blender unit is 1 metre. Blender's Z points up. The exporter turns it into glTF's +Y up when **+Y Up** is ticked, which is the default. The player walks on the ground plane at height 0.
- **Copies.** Duplicate an object with **Alt+D** (linked duplicate) when you want another copy of it. Linked duplicates share one mesh, so the game loads that mesh once and draws its copies together: one call per model while all its copies are on screen, a few more when some are out of view and culling splits the run. **Shift+D** makes a separate mesh, which costs another load and another draw. The import report lists the placements of every model.
- **Materials.** One material per mesh keeps a model at one draw for all its copies. Each extra material on a mesh adds a draw.
- **Transforms.** Moves, rotations, scale that differs per axis, parents and mirrored objects (a negative scale) are all kept. A mirrored copy faces the right way and its normal map's bumps turn with it, so a mirrored linked duplicate stays a copy of the same model.
- **Characters and moving things.** A level holds scenery. A skinned mesh in a level is refused by name: export characters into `models/` and place them from your game. An object with animation stands still where the file puts it, and the report names it.

## Lights

Use **Point**, **Spot** and **Sun** lights. The game reads them as [KHR_lights_punctual](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_lights_punctual) defines them: candela for point and spot lights, lux for the sun. The level file keeps these numbers. Nothing is scaled when the game loads it.

The starter's own sun is about 3 lux, and its exposure is set for that. Export with **Lighting Mode: Unitless** so Blender's numbers keep their proportions at that scale:

| In Blender | Unitless export | Standard export |
| --- | --- | --- |
| Sun, strength *S* | *S* lux | 683 × *S* lux |
| Point, power *P* watts | *P* / 4π cd | 683 × *P* / 4π cd |
| Spot, power *P* watts | *P* / 4π cd | 683 × *P* / 4π cd |
| Spot size *A*, blend *B* | outer cone *A* / 2, inner cone (*A* / 2)(1 − *B*) | the same |
| Custom Distance *R* | range *R* metres | the same |

So a sun of strength 3 and lamps of 100 to 200 W suit the starter. Standard (real-world) units also work if your game meters exposure, as the starter does on Medium and High. On Low the exposure is fixed, and a Standard export looks about 683 times too bright.

- A spot light lights fully inside its inner cone and fades to nothing at its outer cone. The fade is the squared ramp KHR_lights_punctual recommends. A spot wider than 180 degrees cannot be exported as glTF, and the import refuses a cone where the inner angle is not smaller than the outer one.
- **The sun.** The level's first sun replaces the sun in `game.json` while the level is shown. A level without a sun uses the one in `game.json`. Further suns are listed in the report and not shown.
- **How many.** Every quality preset draws up to 4096 point and spot lights. A level with more is refused at import, naming the count. Point and spot lights cast no shadows in the starter. Only the sun does.
- **Set colour on the Emission node in Blender 5.** Every light in Blender 5 has a node tree, whether you add it from **Add > Light** or from a script, and the glTF exporter reads the light's colour from that tree's **Emission** node. For a sun it reads the strength from that node too. The node starts white with strength 1, so a light coloured only in the light's panel exports white, and every sun exports at 1 lux. Select the light, open the **Shader Editor**, and set the Emission node's **Color**, and for a sun its **Strength**, to the values you want. Point and spot power still comes from **Power** in the light's panel. The same from a script:

  ```python
  emission = next(n for n in light.data.node_tree.nodes if n.type == 'EMISSION')
  emission.inputs['Color'].default_value = (*light.data.color, 1)
  if light.data.type == 'SUN': emission.inputs['Strength'].default_value = light.data.energy
  ```

  [blender-level.py](../examples/starter/review/blender-level.py) does this for its sun, lamp and spot, and [blender-level.mjs](../examples/starter/review/blender-level.mjs) checks that the level holds their colours and the sun's 3 lux. If the report shows every light white and the sun at 1 lux, the Emission nodes were left at their defaults.

## Cameras

Each camera keeps its name, its vertical field of view (from the focal length and sensor) and its clip start and end. The game's window sets the aspect ratio. In the starter, **C** cycles through the cameras in the order of the scene, then back to the player's camera. An orthographic camera keeps its width and height.

## Custom properties

Add custom properties under **Object Properties > Custom Properties**. They reach the game as typed values on the object's node:

| In Blender | In the level |
| --- | --- |
| Checkbox (boolean) | flag |
| Integer or float | number |
| String | text, up to 4096 bytes |
| Array of 1 to 16 numbers | numbers |
| A group of properties | each value, named `group.name` |

The engine gives them no meaning. Your game decides what they mean. The starter reads one: the object with `spawn` set to `player` is where the player starts and which way it faces. Use an empty for it. A value that cannot be kept, such as a list of text, is named in the report and left out. Pass physics hints such as `collider = box` the same way. The level has no colliders of its own.

## Export settings

**File > Export > glTF 2.0 (.glb/.gltf)**, then:

| Panel | Setting |
| --- | --- |
| Format | glTF Binary (.glb) |
| Include | **Custom Properties** on, **Cameras** on, **Punctual Lights** on (all three are off by default) |
| Transform | +Y Up on |
| Data > Mesh | Apply Modifiers on |
| Data > Lighting | Lighting Mode: **Unitless** (`'COMPAT'` in a script) |
| Data > Mesh | GPU Instances off |
| Animation | off |

The same export from a script, as [the Blender check](../examples/starter/review/blender-level.py) runs it:

```python
bpy.ops.export_scene.gltf(filepath='levels/yard.glb', export_format='GLB', export_yup=True,
    export_apply=True, export_cameras=True, export_lights=True, export_extras=True,
    export_import_convert_lighting_mode='COMPAT', export_animations=False, export_gpu_instances=False)
```

## Check the report

`./dev`, `./dev build` and `node engine/animation/level.mjs level.glb out.level` print what the level holds:

```text
levels/yard.glb imported as a level: 5 models, 21 placements, 6 lights, 2 cameras
levels/yard.glb: Crate: 8 placements, 1 draw each
levels/yard.glb: light "Gate spot": spot 60 cd, cone 14.3° to 25.8°, range 12 m
levels/yard.glb: camera "Overview": 51.6° high, 0.1 to 120 m
levels/yard.glb: "Spawn": spawn = "player"
```

If you expected one model and see several, an object was duplicated with Shift+D. If a light is far brighter than you expected, the export used Standard units. If every light is white and the sun is 1 lux, set the Emission nodes (see [Lights](#lights)). A refusal names the object and what to change, carries the problem code `RS-LEVEL-INVALID` ([problem codes](errors.md)) and leaves the last working level in the game. A `"level"` in `game.json` that names no file in `levels/` stops with `RS-LEVEL-MISSING`.

The [import support matrix](import-support.md) has an **In a level** column for every glTF feature.

## What it costs

- **Import.** Each mesh becomes one model, imported as a `models/` file would be. The yard (5 meshes, 13 KB) takes about half a second on a desktop, and its `.level` is 17 KB.
- **Loading.** One `Stage::load` for each model and one spawn for each placement. A copy of the model data stays with the level so it can build again, so a level costs about twice its packs in memory.
- **Saving while the game runs.** The new level is built beside the old one, then the old one is removed, so the Stage's [budgets](stage.md#budgets) must hold both levels for a moment. A level that cannot be built is refused, and the old one stays. The next build after a live save, for example after a shader edit, imports the changed level once more, about half a second for the yard. `./dev` imports it live outside the build, as it does for models.
- **Each frame.** One draw for each model and material while all copies are on screen. The point and spot lights go to the renderer every frame, which costs a comparison while they do not change.

## What is not supported

- No editor inside the game. Edit in Blender and save.
- No colliders, navigation meshes or lightmaps. Pass hints as custom properties.
- No loading by distance. The whole level loads at once. [District](../examples/district/README.md) shows city blocks loading around the player.
- No skinned characters or animation in a level. Put them in `models/`.
- `EXT_mesh_gpu_instancing` is not read. Use linked duplicates.

## Use a level without the starter

The level file is a renderer primitive. `node engine/animation/level.mjs level.glb out.level` writes it, and [engine/stage/level.hpp](../engine/stage/level.hpp) reads it onto your own [Stage](stage.md):

```cpp
#include <engine/stage/level.hpp> // CMake: engine::stage

engine::stage::Level level(engine::stage::readLevel(bytes, "yard.level")); // Throws by name on damage.
while (!level.build(stage, 2)) {} // Two models a call, so a large level can arrive over several frames.
pipeline.setLights(level.lights()); // Point and spot lights in world space, candela.
if (level.sun()) light.direction = level.sun()->toward, light.radiance = level.sun()->light; // Lux.
const auto view = level.camera(0, aspect);
for (const auto node : level.having("spawn")) { /* level.nodes()[node].position() */ }
level.clear(stage); // Removes the level's models and copies. Everything else on the stage stays.
```

`bytes` is the file's content, owned by you. `readLevel` copies it, and the `Level` keeps the model packs so it can build again, about twice the packs in memory. `build` counts against the stage's [budgets](stage.md). If a load or spawn throws, for example `stage::Full`, everything the level had added is taken back before the exception passes on. Each model's copies are spawned one after another, so the renderer draws them in one run while they are all on screen. The format is frozen as `LEVEL001` ([format stability](releases.md#compiled-asset-format-stability-0x)).

## Cost

A new export costs import, upload and scene replacement. Keep source files available.

## Limits

GLB levels describe content. Your game owns behaviour. Re-export a missing file into levels/ and inspect the import report.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](progress.md)
