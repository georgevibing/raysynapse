# Get started

RaySynapse is a C++23 renderer for real-time 3D games. The same game code and shaders run on Windows with Direct3D 12 and in desktop Chromium with WebGPU. The library starts empty. The starter below supplies a character, input, lights and a working frame loop.

Use the current source for the starter. Already have a game loop? [Choose a rendering path](../../docs/game-api.md) or [add RaySynapse to CMake](../../docs/build.md#integrate-with-cmake).

## Start your own game

```sh
git clone https://github.com/georgevibing/raysynapse.git
cd raysynapse
./dev new ../my-game
cd ../my-game
./dev
```

In PowerShell type `./dev.cmd`. A robot appears and drives with **W A S D**. To play your own model, put its `.glb` in `models/`, name it and its clips in `game.json` and run again. The build tells you if a clip is missing.

Leave `./dev` running while you work. Save `game.json`, a model, a shader or `main.cpp` and [the running game changes](../../examples/starter/README.md#change-it-while-it-runs), keeping your place. A save that cannot be used leaves the game as it was and shows why.

The starter picks an initial quality level. Use **F5–F8** on Windows or the [browser selector](../../docs/reach.md) to change it. With touch, use the stick and Space together. For a second example try [Signal Crossing](../../examples/stage-check/README.md#signal-crossing) with a live camera, a changing course and GPU animation.

Add `--web` for the browser player, or [play the unchanged starter](https://georgevibing.github.io/raysynapse/starter/) first. The page picks a quality for the device and takes touch. See [which devices and browsers were run](../../docs/devices.md).

```sh
./dev package
```

With both toolchains on Windows this writes `dist/windows/MyGame.exe` with its files and a `dist/web` folder for any HTTPS web host. On other systems it builds the web package. Keep the renderer revision in `raysynapse.json` with the game. The [starter guide](../../examples/starter/README.md) covers hosting and upgrades. Then [spawn and remove models during play](../../docs/stage.md), [write a surface shader](../../docs/shaders.md) or [add text in your own font](../../docs/text.md).

## See what it can do

From the checkout run `make start`. It opens a menu that builds and launches [every game and demo](../../docs/dev.md), with no developer shell. Or try them in the browser first.

[Build a ringed planet](../../docs/drawing.md) from a sphere and a torus, or [open Pocket Cosmos](https://georgevibing.github.io/raysynapse/viewer/?orrery) in the viewer. Use [MeshBuilder](../../docs/meshes.md) to place your own triangles, share materials and pick a face under the cursor.

To create an effect, [emit particles from your own points or lines](../../docs/fx-runtime.md). Your application decides how to draw each particle. For compute work, see [GPU particles](../../docs/gpu-particles.md) and [grid transport](../../docs/flow.md).

[Open Particle Lab](https://georgevibing.github.io/raysynapse/particle-lab/). Open **Graph** and connect a second **Burst** to the first one’s **Next** input. Pause and press **Step**. Save the settings as JSON. The [walkthrough](../../examples/particle-lab/README.md) connects each control to its C++ or WebGPU call.

[Light a wood fire](https://georgevibing.github.io/raysynapse/last-coal/?hearth&scatter&refraction&water&shore) in desktop WebGPU. Press **P** to compare the reflections and **B** to compare how the flame catches on the wood. Press **M** for [sound and music](../../examples/last-coal/audio/README.md). Choose **Gust**, then **Cut fuel** and listen as the flame dies. Follow [The Last Coal](../../examples/last-coal/README.md) to run it on Windows or change the source.

Build [Relay](../../examples/relay/README.md) for a small application that owns its own scene and inputs. Watch the contacts on the left. Press **Space** to change the rhythm and **Tab** to replace the entire key.

Try the [Night Line tutorial](../../examples/night-line/README.md) to build a Blender scene, play a ten-second camera take with **T** and compare Studio with the standard viewer. Try [blending actions on the ticket counter](../../examples/night-line/README.md#flip-the-counter-sign) with **M**. Requires a source build.

For a Blender edit, [compile with `--require-clip`](../../docs/playback.md#reload-a-running-scene). Press **Shift+U** to keep your named action and its position, or **U** to start the first clip. If the action is missing, the running preview stays open.

## Play Night Shift

[Night Shift](../../docs/night-shift.md) is a small game in the Night Line station. Press **C** to meet the clerk and **C** again to return. Take the brass key, unlock the route lever and turn to watch the train leave. Use **W A S D** to move, **E** to interact, **F** for the flashlight and **backtick** to fly freely. [Play in your browser](https://georgevibing.github.io/raysynapse/night-shift/?pipeline) or use `./dev game -- --pipeline` for the Windows player. Use `./dev game` to compare with the forward renderer. [Inspect hidden layers](../../docs/night-shift.md#find-overlapping-geometry) with `--pipeline --layers` and **I**. Run `make start` to pick it from the menu, or follow [from clone to fire and game](../../docs/build.md#from-clone-to-fire-and-game).

In Pipeline, [share a colour grade](../../docs/night-shift.md#share-a-colour-grade) with the browser controls and compare with **J**. The counter camera has its own [HDR render target](../../docs/display.md). See how the game [lights the room](../../docs/local-probes.md), adds [finish detail](../../examples/game/surfaces.md) and [measures a split frame](../../examples/game/measure/README.md).

Try [glossy ink](https://georgevibing.github.io/raysynapse/night-shift/?pipeline&varnish). Press **N** to drop a parcel and look down while holding **Z**. [Paint a roughness mask](../../docs/fx.md#paint-roughness-under-a-mask) on your own material.

## Rescue buoys in Tidal Relay

[Play over WebGPU](https://georgevibing.github.io/raysynapse/tidal-relay/) or run `./dev orbit`. Use the arrows to tow lights to the beacon and **Space** to dash. The [game source](../../examples/orbit/README.md) combines an orthographic camera with [streamed mesh and texture edits](../../docs/streaming.md). It builds without Blender.

## Open a model

1. Open the [current Studio viewer](https://georgevibing.github.io/raysynapse/studio/) in desktop Chromium with WebGPU enabled. You should see a rangefinder camera.
2. Drag to orbit. Scroll to zoom. Press **Space** to sweep the light across the body and lens.
3. Drop a self-contained `.glb` onto the canvas. The viewer processes the file locally. For a static perspective view, try [Use file camera](../../docs/import-report.md#check-a-blender-camera). Reload to restore the camera model.

Check [viewer controls and import limits](../../examples/model-viewer/README.md#controls) if a file fails to load.

Working from source? [Check several Blender exports](../../docs/import-report.md#check-several-exports) before packing. For a surface issue, [inspect the mapped normal](../../docs/controls.md#check-a-shading-normal) or [convert an emissive sign](../../docs/import-report.md#keep-the-lettering-on-a-glowing-sign). You can also [export a lens sequence](../../docs/lens-reference.md#export-a-lens-sequence) for a capture tool or [find the slowest frames](../../docs/viewer-review.md#find-the-slowest-frames) in a completed benchmark.

## Fly through a world

Open [Heliopause](https://georgevibing.github.io/raysynapse/?world=heliopause) and click the diamond under the timeline. The gate freezes at the eclipse. Select **Fly freely**. Move the mouse to look around. Use **W A S D** to move and **Q E** for height. Press **R** to return to the start.

The [flights](../../examples/worlds/README.md) use the C++ render core with custom WebGPU passes. The viewer uses the mesh and material pipeline in [engine::device](../../engine/device/README.md).

## Build your first frame

Install Git, CMake 3.28 or newer, Ninja and a C++23 compiler. On Windows, use a Visual Studio developer shell. The first build fetches GLM.

```sh
git clone https://github.com/georgevibing/raysynapse.git
cd raysynapse
cmake -S examples/first-frame -B out/first-frame -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/first-frame
out/first-frame/first-frame
```

Expect `Opaque draws: 1`. The [example](../../examples/first-frame/main.cpp) creates one triangle, updates world transforms and prepares a frame on the CPU. No window opens. To see pixels, [build the viewer](../../examples/model-viewer/README.md).

## Add it to your project

Keep RaySynapse next to your CMake project. After declaring your executable, link just the render core.

```cmake
add_subdirectory("../raysynapse/engine" renderer)
target_link_libraries(my_player PRIVATE engine::render)
```

Replace `my_player` with your target name. Follow [Render a scene](../../engine/render/README.md) to submit draws, or add [device and asset modules](../../engine/README.md#use-it-in-another-cmake-project).

## What the alpha covers

Use the [roadmap](../../docs/roadmap.md) to distinguish runnable experiments from verified features.

The [alpha release](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.3) includes the web viewer and source. These guides track main. Expect changes to APIs, shaders and asset formats. Check [tested platforms and limits](../../docs/build.md#qualification-and-limitations) before choosing a target.
