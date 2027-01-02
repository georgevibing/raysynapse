# Check scene edits and the stage on a GPU

A test host for [scene edits](../../raysynapse/device/README.md#edit-a-scene-under-its-pipeline) and the [stage](../../docs/stage.md). By default, over ten steps it loads models never seen before, spawns and moves copies, removes some and unloads older models, so the scene on the device has to grow again and again. Then it reads frames back and compares them.

```sh
cmake -S examples/stage-check -B out/stage-check -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/stage-check
out/stage-check/player/stage-check.exe out/stage-check/shots --debug
node examples/stage-check/check.mjs out/stage-check/shots
```

Run these in a Visual Studio x64 developer shell with `slangc` on PATH. The output folder must be new. `--debug` turns on the Direct3D debug layer.

For WebGPU configure with `emcmake`, set `PLAYWRIGHT_PATH` to a Playwright package and run `node examples/stage-check/check.mjs --web out/stage-check-web/player out/stage-check-web/shots`.

The stage supplies previous positions on CPU and GPU. This test leaves `Effects::packedMotion` unset to exercise inference. Two direct-edit controls in each ordinary pages run deliberately leave the sun unfitted. Expect one named warning per such pipeline. Chromium checks the warning count and still treats errors as failures.

Everything runs six times: with the sun map, with shadow pages and with shadow pages whose sun uses [cascades fitted to the camera](../../docs/sun-shadows.md), each with animated copies posed on the CPU and with their skeletons [posed on the GPU](../../docs/stage.md#pose-crowds-on-the-gpu). The check passes when all of these hold in every run.

- A scene that grew over ten steps matches the same scene uploaded at once by a new pipeline, pixel for pixel. This also holds through a render target and with the second raster profile.
- After everything is removed the frame matches the empty stage, shadows included. Filling it again matches the first time.
- Temporal history gathered before an edit is still used after it.
- A scene edited by hand, without the stage, matches the same scene uploaded at once. An empty edit sends nothing and an edit outside the scene is refused.
- With every other animated copy hidden, the rest move on. Copies shown again match a stage that never hid them.
- Frames posed on the GPU match the same frames posed on the CPU, pixel for pixel. Moving frames with temporal history may differ by one colour step.
- The same holds for a body close to the camera that only a shape key moves, by five to ten pixels a frame: in the frame in which it starts, while it moves, in the frame after it stopped, and when the body was hidden and comes back.

## Signal Crossing

After `pnpm install --frozen-lockfile`, run **`./dev crossing`** for Windows or **`./dev crossing --web`** for WebGPU. Use `./dev.cmd` in PowerShell. The manual steps below give you full control of the build directory.

Steer a courier across the rooftops. Each ring is worth one point if the lane **and** suit colour match. Check the live mirror in the upper right for a front view of the suit. The bar under the mirror shows your current colour. You start in orange. The first ring is straight ahead, then switch to blue and move right.

| Control | Action |
| --- | --- |
| A / D | Tap once per lane |
| Space | Swap orange and blue suits |
| W / S | Hold to speed up or slow down |
| Left / right arrow | Orbit the courier |
| 1 / 2 | Render at 640x360 / 960x540, with the HUD always at 960x540 |
| R | Restart and clear the score |
| Backtick | Pause play and fly freely. WASD moves, arrows turn, Space rises and left Shift descends. Press backtick again to resume. |

Use the same developer shell as above and install the repository dependencies for the starter robot's model compiler. The game is opt-in. The original checks remain available in the same player.

```sh
pnpm install --frozen-lockfile
cmake -S examples/stage-check -B out/check -G Ninja -DCMAKE_BUILD_TYPE=Release -DSTAGE_CHECK_GAME=ON
cmake --build out/check
out/check/player/stage-check.exe --crossing
```

With Emscripten activated, build for WebGPU and open [Signal Crossing on localhost](http://127.0.0.1:8080/?crossing). Use a browser with hardware acceleration. If the adapter is unavailable, the page stops before fetching the game and shows recovery instructions.

```sh
emcmake cmake -S examples/stage-check -B out/web -G Ninja -DCMAKE_BUILD_TYPE=Release -DSTAGE_CHECK_GAME=ON
cmake --build out/web
node tools/serve.mjs 8080 out/web/player
```

Add `--cpu` or `&cpu` to pose the mesh on the CPU. Both options still require hardware raster rendering. To change the course, start in [crossing.hpp](crossing.hpp).

1. Edit `lane` for the ring sequence. In `loadBlock`, a six-section queue discards the oldest model and its object before admitting a new six-metre section. Sections are built in memory, with no background file or network streaming.
2. In `dress`, load a new instance of the starter rig, set shell roughness, metallic response, paint and eye emission, then seek the walk clip to the current time before unloading the old model. The same pose drives both views.
3. In `frame`, sync the Stage once. Render the 256x144 front camera first so its texture is ready for the tracking monitor. Draw the chase view into one of two preallocated targets and present both views and the HUD together. This keeps both render sizes resident to avoid allocating at the switch.

### Replay the crossing

Use a fresh output directory and set `PLAYWRIGHT_PATH` to an installed Playwright package with Chromium available. Omit either backend flag to test just the other one. This hardware regression check expects an RTX 4090.

```sh
node examples/stage-check/crossing.mjs --native out/check/player/stage-check.exe --web out/web/player --out out/crossing
```

The [runner](crossing.mjs) simulates 300 ticks at 60 Hz. At ticks 60, 120, 180 and 240 it swaps the suit and replaces a section as the camera turns. At 60 and 180 it also switches render size. It expects five points, advancing animation, both camera submissions, scene uploads, nine live models and bounded storage. Each backend gets twelve matched CPU/GPU pose pairs and a check for change inside the mirror. Inspect the saved PNGs around each transition for shadows, alignment and monitor content.

A separate GPU-pose run records start-to-start and CPU call durations in `timed.json`. These include presentation effects and scheduling. There are no GPU timestamps. After 30 warmup ticks the runner flags durations over 33 ms. Add `--strict` to fail on these too. Limits are 32 MiB for the scene, 96 MiB for reserved, retiring and skinning storage together, and 256 MiB for the prepared targets. These counts exclude other allocations and cannot establish total VRAM use. For D3D12 diagnostics, run `out/check/player/stage-check.exe --crossing --debug --capture out/crossing-shots` with a fresh folder.

## Time the steps

`stage-check.exe --play` opens a window and runs the same steps once every 45 frames with vertical sync. For each step it prints the longest frame of the next eight beside the usual frame. In the browser `check.mjs --web` does the same after the frame comparison, once per displayed frame.

```
play step 7: 19.40 ms worst frame, 6.95 ms usual frame, 19.34 ms in the call, 21 models, 67 objects, 89 draws, 45.28 MiB scene
```

The meshes are made before the clock starts, as a game would have its files read. Each step then loads three models, spawns fifteen copies and removes and unloads older ones in one frame. Lines that start with `edit` show what the step sent and how much storage the device holds. The [test log](../../docs/progress.md#spawn-and-remove-models-without-a-pause) has the numbers from one workstation.
