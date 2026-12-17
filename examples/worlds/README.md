# World flights

Open [Heliopause](https://georgevibing.github.io/raysynapse-renderer/?world=heliopause), [The Drowned Choir](https://georgevibing.github.io/raysynapse-renderer/?world=choir) or [Blue Meridian](https://georgevibing.github.io/raysynapse-renderer/?world=meridian) in a browser with WebGPU. The default route loops every 18 seconds. The reel works without WebGPU.

## Take control

| Input | Effect |
| --- | --- |
| Backtick or **Fly freely** | Leave the route. Repeat to rejoin it. |
| Mouse or one-finger drag | Look around in free flight. Press Escape to release the pointer. |
| W A S D | Fly forward, left, back and right. On touch screens use the arrows to move along your view. |
| Q / E | Descend or ascend. Hold Shift to speed up. |
| Space or pause | Freeze world time. You can still move in free flight. |
| Timeline | Pause at a chosen time. Press play to continue. |
| R | Return to the start of the route. |
| Close | Release the GPU device and return to the site. |

There is no collision detection. If you fly through a wall or out of the lit area, press **R**. The flights are designed for desktop GPUs. Use the reel on slower devices.

## How a frame works

1. A JavaScript route supplies an eye position, aim point and vertical field of view.
2. [frame.cpp](frame.cpp) runs the stock `engine::render::Renderer` in WebAssembly. It prepares the view and projection transforms for the current time and viewport.
3. [render.mjs](render.mjs) copies the matrix and vector prefix of `FrameView` into a WebGPU uniform. [pass.wgsl](pass.wgsl) reconstructs the world ray for each pixel.
4. Each example supplies its own `world` function for geometry, lighting, atmosphere and display colour. Read the notes for [Heliopause](heliopause.md), [The Drowned Choir](choir.md) and [Blue Meridian](meridian.md).

These custom passes illustrate a host using the render core. They bypass the mesh draw list and use scene-specific WGSL. For the shared Slang materials, model import and Direct3D 12 path, try the [model viewer](../model-viewer/README.md). The flights were added after the first alpha tag.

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

Original environment studies generated with GPT Image guided the composition. The live views and recorded footage use procedural 3D geometry and shading. No concept images are sampled. The site assets are stills and video from these flights, with titles and an original synthesized score added to the reel.
