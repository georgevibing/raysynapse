# Hills

The starter's robot walks over hills that this game generates. A path is painted into the terrain's weight map, four textured ground layers blend by those weights, and the robot leaves tracks as it walks. The sun casts shadows from the starter's cascades on Medium and High, and from one sun map around what the camera looks at on Low. It runs on Windows and in the browser from the same [main.cpp](main.cpp).

The ground is the renderer's [heightfield terrain](../../docs/terrain.md). Everything else is the game's: the heights, the path, the weights, the four layer images [ground.hpp](ground.hpp) generates and how the robot stands on a slope. The window, keyboard and web page are the [starter](../starter/README.md)'s host.

## Play it

```sh
./dev hills          # Windows
./dev hills --web    # Chromium, Edge or another browser with WebGPU
```

| Key | What happens |
|---|---|
| **W** **S** | Walk forwards and back |
| **A** **D** | Turn |
| **1** | Stop or start leaving tracks |
| **2** | Dig: lower a 4 m square under the robot by half a metre |
| **`** | Fly the camera with WASD, Q, E and the mouse. Press it again to return |

To see glass beside the robot, start with `HILLS=glass` in the environment, or `?hills=glass` in the browser. A green glass pane then stands 3 m ahead and to the left of the path. On Medium and High it draws with [material lobes](../../docs/surfaces.md#glass-cloth-and-brushed-metal): the ground shows through it and it casts no shadow, while the robot is posed on the GPU. On Low the pane is a plain surface. The quality comes from the starter's `raster::quality(sky, scene)`, which turns lobes on only when a material uses them. It requests a single profile because the terrain renderer needs scene edits. On Windows `make check` compiles this game against the current starter. The option needs `engine_stage_lobes` in [CMakeLists.txt](CMakeLists.txt).

The line under the title shows how many terrain chunks are drawn, their triangles and how many were rewritten this frame. Walking rewrites a chunk now and then as the detail follows the camera. Each track and each dig rewrites the few chunks it touches.

## What each part uses

- **Terrain.** `makeGround` fills 513 × 513 heights half a metre apart, 256 m square, and an RGBA8 weight map: red grass, green rock on slopes steeper than about 30°, blue the path, alpha dry earth on the tops. `stage::TerrainModel` puts it on the Stage as one static model of 256 chunk slots. `update` picks the chunks for the camera each frame, before `stage.sync`.
- **Layers.** [ground.hpp](ground.hpp) generates grass, rock, path and dry earth when the game starts: for each a 128 × 128 base colour, normal and ORM image with mips, 2, 4, 1.5 and 3 m a repeat. `Quality::shaders` lists `gpu::terrainLayersShader`, the ground material selects it and `restart` sends the layers with `setTerrainLayers` each time it makes a pipeline: 2.00 MiB, half of it the 513 × 513 weight map. The renderer's [layer program](../../docs/terrain.md#layers) samples the weight map per pixel, so the path keeps its edges on far chunks. Each track sends its 3 × 3 samples with `paintTerrainLayers`.
- **Standing on a slope.** `placed` samples `terrain.height` under the four wheels and tilts the robot to the plane through them. On curved ground a wheel can sit a little off that plane: the scripted walk prints the largest gap, under 4 mm.
- **Sun shadows.** Hills keeps the starter's sun cascades on Medium and High: `raster::quality` reserves them and `raster::shadows` fits them to the camera after each new pipeline. Low keeps the single sun map, centred on the robot, or on the ridge and the valley in those views. Under a low sun, cascades used to draw dark specks along the creases between triangles on curved ground. Since 20 December 2026 each cascade sample is compared with the receiver's own depth wherever the receiver's plane falls away from the light. Kit check's terrain step now counts 1 of 27,933 deep-lit pixels dark, down from 63. A few specks can remain on steep ground ([sun shadow limits](../../docs/sun-shadows.md#limits)).
- **Exposure.** Medium and High meter the view and adapt, as in the starter. The compensation, +1 EV, is the walk's metered EV100 at compensation 0 minus the fixed exposure the ground was lit for.
- **Tracks and digging.** `TerrainModel::paint` and `TerrainModel::edit` change a few samples. Both check their input first and change nothing on failure.

## Check it

```sh
make hills && node examples/hills/check.mjs out/hills/player out/hills-frames
make hills-web && node examples/hills/check.mjs --web out/hills-web/player out/hills-web-frames
```

The check plays a scripted walk and three fixed views (the robot on a slope, a ridge against the sky, the hills from above), saves each last frame and requires every reported frame to stay within the 2 px error limit without running out of chunk slots, and every wheel within 2 cm of the robot's ground plane. The browser run fails on any WebGPU error.

## Limits

- On Low, shadows end about 40 m from the robot, as far as the single sun map reaches. Cascades on Medium and High reach the starter's sun distance.
- Each layer repeats every few metres and the repeat shows on wide grass slopes. Textures are projected straight down: the rock bands stretch on the steepest faces, by 1 / cos of the slope.
