# Start your own game

Create a small project with your own animated model moving on screen. It includes a sun with shadows, text in several scripts and two custom surface shaders. The same code runs on Windows and in the browser.

Try [two prepared quality settings](../../docs/quality-plan.md#change-coverage-during-gameplay) if your game needs to change shadow detail and coverage during a frame sequence. This is off by default.

## Create and run

From a RaySynapse checkout:

```sh
./dev new ../my-game
cd ../my-game
node run.mjs            # Windows
node run.mjs --web      # Browser, http://127.0.0.1:8080
```

In PowerShell use `./dev.cmd new ../my-game`. The first run downloads a pinned [Slang](https://github.com/shader-slang/slang) compiler into the checkout's `out/` folder and installs the model importer with pnpm. Later runs rebuild only what changed.

A robot drives with WASD and blends between its Idle and Walk clips. Press 1, 2 or 3 for the standard, toon and dissolve looks. Press backtick to fly and again to return.

## Use your own model

Put a `.glb` in `models/`, delete `robot.glb` and run again. With several files the first by name is the player and the others stand behind it. No code changes are needed.

The player walks with the first clip whose name contains `walk` and rests with the first that contains `idle`. Case does not matter. Without a match the first clip in the file plays. To use another clip, ask for it in [main.cpp](template/main.cpp).

```cpp
model.play(jumping ? "jump" : speed > 0 ? "walk" : "idle"); // Blends for 0.2 s when the clip changes.
```

`model.motion->player` is an [engine::animation::Player](../../engine/animation/README.md). Use it to layer clips, aim a bone, reach for a target or play a clip once.

The importer prepares common exports.

- Occlusion in a separate image is packed with roughness and metalness. If it uses another UV map than the other textures it is skipped with a note.
- Skeletons, shape keys and moving objects play when the file has animation. The build prints the clip names.
- A character without animation stands in its rest pose.
- If an animation cannot be used, the model stands still and the build says why. The usual cause is more than eight bones on one vertex.
- Glow textures are skipped with a note.
- Mirrored transforms, damaged files and unsupported features stop the build. The message names the file and the fix.

## Resize and recover

Run the game, move with WASD, then try 2, 3 and 1 while narrowing the window. Portrait mode puts movement and material controls on separate lines. Below a 3:5 aspect ratio the camera widens its vertical field so the turning character stays visible. Wait for the Japanese, Chinese and Korean greetings to check the second font. Very small windows and unusually wide poses can still crop content.

Use `node run.mjs --build` or `node run.mjs --web --build` to check a replacement without launching. The build hashes the GLBs, imports changed models under the build folder and waits for the full set before installing it. A rejected import leaves the last successful player usable. Correct the named GLB or move it outside `models/`, then run again. A successful export without a usable clip can still replace motion with a static pose. Check the printed clip names.

The project copies its build and game code when created. To update an older project, merge the model import section from [CMakeLists.txt](template/CMakeLists.txt) and the layout and camera changes in [draw](template/main.cpp). Keep your own changes. Run one build at a time per output directory. This protects against rejected imports. It does not provide live replacement inside a running game or crash-safe deployment.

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

There is no physics or sound in the template. Clips play in place, so export walks without forward movement. Animated vertices are computed on the CPU each frame. For a crowd read about [GPU skinning](../../docs/skinning.md). It does not hot reload. Shipping a build means copying `out/windows/player` or `out/web/player`. The web server in `run.mjs` is for local testing.
