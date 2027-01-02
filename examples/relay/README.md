# Relay

Run a brass telegraph key in its own C++ application. Watch the silver contacts on the left. When they meet, an amber light should reflect in the enamel. **Space** blends from a short call to a longer reply. **Tab** replaces the green key with a red one and restarts the call.

## Build and play

Use the [Windows or WebGPU build tools](../model-viewer/README.md), Blender 5.1 and Node 24. From the repository root, run `pnpm install --frozen-lockfile`. Set `BLENDER` to the Blender executable if it is outside the Windows default path and unavailable on PATH.

- **Windows D3D12** · Run `make relay` in an x64 developer prompt. After the contact and animation test passes, run `out/relay/player/relay.exe`.
- **Chromium WebGPU** · With Emscripten active, run `make relay-web` and `make relay-serve`. Open [Relay on loopback](http://127.0.0.1:8080/). Use `?clean` to hide the controls or Ctrl+C to stop the server. Use hardware acceleration. If WebGPU is unavailable, try the Windows build.

The [Blender script](instrument.py) generates two editable files, their GLBs and six maps for each key. The build [compiles](../../raysynapse/animation/compile.mjs) each GLB into a rig under `out/relay-models`. Keep that folder. Repeat builds reuse the rigs. If a stale or partial export blocks the build, use a fresh folder such as `make relay BUILD=out/second` and replace `out/` with `out/second/` in these instructions.

| Input | Result |
|---|---|
| Drag | Orbit the base |
| Backtick | Enter free flight or restore the orbit. Move with WASD, rise with E, descend with Q and look with the mouse. |
| P, J or L | Pause or resume, step back or forward by 0.1 seconds. Stepping cancels a blend. |
| Space | Alternate Call and Reply with a 180 ms transition. Playback resumes. |
| R | Restore the camera and restart Call |
| 1 or 2 | Switch between Low (one sample, 1024 shadow map) and High (4× MSAA, 2048 shadow map). Both use the same physical raster shaders and no temporal history. |
| B | Switch off the light at the contacts to isolate its contribution |
| C | Compare [pose reuse](../../raysynapse/animation/README.md#skip-a-held-pose) with unconditional skinning. The uncached mode should look identical. |
| Tab or U | Switch instrument or reread the active file. Successful loads start Call and keep camera and quality. |
| Shift+U | Reread the active rig and keep the current action, playback position and any ordinary blend. Pause, pose reuse, camera, contact light and quality stay as set. |

## Edit and replace a key

1. Open `out/relay-models/relay.blend`. Change the Fired enamel base colour. Keep the **Armature bar**, **Moving tip** and **Fixed tip** nodes. Keep Call and Reply in separate NLA tracks. In both actions the sockets start apart and meet at frame 12 at 60 fps.
2. Export a copy as `out/changed.glb` with animation, NLA tracks and applied modifiers. Convert the lettering and leads to meshes on the export copy. The [export function](instrument.py) shows how the supplied files are generated.
3. Run `node raysynapse/animation/compile.mjs out/changed.glb out/changed.rig`. On success, copy the file over `relay.rig` in the running player's folder and press **Shift+U**. Keep the old file until the new one loads. Edits to the player copy last until the next build.

To compare a single pose, press **Space** for Reply, wait for the blend to finish and press **P**. Reload with **Shift+U**. The status should still show **Reply paused**. Relay matches Call and Reply by name even if the export changes their order. A longer action resumes at the same fraction of its duration. During a blend both actions keep their relative positions and the transition keeps its elapsed time. The browser continues playing while it fetches the replacement and uses the pose at installation.

Each rig needs one Call and one Reply. Pressing **Space** again during the 180 ms transition interrupts the blend. Relay cannot transfer that mixed pose. Resume with **P** if paused, wait for the transition to finish and retry **Shift+U**, or use **U** to restart Call.

A rejected file leaves the previous key running. Fix the export and reload, or restore the compiled original. Installation and quality changes are synchronous. If upload fails the application attempts to recreate its previous pipeline. Relaunch on device loss.

## Reuse the pattern

[Instrument](instrument.hpp) owns the scene, actor, player and pose cache at fixed addresses. The [application](relay.hpp) loads the replacement separately, validates the animation, then releases the old display surface for the new pipeline. Neither platform uses the model viewer. The [Windows](windows.cpp) and [browser](web.cpp) adapters send input to the same application. The sockets, dimensions, materials and clip names belong to this example. For a different model start with [playback](../../docs/playback.md).

## Repeat the checks

The [CPU test](check.cpp) derives tip positions from the pivot, checks both rigs and compares all output vertices with unconditional skinning over 360 ticks. Keep the same compiled pair on both backends. Regenerating a GLB can change a UV by one float step.

For hardware checks, keep the ordinary build and configure a second Windows build. Run `cmake -S examples/relay -B out/relay-check -G Ninja -DCMAKE_BUILD_TYPE=Release -DRELAY_REVIEW=ON`, then `cmake --build out/relay-check`. For Chromium set `RELAY_PLAYWRIGHT` to the entry file of a local Playwright installation with Chromium available. Use a fresh output directory for each command.

```sh
out/relay-check/relay-review.exe out/relay-check/player out/key-native capture
node examples/relay/review.mjs out/relay-web/player out/key-web capture
node examples/relay/review.mjs out/relay-web/player out/key-ui ui
```

Compare `pressed.png` with `rejected.png`, `returned.png` and `orbit.png` on each API. Expect exact recovery. Compare `start.png` with `restored.png`. Compare each `reload-N.png` to `blend-N.png`. The key should follow exactly the same motion through a replacement at tick 6, 100 ms into the 180 ms transition. `before-reload.png` should match `blend-6.png`. A second press of Space during a new transition creates an interrupted pose. `kept.png` must match `interrupted.png` when the replacement is rejected. The browser UI check also exercises real keyboard events and an interrupted load.

For timings replace `capture` with `on` (reuse), `uncached` (always skin) or `off` (reuse, lamp off). First append `--proof` and compare the frame-12 image with `pressed.png` or `dark.png` respectively. The check rejects an unexpected update count. Omit `--proof` for the [alternating trials](../../docs/qualification.md#the-shared-release-gate). The reports include pose updates, CPU submission, completion waits and GPU timestamps. They exclude presentation and loading. See [measurements and limitations](../../docs/progress.md#relay-and-held-poses).
