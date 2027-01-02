# World flights

Open [Heliopause](https://raysynapse.com/?world=heliopause), [The Drowned Choir](https://raysynapse.com/?world=choir) or [Blue Meridian](https://raysynapse.com/?world=meridian) in a browser with WebGPU. The flights loop every 18 seconds. The reel works without WebGPU.

On the [home page](https://raysynapse.com/), select a thumbnail. The small round play button previews the whole flight in nine seconds. Choose **Enter world** for the interactive scene. The diamond below the timeline pauses at the main event. Press backtick to move closer, then press **R** to return.

| Flight | Pause at | Look for |
| --- | --- | --- |
| [Heliopause](heliopause.md) | 8.6 s | A gate opens onto a black hole. Follow a brass bearing around the drive. |
| [The Drowned Choir](choir.md) | 9.7 s | A mechanical model of a planet rises from the water. Fly around the gears and look back at the stained glass. |
| [Blue Meridian](meridian.md) | 8.35 s | A whale breaks the surface. Look along its flippers and down at the wake. |

A fourth scene, [Salt Flats](flats.md), is a study of materials and stays off the home page. A face and a car turn in low sun above flooded salt, on stock surfaces alone. [Open it here](https://raysynapse.com/?world=flats) and pause at 5.4 s for the paint.

The gate and orrery include bursts of light. For a still view, enable reduced motion on your device before opening the scene.

## Take control

| Input | Effect |
| --- | --- |
| Backtick or **Fly freely** | Leave the route. Repeat to rejoin it. |
| Mouse or one-finger drag | Look around in free flight. Press Escape to release the pointer. |
| W A S D | Fly forward, left, back and right. On touch screens use the arrows to move along your view. |
| Q / E | Descend or ascend. Hold Shift to speed up. |
| Space or pause | Freeze world time. You can still move in free flight. |
| Timeline | Pause at a chosen time. Press play to continue. |
| H | Hide or show the controls for screenshots. Click the view to bring them back. |
| R | Return to the start of the route. |
| Close | Release the GPU device and return to the site. |

There is no collision detection. If you fly through a wall or out of the lit area, press **R**. A download is up to 25 MB for each flight and 29 MB for Salt Flats. The player draws at up to 1920 × 1080 and lowers the resolution by itself where a device needs it. When you pause, the picture gathers fine detail for a moment. Use the reel where WebGPU is missing.

## How a world is made

The worlds are ordinary RaySynapse scenes: models from Blender, the stock renderer and one C++ program for Direct3D 12 and WebGPU. Each lives in its own folder.

| Part | Where | What it does |
| --- | --- | --- |
| Author scripts | `author/` | Python and Node scripts that make the models and maps in Blender. You need them only to change the content. |
| Content | `*.glb`, `*.bin`, `source/` | What the scripts made, ready to build. `sources.json` lists every picture with its licence and prompt. |
| Scene | `scene.hpp` | Places the models, sets light, mist and quality levels, and moves everything to a given time. |
| Shaders | `shaders/*.slang` | Surfaces that the stock materials do not cover, such as water or stained glass. Salt Flats has none. |
| Build | `world.cmake` | Names the shaders and content files. |

The shared player does the rest. [main.cpp](main.cpp) owns the window or canvas, the clock, free flight, captures and timing. [player.mjs](player.mjs) starts the same program in a page and picks the quality. A visitor downloads only the world they enter. [shrink.mjs](shrink.mjs) packs that download and [unpack.mjs](unpack.mjs) opens it.

Time is the only input. A scene draws any second of the loop without knowing the one before, and second 18 looks like second 0. So the timeline can jump, films can be shot in any order and a still is always the same.

## Add a world

1. Make a folder with `scene.hpp`. Derive a class from `worlds::World` in [world.hpp](world.hpp) and return it from `make()` in a namespace with the name of the world. Give it a scene, a quality for each level, a camera for each second and a function that draws one frame.
2. Add `world.cmake`. List surface shaders with `raysynapse_stage_material`, models with `world_model` and other files with `world_file`.
3. Add one line to [CMakeLists.txt](CMakeLists.txt): `world(NAME FOLDER)`. Add the name to the list in [player.mjs](player.mjs).
4. Build and look at it with `worlds.exe --world NAME`.

[The Drowned Choir](choir/scene.hpp) is a complete example with baked light, mist and three levels. A missing content file, an unknown name or a level the device cannot draw stops with a message that names it.

## Run locally

You need Node 24, pnpm, CMake 3.28 or later and Ninja. Follow the [build guide](../../docs/build.md#build-from-source) for the compilers and the shader tools. Run `pnpm install --frozen-lockfile` once in the repository root. No build needs Blender.

**Windows Direct3D 12**, in an x64 developer prompt:

```sh
cmake -S examples/worlds -B out/worlds -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/worlds
out/worlds/player/worlds.exe --world choir
```

Space pauses, Left and Right scrub, 1, 2 and 3 choose the level and backtick starts free flight. `worlds.exe --help` lists captures, picture sequences and timing.

**WebGPU**, with Emscripten active:

```sh
emcmake cmake -S examples/worlds -B out/worlds-web -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/worlds-web
node examples/worlds/check.mjs --world choir
```

The last command needs [Playwright](../../docs/agents.md). It draws every level in Chromium on your graphics card, checks the loop and saves pictures in `out/worlds-check`. To try the page yourself, serve `out/worlds-web/player` with any local web server and open it with `?world=choir`. Add `-DWORLDS_ONLY=choir` to either build to leave out the others.

## Quality

The page draws a few frames behind the loading text, times them and starts at a level that the graphics card can keep up with. It goes on measuring. When frames come late, it draws fewer pixels first and then a simpler level. After a calm time it draws more pixels again, up to what it measured. A better level waits for the next start. If you open a world again on the same page, it starts at the level it had. Nothing is stored. Nothing disappears from the scene. Add `quality=low`, `medium` or `high` to the address to choose, and `scale=0.5` for half the pixels. `window.worldStatus.scene` reports the level, the size, the measured milliseconds, the reason for the last change and which techniques draw.

## Art

Generated concept pictures guided the composition. Everything in the live views is a real model, and no concept picture is shown. The [reel](https://raysynapse.com/) adds other cameras, titles and original synthesized sound.
