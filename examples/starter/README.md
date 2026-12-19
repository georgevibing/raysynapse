# Start your own game

Create a small project with your own model moving on screen. It includes a sun with shadows, text in several scripts and two custom surface shaders. The same code runs on Windows and in the browser.

## Create and run

From a RaySynapse checkout:

```sh
./dev new ../my-game
cd ../my-game
node run.mjs            # Windows
node run.mjs --web      # Browser, http://127.0.0.1:8080
```

In PowerShell use `./dev.cmd new ../my-game`. The first run downloads a pinned [Slang](https://github.com/shader-slang/slang) compiler into the checkout's `out/` folder and installs the model importer with pnpm. Later runs rebuild only what changed.

A robot drives with WASD. Press 1, 2 or 3 for the standard, toon and dissolve looks. Press backtick to fly and again to return.

## Use your own model

Put a `.glb` in `models/`, delete `robot.glb` and run again. With several files the first by name is the player and the others stand behind it. No code changes are needed.

The importer prepares common exports.

- Occlusion in a separate image is packed with roughness and metalness. If it uses another UV map than the other textures it is skipped with a note.
- A character with a skeleton stands in its rest pose. Use [engine::animation](../../engine/animation/README.md) to play it.
- Animation, shape keys and glow textures are skipped with a note.
- Mirrored transforms, damaged files and unsupported features stop the build. The message names the file and the fix.

## What you need

| Player | Install |
| --- | --- |
| Windows | Node.js 24 and Visual Studio 2022 or newer with **Desktop development with C++**. It includes CMake and Ninja |
| Browser | Node.js 24, CMake 3.28, Ninja and Emscripten 7.0.5. Open it in desktop Chrome or Edge with WebGPU |

`run.mjs` finds Visual Studio on its own, so any terminal works. If something is missing it prints the install step.

## Files

[template/main.cpp](template/main.cpp) is the game. Window, input and loading code sits in [template/host](template/host). The project stores a relative path to this checkout in `raysynapse.json`. Keep the checkout, or correct the path if you move it.

See [surface shaders](../../docs/shaders.md), [text](../../docs/text.md) and [drawing meshes from code](../../docs/meshes.md) for the next step. [author.mjs](author.mjs) generates the sample robot.

## Limits

There is no physics, sound or animation playback in the template. It does not hot reload. Shipping a build means copying `out/windows/player` or `out/web/player`. The web server in `run.mjs` is for local testing.
