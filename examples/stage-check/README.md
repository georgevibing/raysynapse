# Check scene edits and the stage on a GPU

A test host for [scene edits](../../engine/device/README.md#edit-a-scene-under-its-pipeline) and the [stage](../../docs/stage.md). It is not a game. Over ten steps it loads models never seen before, spawns and moves copies, removes some and unloads older models, so the scene on the device has to grow again and again. Then it reads frames back and compares them.

```sh
cmake -S examples/stage-check -B out/stage-check -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/stage-check
out/stage-check/player/stage-check.exe out/stage-check/shots --debug
node examples/stage-check/check.mjs out/stage-check/shots
```

Run these in a Visual Studio x64 developer shell with `slangc` on PATH. The output folder must be new. `--debug` turns on the Direct3D debug layer.

For WebGPU configure with `emcmake`, set `PLAYWRIGHT_PATH` to a Playwright package and run `node examples/stage-check/check.mjs --web out/stage-check-web/player out/stage-check-web/shots`.

Everything runs four times: with the sun map and with shadow pages, each with animated copies posed on the CPU and with their skeletons [posed on the GPU](../../docs/stage.md#pose-crowds-on-the-gpu). The check passes when all of these hold in every run.

- A scene that grew over ten steps matches the same scene uploaded at once by a new pipeline, pixel for pixel. This also holds through a render target and with the second raster profile.
- After everything is removed the frame matches the empty stage, shadows included. Filling it again matches the first time.
- Temporal history gathered before an edit is still used after it.
- A scene edited by hand, without the stage, matches the same scene uploaded at once. An empty edit sends nothing and an edit outside the scene is refused.
- Frames posed on the GPU match the same frames posed on the CPU, pixel for pixel.

## Time the steps

`stage-check.exe --play` opens a window and runs the same steps once every 45 frames with vertical sync. For each step it prints the longest frame of the next eight beside the usual frame. In the browser `check.mjs --web` does the same after the frame comparison, once per displayed frame.

```
play step 7: 19.40 ms worst frame, 6.95 ms usual frame, 19.34 ms in the call, 21 models, 67 objects, 89 draws, 45.28 MiB scene
```

The meshes are made before the clock starts, as a game would have its files read. Each step then loads three models, spawns fifteen copies and removes and unloads older ones in one frame. Lines that start with `edit` show what the step sent and how much storage the device holds. The [test log](../../docs/progress.md#spawn-and-remove-models-without-a-pause) has the numbers from one workstation.
