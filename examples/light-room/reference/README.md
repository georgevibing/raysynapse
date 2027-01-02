# The light room in Cycles

These four images are **offline references** for the [level](../room.glb), rendered from the [Blender source](../room.blend). None are textures or input to the player.

| Camera | What to inspect |
| --- | --- |
| [Front](front.png) | Red and green returns on the two blocks, ceiling, sphere and floor. Only the underside of the panel emits. |
| [Strip](strip.png) | Floor at the foot of the red wall, with the tall block shading the far end. |
| [Doorway](doorway.png) | From the second room, light through the door and dark floor behind both sides of the partition. |
| [Behind](behind.png) | Occluded face of the tall block near the red wall. |

## Regenerate

From the checkout root, with Blender 5.1.0 on PATH and an RTX 4090 available for OptiX, choose a fresh output directory and run

~~~sh
blender -b --factory-startup --python-exit-code 1 -P examples/light-room/room.py -- out/room --render
node raysynapse/animation/level.mjs out/room/room.glb out/room/room.level
~~~

Omit `--render` to recreate just the editable level and its export without a GPU. The level compiler should report 17 placements, four cameras, two `delta` properties and zero punctual lights. The ceiling panel is an emissive mesh. If a custom export loses its cameras or properties, check the [Blender export settings](../../../docs/levels.md#export-settings).

[room.py](../room.py) builds the original geometry from [room.json](../room.json). Units are metres in glTF coordinates, +Y up. Each box gives its name, material, centre, full size and optional rotation in degrees about +Y. Cameras give eye, target and vertical field of view in degrees. The 6 cm divider is split around a 1.2 × 2.35 m door. The control renders move the short block alone (`block`), move the panel alone (`light`) or remove all three divider sections (`removed`). Neither motion changes the exposure or the camera.

The 1920 × 1080 renders use Cycles, seed 41, 1,024 samples per pixel and up to 12 diffuse bounces, with a box filter, no denoising, no clamping and no adaptive sampling. Diffuse materials have roughness 1 and IOR 1. The source radiance is (12, 12, 12). The world is black. The Cycles output on the emitter makes the back opaque black so only the downward side illuminates the room. The PNGs use Standard sRGB at 0 EV. The renderer has its own display transform. Use the scene-linear passes for measurements.

The script also writes 32-bit OpenEXR passes and 320 × 180 scene-linear RGB files, little-endian float32 in top-down row order. Each value averages 6 × 6 pixels. `front.rgb` includes the directly visible emitter and all diffuse returns. `front-indirect.rgb` is Cycles Diffuse Indirect multiplied by Diffuse Color before reduction. It excludes direct emitter-to-receiver lighting. The other views and controls follow the same naming rule.
