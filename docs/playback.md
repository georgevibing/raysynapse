# Play a skeletal animation

For the standalone viewer, give joint and morph tracks the `.rig` extension and static geometry the `.pack` extension. The [browser viewer](../examples/model-viewer/README.md) shows a dropped GLB in its rest pose. The [game starter](../examples/starter/README.md#use-your-own-model) plays imported clips and blends between them. To choose and blend clips from game values, with layers, markers, root motion and IK, use an [animation graph](animation-graph.md).

The starter’s internal build directory uses `.pack` for both formats. Its loader reads the file signature. To inspect an animated starter pack in the viewer, copy the file with a `.rig` extension. Keep the original in place.

## Try a second application

[Relay](../examples/relay/README.md) builds a telegraph key from Blender and drives it with the same public animation API in a separate application. Press **Space** to blend the actions while watching the contacts. Press **C** to disable [held-pose reuse](../engine/animation/README.md#skip-a-held-pose). The image should stay the same. Press **Tab** to replace the key.

## Open the built player

Run `node engine/animation/ribbon.mjs out/ribbon.rig` and launch `out/viewer/player/model-viewer.exe out/ribbon.rig --clip-time 1`. Omit `--clip-time 1` for normal playback. For WebGPU, generate the same fixture with `node engine/animation/ribbon.mjs out/viewer-web/player/demo.rig`, then `make serve` and open [the animated viewer](http://127.0.0.1:8080/?rig). Add `&still` to hold the start pose. The ribbon is a diagnostic fixture.

Press **P** to pause or resume, **J** or **L** to pause and step ten percent in either direction and **K** to rewind. For multiple clips, **N** cuts and **M** blends for 250 ms of playback. Hold **Shift** with either to go backward. A second blend starts from the current pose. A seek cancels a blend.

## Reload a running scene

In Blender, export the edited model as a GLB with **Animation** enabled. Keep the export outside the served directory. With the [compiler dependencies](../engine/animation/README.md#compile-gltf) installed, write directly to the rig the player uses. For example, refresh the [counter sign](../examples/night-line/README.md#flip-the-counter-sign) in a built web viewer.

```sh
node engine/animation/compile.mjs --require-clip out/counter/counter.glb out/viewer-web/player/demo.rig
```

Wait for **Updated**, then press **Shift+U** to keep the current action or **U** to start the first clip. The compiler replaces the file in one step. If no clip targets the exported scene, it keeps the previous rig. Check the selected scene, action and Animation setting, export again and retry. A clip can hold a single pose. Step with **J/L** to check the movement.

- **Windows** rereads the paths supplied at launch. To share the file above, open `out/viewer/player/model-viewer.exe out/viewer-web/player/demo.rig`. For another player path, change the output argument to match.
- **Chromium** rereads the fixed files for `?stage`, `?rig` or `?stage&rig`. The combined view uses `demo.pack`, `demo.stage` and `demo.rig` beside `index.html`. If serving the counter example from `out/counter/web`, use `out/counter/web/demo.rig` as the output. Dropped GLBs, Pocket Cosmos and the built-in browser camera have no reloadable file set.

To compare edits, press **N** to select an action and **L** to pause and step. Check its name in the window title or browser inspector. Reorder the actions in Blender, export, recompile and press **Shift+U**. The clip number can change. The name, playback speed, play or pause state and fraction of the clip stay the same. Halfway through a two-second action becomes two seconds into a four-second edit. A zero-duration clip starts at zero.

Give actions unique, stable names in Blender. **Shift+U** matches the full compiled name exactly, including case. Generated names such as `Clip0` can follow export order. If the selected name is missing, blank or ambiguous, the old scene remains active. Restore the name and retry or use **U** to accept the new first clip.

To test a transition, press **M** and then **Shift+U** during the fade. Both named clips keep their own progress and the fade keeps its elapsed time. If either name changed, restore it. Interrupting a fade with another blend leaves a mixed pose without a source clip. Resume playback, let it finish and retry, or use **U** to restart. Try the same edit in [Relay](../examples/relay/README.md) with **Space** and **Shift+U**.

Both shortcuts keep quality and Studio settings. **U** always returns to orbit. **Shift+U** keeps an active camera take on an animated rig. Outside a take it returns to orbit. Initial seek and pause arguments apply at startup. Finish replacing all files before reloading. The player reads them separately and rebuilds synchronously. Expect a short pause.

If validation fails, correct the file indicated by the title or notification and retry. If a device failure also prevents restoration of the previous pipeline, relaunch with known-good files. The [reload check](engineering/viewer-review.md#check-a-live-replacement) exercises both refusal and recovery.

### Keep the camera take through an edit

1. Build the [bending ticket](../examples/night-line/README.md#bend-the-ticket). Use a copy of `ticket.stage` and start at `--studio --shot-frame 38` on Windows or [frame 38 in Chromium](http://127.0.0.1:8081/?stage&rig&still&shot=38) with the copy named `demo.stage`.
2. Press **Shift+U**. The take stays paused at frame 38. After Studio settles, replace the stage copy with [ticket-stamp.stage](../examples/night-line/ticket-stamp.stage) and press **Shift+U** again. The cancellation stripe should appear on the same bend. Step back with **J** and forward with **L**.
3. Resume with **P**. Press **backtick** to hold the take in free flight. **Shift+U** keeps the flight view and the held frame. **Backtick** returns to the take and resumes it if it was playing. **T** returns to the previous orbit clock.

Keep all `cut` and `move` keys identical, including frame numbers, eye positions and targets. A changed or missing camera track during a take leaves the old scene active. Restore the keys and retry, or press **U** to accept the new track and **T** to play it from the start.

For the [Chromium reload check](engineering/viewer-review.md#check-a-live-replacement), put the original ticket in a fresh player copy at `out/ticket/web` and run the following. Inspect the changed image alongside the restored one. The check also tries a broken rig and a stage without a camera track.

```sh
node examples/model-viewer/review/reload.mjs --player out/ticket/web --stage examples/night-line/ticket-stamp.stage --rig out/ticket/arc/ticket.rig --shot 38 --out out/review-ticket
```

## Check a rig before opening the player

After `make viewer` with the default Ninja generator and tests enabled, run these from the repository root.

```powershell
node engine/animation/ribbon.mjs out/ribbon.rig
out/viewer/pose-oracle.exe out/ribbon.rig
out/viewer/pose-oracle.exe out/counter/counter.rig
```

The last command uses the optional [counter build](../examples/night-line/README.md#flip-the-counter-sign). With `make viewer-web`, use `node out/viewer-web/tests/pose-oracle.js out/ribbon.rig`. Both versions run offline. The ribbon should report 121 poses and zero failures. Substitute your own trusted, metre-scale rig. No input is changed.

The [checker](../examples/model-viewer/pose-oracle.cpp) samples each clip at 60 Hz including its exact end, then blends into the next clip for a quarter second, wrapping from last to first. It uses the player's local transforms and morph weights. It independently computes joint matrices, normalized weighted skinning and inverse-transpose normals in double precision. This leaves track interpolation and the importer's interpretation of the source for a separate authoring-tool comparison.

A mismatch lists the first clip, tick, vertex and channel. Check positions within 0.1 mm, normals within 0.5°, exact packed previous positions, and containment by live and clip bounds. For a rejection, check degenerate normals or singular transforms, then re-export and retry. The checker rejects clips over 60 s, over 200,000 poses or over 200 million estimated vertex or palette and morph visits. Split long or complex studies. These are inspection limits. Run `--self-test` to exercise the tool without an asset.

## Play a clip with a stage

Try the [folding sign](../examples/night-line/README.md#flip-the-counter-sign). On Windows pass a static pack, `--stage scene.stage` and `--rig actor.rig` together. In the browser use `?stage&rig` with all three demo files. A standalone `.rig` still works. Dropping a GLB loads the static pose.

- In orbit, stepping the actor pauses the stage clock. Press **P** once to resume both.
- During a camera take, **P** pauses the take, **J/L** step whole camera frames and **K** restarts it. The take drives animation even if orbit was paused. **M/N** still change clips. Reversing time or switching clocks resamples the selected clip at the destination time and ends any blend. **T** returns to the orbit clock.
- The [viewer bounds](../examples/model-viewer/motion-bounds.hpp) include the stage and every clip. Large rotations can leave extra space around a model. Actor draw bounds still follow each pose. Vertex alpha can require a single-frame fallback in Studio. Remove the query string or open the example again to return to the static camera.

## Try a two-second clip

From the repository root, generate a small test strip using Node. The second command shows how to compile your own animated glTF file after installing the [compiler dependencies](../engine/animation/README.md#compile-gltf).

```sh
node engine/animation/ribbon.mjs out/ribbon.rig
node engine/animation/compile.mjs models/arm.glb out/arm.rig
```

If the mesh has several UV maps, [select the intended one in Blender](engineering/import-report.md#keep-the-right-uv-map). Check its colour and normal detail on both sides of a fold. The compiler reports a material and the two indices when maps disagree. Bake them onto one layout and recompile.

If the export includes an optional WebP or KTX2 texture, keep the embedded PNG or JPEG fallback. The rig compiler can use it without a decoder. For KTX2 output, append the trusted Basis transcoder directory. Rebuild the [matching material library](../engine/animation/README.md#compile-gltf) if the chosen image has a different name. A required WebP map needs re-export as PNG.

In a C++23 viewer, enable `ENGINE_BUILD_ASSETS` and `ENGINE_BUILD_ANIMATION` before adding the engine in CMake. Link `engine::animation` alongside `engine::device`. Load the scene before creating the pipeline. For WebAssembly, first mount the same bytes at the path you pass to `loadRig`.

```cpp
#include "examples/model-viewer/clip-player.hpp"

model_viewer::ClipPlayer clips;
auto scene = clips.loadRig("out/ribbon.rig", {.initialClipName = "bend"});
```

In the draw loop, pass elapsed seconds since the previous frame. Use zero on the first frame. Keep the scene in place for the pipeline's lifetime.

```cpp
if (clips.active() && !clips.advance(dt))
    throw std::runtime_error("Invalid playback interval");
clips.submit(pipeline, scene, view, lighting, effects);
```

At one second, the strip's top edge moves 0.84 units right and 0.12 up. The hinge stays put. At two seconds, the strip returns to its starting pose.

## Inspect and switch clips

- Pause with `clips.setPlaying(false)` and use `clips.seek(1.0)` to inspect the peak on the next draw. Resume with `clips.setPlaying(true)`. Check each return value. Invalid times and unknown clip names return false.
- Use `clipCount()` and `clipName(i)` to list the available clips. On a multi-clip rig, `selectClip(1, 0.2f)` blends into the second clip over 0.2 seconds of playback. A zero duration switches immediately and resets history.
- Call `setLooping(false)` to hold the last pose. At `scrubNormalized(1.0)`, a looping clip wraps to the start and a one-shot holds the end. Seek to zero to replay a finished clip.
- For a model change, prepare a new [ClipPlayer](../examples/model-viewer/clip-player.hpp) and scene together. Swap both in only after upload succeeds. Use an inactive player for static scenes.

Default skinning preserves vertex RGBA. Opt into `ClipOptions::packedMotion` only with a matching motion shader, an opaque actor at the end of the dynamic range and opaque vertex colours. It stores the previous position with RGB8. Pass camera cuts through `view.cut` so submission resets motion and history. Use the [engine animation API](../engine/animation/README.md#use-it-in-another-application) for independent actors sharing a stage.

## Follow the deformed surface

For smooth, deforming geometry, try the optional [surface reconstruction](../engine/animation/README.md#follow-the-deformed-surface). In a copy of the viewer stage, add `rig-surface 0` for the first draw of the attached rig. Choose a draw with its own vertices. The player rejects an absent rig, a missing draw, shared vertices across draws and conflicting UV orientations. Split the vertices or remove the line and reopen the stage to keep authored shading.

The [ticket](../examples/night-line/README.md#bend-the-ticket) demonstrates this on a moving sheet. The example runs the CPU pass after skinning and before upload. Look for shading that follows the bend, including the small curl near the corner. It cannot remove a ripple in the geometry or repair moving shadow bands.

## Cost

Sample and pose each active rig per frame.

## Limits

Inspect clip names in the imported model before selecting one.

[Compiled example](../examples/model-viewer/main.cpp) · [How this was measured](progress.md)
