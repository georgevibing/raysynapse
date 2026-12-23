# The Drowned Choir

[Enter the flooded cathedral](https://raysynapse.com/?world=choir). The route starts low over the water, glides up the nave and returns in 18 seconds. It is an ordinary RaySynapse scene: Blender models, the stock renderer and one C++ program for Direct3D 12 and WebGPU.

| Time | What to watch |
| --- | --- |
| 0–3 s | A shaft of daylight falls through the broken vault and lands on the water. Lanterns and stained glass are mirrored in it. Benches lie drowned below. |
| 3–9 s | A gilded planetarium rises and sheds water. Its three rings open around a turning ocean planet. |
| 9–12 s | At 9.7 seconds the planet is brightest. Its light breaks between the rings, turns the pillars gold and lies on the water. A wave crosses the pool and the lanterns swing. |
| 12–18 s | The rings fold, the machine sinks and the camera returns to the water. |

Pause near 9.7 seconds with **Space** and enter free flight with **backtick**. Fly under the vault to see the birds in the light, or down to the water to see the tiles, leaves and fallen stone. The [flight controls](README.md#take-control) are the same in every world.

## How the scene works

- **Time.** [timeline.hpp](choir/timeline.hpp) works out the camera, the rings and the sway of every lantern from one number, the seconds in the loop. Nothing is remembered between frames, so any moment can be drawn at once.
- **Pieces.** The church is built from about 60 models in one file. [layout.hpp](choir/layout.hpp) places them. Benches, stones and statues repeat with another turn, size and shade.
- **Light.** The sun, the planet and the lanterns are live. A pierced shell that only the shadows see turns with the planet and cuts its light into rays. Light that bounces off stone, and the colours the windows throw into the room, are worked out once by [light.hpp](choir/light.hpp) and stored for each corner in `light.bin.gz`, together with the room that rough and polished things mirror. The surfaces read it as [baked light](../../docs/baked-light.md).
- **Water.** One sheet with moving ripples. It mirrors what is on screen and falls back to a picture of the room taken from the middle. Everything below it is real geometry, tinted by depth in the [stone shader](choir/shaders/stone.slang). The bright lines on the floor follow from how far the waves bend the light together.
- **Own shaders.** Two surface shaders in [shaders](choir/shaders) plug into the stock pipeline: one for stone, brass and glass, one for the water and small lights. Fewer shaders start faster in a browser.

## Quality

The player starts at a level that suits the device and lowers the resolution, then the level, when frames take too long.

| Level | Mist | Reflections in the water | Shadows of the sun |
| --- | --- | --- | --- |
| High | Fine beams | What is on screen, sharp | Three maps |
| Medium | Softer beams | What is on screen, softer | Two maps |
| Low | Broad beams | A picture of the room | One map |

Add `quality=low`, `medium` or `high` to the address to choose. `window.worldStatus.scene` reports the level, the resolution and which mist and reflections draw. With reduced motion the scene stands still.

## Build it

The models, maps and light are in the repository, so a build needs no Blender. Follow the [player's instructions](README.md#run-locally). To change the church, edit the scripts in [author](choir/author), export the pieces and work out the light again:

```sh
python -P examples/worlds/choir/author/textures.py
blender -b --factory-startup -P examples/worlds/choir/author/build.py -- out/choir/pieces.glb
node examples/worlds/choir/author/compact.mjs out/choir/pieces.glb examples/worlds/choir/pieces.glb
worlds.exe --world choir --author out/choir
node examples/worlds/choir/author/compact.mjs out/choir/light.bin examples/worlds/choir/light.bin.gz
```

The player refuses the light when the pieces have moved since, draws the scene without it and reports `lightBaked: false`. Run the last two commands again.

## Limits and provenance

Free flight has no collision. Outside the church there is only sky. The water shows no mirror image of things that are behind the camera. The room picture stands in for them. Moving things receive the stored light of the place where they stand, not a new one. The dust thins when you fly into the beam, so you can still see the vault from inside.

The models, shaders and animation are original work under the repository's [MIT license](../../LICENSE). The pictures behind the maps are generated. [sources.json](choir/sources.json) lists each with its prompt. The window figures are invented.
