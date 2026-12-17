# World flights

Open [Heliopause](https://georgevibing.github.io/raysynapse/?world=heliopause), [The Drowned Choir](https://georgevibing.github.io/raysynapse/?world=choir) or [Blue Meridian](https://georgevibing.github.io/raysynapse/?world=meridian) in a browser with WebGPU. The flights loop every 18 seconds. The reel works without WebGPU.

On the [home page](https://georgevibing.github.io/raysynapse/), select a thumbnail. The small round play button previews the whole flight in nine seconds. Choose **Enter world** for the interactive scene. The diamond below the timeline pauses at the main event. Press backtick to move closer, then press **R** to return.

| Flight | Pause at | Look for |
| --- | --- | --- |
| [Heliopause](heliopause.md) | 8.6 s | A dark star inside a turning gate. Follow a brass bearing around the drive. |
| [The Drowned Choir](choir.md) | 9.7 s | A mechanical model of a planet rises from the water. Fly around the gears and look back at the stained glass. |
| [Blue Meridian](meridian.md) | 8.35 s | A whale breaks the surface. Look along its flippers and down at the wake. |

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

There is no collision detection. If you fly through a wall or out of the lit area, press **R**. The flights are designed for desktop GPUs. Blue Meridian limits the moving view to about 0.92 megapixels to keep the coastline detail. Pause on the guided route to inspect all three worlds at up to 2560 × 1440. Use the reel on slower devices.

## How a frame works

1. A JavaScript route supplies an eye position, aim point and vertical field of view.
2. [frame.cpp](frame.cpp) runs the stock `engine::render::Renderer` in WebAssembly. It prepares the view and projection transforms for the current time and viewport.
3. [render.mjs](render.mjs) copies the matrix and vector prefix of `FrameView` into a WebGPU uniform. [pass.wgsl](pass.wgsl) reconstructs the world ray for each pixel.
4. Each example supplies a `world` function for geometry, lighting and atmosphere. It writes the distance to the first surface so solid meshes can pass behind the scenery. Read the notes for [Heliopause](heliopause.md), [The Drowned Choir](choir.md) and [Blue Meridian](meridian.md).
5. [Gate assemblies](foundry.mjs) and [airborne geometry](drift.wgsl) draw into the same depth buffer. The [lens pass](lens.wgsl) filters high-contrast edges and spreads light from bright regions at five scales.

The host uses scene-specific WGSL and generates its own triangles. It bypasses the engine mesh draw list. For the shared Slang materials, model import and Direct3D 12 path, try the [model viewer](../model-viewer/README.md). The flights first shipped in the second alpha.

## Run locally

From the repository root with Node 24, pnpm 12.29.0, GNU Make, Emscripten 7.0.5, CMake 3.28+ and Ninja available, run

```sh
pnpm install --frozen-lockfile
make docs
```

Open [localhost](http://127.0.0.1:8080/) and choose **Enter world**. The initial build downloads GLM and the verified alpha viewer. See [site development](../../website/README.md) for individual build steps.

## Change a shot

In [heliopause.mjs](heliopause.mjs), raise the eye height by two metres. Run `node website/build.mjs` and reload. The gate stays in the scene as the camera rises above the foreground. Undo the edit and rebuild to restore the original route. Recompile the flight target after editing C++.

## Art and capture

Original environment studies generated with GPT Image guided the composition. The live views and recorded footage use procedural 3D geometry and shading. No concept images are sampled. The reel adds alternate camera positions, time changes, short shutter samples, transitions, titles and original synthesized sound. Its 30 fps playback is independent of your GPU's frame rate.
