# Build a level in Blender

Lay out a level in Blender, or in any tool that writes glTF, and play it. The level holds scenery, lights, cameras and custom properties such as where the player starts. While `./dev` or `./dev --web` runs, saving the `.glb` again updates the running game in under two seconds and keeps the player where it is.

## Use it

A new starter project already has a level: `levels/yard.glb`, named by `"level": "yard.glb"` in `game.json`. [examples/starter/yard.mjs](../examples/starter/yard.mjs) wrote it from boxes.

1. `./dev new my-game`, then `cd my-game` and `./dev`. The robot stands in the yard. Press **C** to look through the level's cameras one after another and once more to return to the player's.
2. Open `levels/yard.glb` in Blender with **File > Import > glTF 2.0**, move a crate, and export over the file with the [export settings](#export-settings). The crate moves in the game while you keep playing.

### Set up the scene

- **Units and axes.** Use metric units with a unit scale of 1, so 1 Blender unit is 1 metre. Leave **+Y Up** ticked on export. The player walks on the ground plane at height 0.
- **Copies.** Duplicate with **Alt+D**. Linked duplicates share one mesh, which loads once and draws its copies together. **Shift+D** makes a separate mesh: another load and another draw.
- **Materials.** Each extra material on a mesh adds a draw for all its copies. Meshes can share a material: its images are stored once.
- **Transforms.** Moves, rotations, scale that differs per axis, parents and mirrored objects are kept. A mirrored linked duplicate stays a copy of the same model.
- **Characters.** A level holds scenery. Export characters into `models/` and place them from your game. An animated object stands still where the file puts it.

### Lights

Use **Point**, **Spot** and **Sun** lights. The game reads them in the units of [KHR_lights_punctual](https://github.com/KhronosGroup/glTF/tree/main/extensions/2.0/Khronos/KHR_lights_punctual), candela for point and spot lights and lux for the sun, without scaling. Export with **Lighting Mode: Unitless**. The starter's sun is about 3 lux and its exposure is set for that, so a sun of strength 3 and lamps of 100 to 200 W suit it.

| In Blender | Unitless export | Standard export |
| --- | --- | --- |
| Sun, strength *S* | *S* lux | 683 × *S* lux |
| Point, power *P* watts | *P* / 4π cd | 683 × *P* / 4π cd |
| Spot, power *P* watts | *P* / 4π cd | 683 × *P* / 4π cd |
| Spot size *A*, blend *B* | outer cone *A* / 2, inner cone (*A* / 2)(1 − *B*) | the same |
| Custom Distance *R* | range *R* metres | the same |

A Standard export suits a game that meters exposure, as the starter does on Medium and High. On Low the exposure is fixed and a Standard export looks about 683 times too bright.

- **Blender 5: set colour on the Emission node.** The exporter reads a light's colour, and a sun's strength, from the **Emission** node in the light's node tree, which starts white at strength 1. Set its **Color**, and for a sun its **Strength**, in the **Shader Editor**. Point and spot power still comes from **Power** in the light's panel. From a script, as [blender-level.py](../examples/starter/review/blender-level.py) does it:

  ```python
  emission = next(n for n in light.data.node_tree.nodes if n.type == 'EMISSION')
  emission.inputs['Color'].default_value = (*light.data.color, 1)
  if light.data.type == 'SUN': emission.inputs['Strength'].default_value = light.data.energy
  ```

- **The sun.** The level's first sun replaces the one in `game.json` while the level is shown. Without one, the level uses `game.json`'s sun. Further suns are listed in the report and not shown.
- **Spots** light fully inside the inner cone and fade to nothing at the outer cone.
- **How many.** Every quality preset draws up to 4096 point and spot lights.

### Cameras

Each camera keeps its name, its vertical field of view (from the focal length and sensor) and its clip start and end. An orthographic camera keeps its width and height. The window sets the aspect ratio. In the starter, **C** cycles through the cameras in scene order, then back to the player's. A camera that moves is also a [film shot](film-shots.md#animate-the-camera-in-blender).

### Custom properties

Add them under **Object Properties > Custom Properties**. They reach the game as typed values on the object's node:

| In Blender | In the level |
| --- | --- |
| Checkbox (boolean) | flag |
| Integer or float | number |
| String | text |
| Array of numbers | numbers |
| A group of properties | each value, named `group.name` |

The engine gives them no meaning. The starter reads one: the object with `spawn` set to `player` is where the player starts and which way it faces. Use an empty for it. [Physics](physics.md#make-a-level-solid) reads `collider`, `mass` and a few more.

### Export settings

**File > Export > glTF 2.0 (.glb/.gltf)**, then:

| Panel | Setting |
| --- | --- |
| Format | glTF Binary (.glb) |
| Include | **Custom Properties** on, **Cameras** on, **Punctual Lights** on (all three are off by default) |
| Transform | +Y Up on |
| Data > Mesh | Apply Modifiers on |
| Data > Lighting | Lighting Mode: **Unitless** (`'COMPAT'` in a script) |
| Data > Mesh | GPU Instances off |
| Animation | off, except for [cameras that move](film-shots.md#animate-the-camera-in-blender) |

The same export from a script, as [the Blender check](../examples/starter/review/blender-level.py) runs it:

```python
bpy.ops.export_scene.gltf(filepath='levels/yard.glb', export_format='GLB', export_yup=True,
    export_apply=True, export_cameras=True, export_lights=True, export_extras=True,
    export_import_convert_lighting_mode='COMPAT', export_animations=False, export_gpu_instances=False)
```

### Check the report

`./dev`, `./dev build` and `node raysynapse/animation/level.mjs level.glb out.level` print what the level holds, with one line for its textures if it has any:

```text
levels/yard.glb imported as a level: 5 models, 21 placements, 6 lights, 2 cameras
levels/yard.glb: Crate: 8 placements, 1 draw each
levels/yard.glb: light "Gate spot": spot 60 cd, cone 14.3° to 25.8°, range 12 m
levels/yard.glb: camera "Overview": 51.6° high, 0.1 to 120 m
levels/yard.glb: "Spawn": spawn = "player"
```

The [import support matrix](import-support.md) has an **In a level** column for every glTF feature.

### Use a level without the starter

`node raysynapse/animation/level.mjs level.glb out.level` writes the level file, and [raysynapse/stage/level.hpp](../raysynapse/stage/level.hpp) reads it onto your own [Stage](stage.md):

```cpp
#include <raysynapse/stage/level.hpp> // CMake: RaySynapse::stage

raysynapse::stage::Level level(raysynapse::stage::readLevel(bytes, "yard.level")); // Throws by name on damage.
while (!level.build(stage, 2)) {} // Two models a call, so a large level can arrive over several frames.
pipeline.setLights(level.lights()); // Point and spot lights in world space, candela.
if (level.sun()) light.direction = level.sun()->toward, light.radiance = level.sun()->light; // Lux.
const auto view = level.camera(0, aspect);
for (const auto node : level.having("spawn")) { /* level.nodes()[node].position() */ }
level.clear(stage); // Removes the level's models and copies. Everything else on the stage stays.
```

`bytes` is the file's content, owned by you. `readLevel` copies it. `build` counts against the stage's [budgets](stage.md). To load one model yourself, pass `level.file().scene(i)` to `Stage::load`. With `--stream` detailed models and large images leave their [detail in a file](virtual-geometry.md#read-the-detail-while-you-play), `out.level.pages`. Open it with `raysynapse::assets::openPages()` and pass that to `readLevel` after the name. The format is frozen as `LEVEL001` ([format stability](releases.md#compiled-asset-format-stability-0x)).

## Cost

- **Import.** Each mesh becomes one model, imported as a `models/` file would be. The starter's yard imports in about half a second.
- **Textures.** Each different image is stored once in the file and once on the GPU, whatever number of meshes use it. `./dev package` compresses them as it does for models. With the tool add `--textures compressed`.
- **Memory.** The `Level` keeps the model packs and textures so it can build again, about twice their size.
- **Loading.** One `Stage::load` for each model and one spawn for each placement.
- **Saving while the game runs.** The new level is built beside the old one, so the Stage's [budgets](stage.md#budgets) must hold both for a moment. The next build imports the changed level once more.
- **Each frame.** One draw for each model and material while all its copies are on screen, a few more when culling splits the run or copies far away draw [fewer triangles](lod.md#models-on-a-stage). The point and spot lights cost a comparison while they do not change.

## Limits

- **No editor inside the game.** Edit in Blender and save. Keep the source files.
- **No lightmaps.** Pass hints as custom properties. [Physics](physics.md#make-a-level-solid) makes the level solid and [pathfinding](navigation.md) finds the way in it.
- **No loading by distance.** The whole level loads at once. [District](../examples/district/README.md) shows city blocks loading around the player.
- **No skinned characters, animation or `EXT_mesh_gpu_instancing`.** Put characters in `models/` and use linked duplicates.
- **Only the sun casts shadows in the starter.**
- **Some properties are dropped.** A value that cannot be kept, such as a list of text, is named in the report and left out.
- **A spot wider than 180 degrees** cannot be exported as glTF.

## When it fails

- **The game keeps the old level and shows a reason.** The refusal names the object and what to change, and carries `RS-LEVEL-INVALID` ([problem codes](errors.md)). A skinned mesh, more than 4096 point and spot lights, or a spot whose inner cone is not smaller than its outer cone is refused this way. Fix it in Blender and export again.
- **The game stops with `RS-LEVEL-MISSING`.** The `"level"` in `game.json` names no file in `levels/`.
- **One model shows as several in the report.** It was duplicated with Shift+D. Use Alt+D.
- **A light is far too bright.** The export used Standard units. Use Unitless.
- **Every light is white and the sun is 1 lux.** The Emission nodes kept their defaults. Set them as in [Lights](#lights).
- **A load or spawn throws in your own loop**, for example `stage::Full`. Everything the level had added is taken back before the exception passes on.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#levels-from-blender)
