# Games and examples

[![CI](https://github.com/georgevibing/raysynapse/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/georgevibing/raysynapse/actions/workflows/ci.yml)
[![Alpha 3](https://img.shields.io/badge/v0.1.0--alpha.3-preview-ff854e)](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.3)
[![License: MIT](https://img.shields.io/badge/license-MIT-39826e)](../LICENSE)

**RaySynapse is a C++23 renderer for real-time 3D games.** Build a Windows game with **Direct3D 12** and a playable browser version with **WebGPU** from the same C++ code, meshes, animations and Slang shaders.

You own the game loop, input, physics and art direction. Give RaySynapse a scene, move the camera and update your objects. It handles culling, drawing, lighting, shadows and post-processing.

[**Play Night Shift**](https://georgevibing.github.io/raysynapse/night-shift/?pipeline) · [Start a game](#start-a-game) · [Choose an API](../docs/game-api.md) · [Try your model](https://georgevibing.github.io/raysynapse/studio/) · [Watch the reel](https://georgevibing.github.io/raysynapse/media/raysynapse.mp4) · [Docs](https://georgevibing.github.io/raysynapse/docs/)

[![Night Shift in Direct3D 12. The clockwork clerk salutes as the 23:07 leaves Platform 7.](../examples/game/salute.png)](https://georgevibing.github.io/raysynapse/night-shift/?pipeline)

In [Night Shift](#play-night-shift), follow the moving lantern and press **V** to see a second camera. The [game source](../examples/game/README.md) shows how the lights, animated clerk and live monitor share one scene.

## Start a game

Use **main** for the game starter. The [Alpha 3 download](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.3) predates it. Already have a game loop? [Add the renderer to CMake](../docs/build.md#integrate-with-cmake).

Install Node.js 24 and Git. For Windows use Visual Studio 2022 or newer with Desktop development with C++. For the browser use [the web toolchain](../examples/starter/README.md#what-you-need) and desktop Chromium with WebGPU.

```sh
git clone https://github.com/georgevibing/raysynapse.git
cd raysynapse
node tools/dev.mjs new ../my-game
cd ../my-game
node dev.mjs                 # Windows
```

In PowerShell you can also use `./dev.cmd`. For the browser use `node dev.mjs --web` instead. Stop the development session before running `node dev.mjs package`. With both toolchains on Windows this writes `dist/windows` and `dist/web`. Elsewhere the default package is web only.

[![The starter game. A robot on a tiled floor under a blue sky with a greeting in the corner. Captured from the Windows player.](../examples/starter/starter.png)](https://georgevibing.github.io/raysynapse/starter/)

One command creates a character you steer with **W A S D**, blending between its walk and idle clips under a sun with shadows. It comes with text in six scripts and two surface shaders written in Slang. Put your own `.glb` in `models/`, name it in `game.json` and edit `main.cpp`. While `./dev` runs, [each save shows up in the running game](../examples/starter/README.md#change-it-while-it-runs) on Windows and in the browser. Press **Space** to leave a copy of the character behind. Models are [loaded, spawned and removed during play](../docs/stage.md) with nothing sized ahead. [Play it in your browser](https://georgevibing.github.io/raysynapse/starter/) or read the [starter guide](../examples/starter/README.md).

The game pins a renderer revision in `raysynapse.json`. Commit it with your game so a teammate can restore the same version. [Learn how to share a build](../examples/starter/README.md), [build a game with an AI agent](../docs/agents.md) or [compare rendering paths](../docs/game-api.md#which-draw-call-should-i-use).

On a touch screen, steer with one thumb and tap **Space** with the other. The [quality selector](../docs/reach.md) starts at Auto. Run **`./dev crossing`** for a second game. [Signal Crossing](../examples/stage-check/README.md#signal-crossing) shows how to stream small sections of a course, change a GPU-animated character's outfit and draw a live mirror in one frame.

## See what it can do

[![Flames rising from the glowing grain of split logs in an iron bowl on wet cobblestones. Captured in Chromium with WebGPU.](../examples/last-coal/hearth.png)](https://georgevibing.github.io/raysynapse/last-coal/?hearth&scatter&refraction&water&shore)

**[The Last Coal](https://georgevibing.github.io/raysynapse/last-coal/?hearth&scatter&refraction&water&shore)** · Press **M** for sound, **P** to compare reflections or **C** for the close-up. Hit **Gust**, then **Cut fuel**. Sparks and smoke keep rising as the flames die. In this [experimental WebGPU demo](../examples/last-coal/README.md) on `main`, the wood grain determines where cracks glow and flames take root. [See how it works](../docs/pyro.md).

## What can you build?

- **A level from code or Blender.** [Lay it out in Blender](../docs/levels.md), save it into the starter's `levels/` and play it: copies of one mesh load once, and its lights, cameras and custom properties come with it. Or combine [primitives](../docs/primitives.md), [extruded paths](../docs/paths.md) and [your own triangles](../docs/meshes.md), or import [glTF assets](../engine/assets/README.md). Fill a grandstand with [instances of one seat](../engine/render/README.md#draw-meshes). Swap [levels of detail](../docs/lod.md), [cull](../docs/culling.md) what the camera cannot see and [load](../docs/loading.md) a pack.
- **Surfaces that respond to light.** Adjust roughness, metalness and normal maps with [physically based materials](../engine/materials/README.md). Add [dynamic shadows, indirect light and HDR](../engine/device/README.md#lighting-and-quality). Windows also supports optional DXR ray tracing. Add [fog and a flashlight](../docs/forward.md) to the forward pass or try the [weather](../docs/weather.md) guide.
- **Animated machinery.** Send a signal with [Relay](../examples/relay/README.md), switch telegraph keys mid-animation and reuse unchanged poses.
- **Game objects.** [Pool, pick and attach](../docs/gameplay.md) objects, switch to an [orthographic camera or project a point](../docs/cameras.md) and draw a [HUD over your render target](../docs/display.md). Count forward draws on the CPU with [frame statistics](../docs/frame-stats.md).
- **Characters and moving props.** Blend [skeletal clips and morph targets](../docs/playback.md) from compiled rigs. [Skin meshes on the device](../docs/skinning.md) or [upload only the changed vertex ranges](../docs/skin-ranges.md). Try it on the [folding sign in Night Line](../examples/night-line/README.md#flip-the-counter-sign).
- **Hit effects and trails.** Spawn [sparks on impact](../docs/fx-events.md), leave a [ribbon behind a projectile](../docs/trails.md) or project a [decal](../docs/fx.md). Experiment with bursts and trails in [Particle Lab](https://georgevibing.github.io/raysynapse/particle-lab/).

## Take the controls

Catch an eclipse in [Heliopause](https://georgevibing.github.io/raysynapse/?world=heliopause), skim the flooded cathedral in [The Drowned Choir](https://georgevibing.github.io/raysynapse/?world=choir) or watch a whale breach in [Blue Meridian](https://georgevibing.github.io/raysynapse/?world=meridian).

[![Heliopause, a bronze gate towering over red dunes at sunset](../website/media/heliopause-small.webp)](https://georgevibing.github.io/raysynapse/?world=heliopause)
[![The Drowned Choir, shafts of sunlight crossing a flooded cathedral](../website/media/choir-small.webp)](https://georgevibing.github.io/raysynapse/?world=choir)
[![Blue Meridian, an aurora and a ringed planet above an icy fjord](../website/media/meridian-small.webp)](https://georgevibing.github.io/raysynapse/?world=meridian)

These [three flights](../examples/worlds/README.md) pair RaySynapse’s camera and frame data with custom WebGPU shaders. Choose **Enter world**, press **Space** to freeze time, then press **backtick** to fly around the scene.

## Try a model in your browser

Open [Rangefinder](https://georgevibing.github.io/raysynapse/viewer/) or [Pocket Cosmos](https://georgevibing.github.io/raysynapse/viewer/?orrery) in desktop Chromium with WebGPU. Both use the standard mesh pipeline. Drag to orbit, scroll to zoom and press **Space** to sweep the light.

[![Rangefinder, a black camera with a ridged lens in the WebGPU viewer](../website/media/viewer.webp)](https://georgevibing.github.io/raysynapse/viewer/)
[![Pocket Cosmos, a blue enamel planet with brass rings, dial and moons](../examples/model-viewer/cosmos.png)](https://georgevibing.github.io/raysynapse/viewer/?orrery)

Drop a self-contained `.glb` up to 32 MiB into the viewer to inspect your own model in its rest pose. The file stays on your machine.

## Play Night Shift

[Play in your browser](https://georgevibing.github.io/raysynapse/night-shift/?pipeline) · [Use the lighter renderer](https://georgevibing.github.io/raysynapse/night-shift/) · Desktop WebGPU, about 17 MB to load

The 23:07 is waiting. Press **C** to meet the clockwork clerk, then **C** again to step into his shoes. Take the brass key with **E**, unlock the route lever and turn around. The sleeper rolls past the arched windows on its way to North End.

Walk with **W A S D**. Press **V** to watch the clerk walk in split view, **F** for the flashlight or **backtick** to fly around the hall.

```sh
make start                      # menu of every game, demo and tool
./dev game -- --pipeline        # or go straight to one
```

The photometric Pipeline lights the hall with a moving lantern, spotlights and a [baked room](../docs/local-probes.md). The monitor is another live camera. Try `./dev game --web -- pipeline` for WebGPU or `./dev game` for the forward fallback.

Use a checkout of `main`. On Windows, `./dev.cmd game -- --pipeline` launches Direct3D 12. Use `--dry-run` to check the [build tools](../docs/build.md#from-clone-to-fire-and-game). The first station build also needs Blender 5.1 and `pnpm install --frozen-lockfile`.

[Follow the tutorial](../docs/night-shift.md) · [Read the game source](../examples/game/README.md) · [Browse commands](../docs/dev.md)

## Race the tide

[![A tug threads the reef carrying two rescued lights](../website/media/tidal-relay.webp)](https://georgevibing.github.io/raysynapse/tidal-relay/)

[Play Tidal Relay](https://georgevibing.github.io/raysynapse/tidal-relay/) or run `./dev orbit`. Steer with the arrow keys, tow buoys home and press **Space** to dash through a wave. Each new buoy makes the line worth more and harder to defend.

[District](../examples/district/README.md), which also [plays in the browser](https://georgevibing.github.io/raysynapse/district/), is a level to copy from when your game needs several things at once: city blocks that load around the player, a crowd posed on the GPU, a change of clothes, a live screen and a quality switch. Run `./dev district`.

The [Tidal Relay source](../examples/orbit/README.md) shows how to combine a parallel camera, pooled actors and a changing reef. [Stream a mesh](../docs/streaming.md) to swap geometry and maps during play, then [draw its bounds](../docs/draw-tools.md) or [measure the frame](../examples/game/measure/README.md).

## Build a ringed planet in C++

Start with two shapes from Pocket Cosmos. Give a sphere a jade finish, tilt a gold torus around it and call `finish()` to get a scene your game can draw.

```cpp
#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>
#include <glm/ext/matrix_transform.hpp>

engine::render::Scene planet() {
    using namespace engine::render;
    MeshBuilder b;
    auto jade = b.material({.name = "Jade", .base = {.17f, .83f, .76f, 1}, .roughness = .24f});
    auto gold = b.material({.name = "Gold", .base = {1, .52f, .14f, 1}, .roughness = .28f, .metallic = .72f});
    auto tilt = glm::rotate(glm::mat4(1), -.35f, glm::vec3(0, 0, 1));
    auto orbit = glm::rotate(tilt, 1.83f, glm::vec3(1, 0, 0));
    b.mesh(sphere(.72f, 96, 48), jade);
    b.mesh(torus(1.13f, .025f, 128), gold, orbit);
    return b.finish();
}
```

Run the [compiled example](../examples/first-frame/planet.cpp) with a C++23 compiler, CMake 3.28+, Ninja, Node 24 and GNU Make. On Windows, use a Visual Studio x64 developer shell.

```sh
git clone https://github.com/georgevibing/raysynapse.git
cd raysynapse
make example
```

`make example` checks the two shapes above and the full model on the CPU without opening a window. Look for `Pocket Cosmos: 328 placements, 28 indexed calls`. The full model uses instancing so all 144 marks on the dial share one box.

**Try an edit.** The viewer draws the full model. In [`orrery.hpp`](../examples/model-viewer/orrery.hpp), raise the jade’s `roughness` from `.24f` to `.85f`. On Windows with [`slangc`](https://github.com/shader-slang/slang/releases/tag/v2026.24) on your `PATH`, build and launch the viewer.

```sh
make viewer
out/viewer/player/model-viewer.exe --orrery
```

Press **Space**. The highlight spreads across the globe while the brass stays sharp. The [full tutorial](../docs/drawing.md#see-the-pixels) includes the WebGPU build and explains how to draw the dial.

## Use RaySynapse in your game

[Add `engine/` to your CMake project](../docs/build.md#integrate-with-cmake). The header-only [`engine::render`](../engine/render/README.md) needs only GLM. Link [`engine::device`](../engine/device/README.md) for GPU rendering. Choose a forward pass or the full pipeline, then enable assets, animation and materials as needed. [Night Shift](../examples/game/README.md) shows these pieces together in one player.

RaySynapse is in **developer alpha** under the [MIT license](../LICENSE). Hardware testing covers Windows x64 and desktop Chromium on the RTX 4090. Linux and macOS support the CPU libraries and tests. See [platform limits](../docs/build.md#qualification-and-limitations) and [what works in a game](../docs/roadmap.md#building-a-game).

[Coming from Three.js](../docs/drawing.md#coming-from-threejs) · [Changelog](../CHANGELOG.md) · [Contribute](../CONTRIBUTING.md) · [Get help](../CONTRIBUTING.md#get-help-or-share-an-idea) · [Report a bug](https://github.com/georgevibing/raysynapse/issues/new/choose) · [Security](../SECURITY.md) · [Credits](../NOTICES.md)
