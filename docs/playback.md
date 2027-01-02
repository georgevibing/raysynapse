# Play a skeletal animation

Compile an animated glTF into a rig, then play, pause, step and blend its clips in the model viewer or in your own loop. A fresh Blender export reloads into the running scene and keeps the current action and camera take.

## Use it

The [game starter](../examples/starter/README.md#use-your-own-model) plays imported clips and blends between them. To choose clips from game values, use an [animation graph](animation-graph.md). The [model viewer](../examples/model-viewer/README.md) reads joint and morph tracks from a `.rig` file and static geometry from a `.pack`. The starter uses `.pack` for both, so copy an animated starter pack to a `.rig` name to inspect it.

### Open the built player

Run `node raysynapse/animation/ribbon.mjs out/ribbon.rig` and launch `out/viewer/player/model-viewer.exe out/ribbon.rig --clip-time 1`. Omit `--clip-time 1` for normal playback. For WebGPU, generate the same fixture with `node raysynapse/animation/ribbon.mjs out/viewer-web/player/demo.rig`, then `make serve` and open [the animated viewer](http://127.0.0.1:8080/?rig). Add `&still` to hold the start pose.

| Key | Action |
|---|---|
| **P** | Pause or resume |
| **J**, **L** | Pause and step ten percent back or forward |
| **K** | Rewind |
| **N** | Cut to the next clip. With **Shift**, the previous one |
| **M** | Blend to the next clip over 250 ms of playback. With **Shift**, the previous one |

A second blend starts from the current pose and a seek cancels a blend.

### Play a clip in your own loop

Generate a small test strip, or compile your own animated glTF after installing the [compiler dependencies](../raysynapse/animation/README.md#compile-gltf):

```sh
node raysynapse/animation/ribbon.mjs out/ribbon.rig
node raysynapse/animation/compile.mjs models/arm.glb out/arm.rig
```

In CMake, enable `RAYSYNAPSE_BUILD_ASSETS` and `RAYSYNAPSE_BUILD_ANIMATION` before adding the engine. Link `RaySynapse::animation` alongside `RaySynapse::device`. Load the scene before creating the pipeline. For WebAssembly, first mount the same bytes at the path you pass to `loadRig`.

```cpp
#include "examples/model-viewer/clip-player.hpp"

model_viewer::ClipPlayer clips;
auto scene = clips.loadRig("out/ribbon.rig", {.initialClipName = "bend"});
```

In the draw loop, pass the seconds since the previous frame, zero on the first. Keep the scene in place for the pipeline's lifetime.

```cpp
if (clips.active() && !clips.advance(dt))
    throw std::runtime_error("Invalid playback interval");
clips.submit(pipeline, scene, view, lighting, effects);
```

At one second the strip's top edge moves 0.84 units right and 0.12 up while the hinge stays put. At two seconds it is back at its starting pose.

### Inspect and switch clips

- **Pause and seek.** `clips.setPlaying(false)`, then `clips.seek(1.0)` shows the peak on the next draw.
- **List and blend.** `clipCount()` and `clipName(i)` list the clips. `selectClip(1, 0.2f)` blends into the second clip over 0.2 seconds. A zero duration switches at once and resets history.
- **Loop or hold.** `setLooping(false)` holds the last pose. At `scrubNormalized(1.0)` a looping clip wraps and a one-shot holds the end. Seek to zero to replay.
- **Change the model.** Prepare a new [ClipPlayer](../examples/model-viewer/clip-player.hpp) and scene together and swap both in after upload succeeds.

Pass camera cuts through `view.cut` so submission resets motion and history. Opt into `ClipOptions::packedMotion` only with a matching motion shader, an opaque actor at the end of the dynamic range and opaque vertex colours. For independent actors sharing a stage, use the [engine animation API](../raysynapse/animation/README.md#use-it-in-another-application).

### Play a clip with a stage

Try the [folding sign](../examples/night-line/README.md#flip-the-counter-sign). On Windows pass a static pack, `--stage scene.stage` and `--rig actor.rig` together. In the browser use `?stage&rig` with all three demo files. During a camera take, **P**, **J/L** and **K** pause, step and restart the take, and **T** returns to orbit.

### Reload a running scene

Export the edited model from Blender as a GLB with **Animation** enabled, outside the served directory. Compile it to the rig the player uses, here the [counter sign](../examples/night-line/README.md#flip-the-counter-sign) in a built web viewer:

```sh
node raysynapse/animation/compile.mjs --require-clip out/counter/counter.glb out/viewer-web/player/demo.rig
```

Wait for **Updated**, then press **Shift+U** to keep the current action or **U** to start the first clip.

- **Windows** rereads the paths given at launch. To share the file above, open `out/viewer/player/model-viewer.exe out/viewer-web/player/demo.rig`.
- **Chromium** rereads the fixed files for `?stage`, `?rig` or `?stage&rig`: `demo.pack`, `demo.stage` and `demo.rig` beside `index.html`. If serving the counter example from `out/counter/web`, use `out/counter/web/demo.rig` as the output.

**Shift+U** keeps the action, its speed and place, a pause, a running fade and an active camera take. It matches the full name, including case, so give actions unique, stable names in Blender. **U** returns to orbit. Replace all files first.

### Keep the camera take through an edit

Build the [bending ticket](../examples/night-line/README.md#bend-the-ticket). Use a copy of `ticket.stage` and start at `--studio --shot-frame 38` on Windows or [frame 38 in Chromium](http://127.0.0.1:8081/?stage&rig&still&shot=38) with the copy named `demo.stage`. Replace the copy with [ticket-stamp.stage](../examples/night-line/ticket-stamp.stage) and press **Shift+U**: the take stays paused at frame 38 and the cancellation stripe appears on the same bend.

Keep all `cut` and `move` keys identical, including frame numbers, eye positions and targets.

### Check a rig before opening the player

After `make viewer` with the default Ninja generator and tests enabled, run these from the repository root.

```powershell
node raysynapse/animation/ribbon.mjs out/ribbon.rig
out/viewer/pose-oracle.exe out/ribbon.rig
out/viewer/pose-oracle.exe out/counter/counter.rig
```

The last line needs the optional [counter build](../examples/night-line/README.md#flip-the-counter-sign). With `make viewer-web`, use `node out/viewer-web/tests/pose-oracle.js out/ribbon.rig`. The ribbon should report 121 poses and zero failures. Then check your own rig in metres. The tool changes no input.

### Follow the deformed surface

Optional [surface reconstruction](../raysynapse/animation/README.md#follow-the-deformed-surface) makes shading follow smooth, deforming geometry. In a copy of the viewer stage, add `rig-surface 0` for the first draw of the attached rig, a draw with its own vertices.

### One library of clips for many characters

Export the clips once with any mesh on the skeleton. Give them to each model that has it, before you build an [animation graph](animation-graph.md) for it:

```cpp
stage.shareClips(baker, library, bakerHip / libraryHip); // With Stage.
anim::shareClips(rig, libraryRig, hip / libraryHip);     // With your own Rig.
```

Joints match by name and each character keeps its own bone lengths. The last value, its hip height over that of the library, scales travel and pace so feet stay on the ground.

## Cost

- **Every frame** samples and poses each active rig.
- **Surface reconstruction** adds a CPU pass after skinning and before upload.
- **`packedMotion`** stores the previous position with RGB8.
- **A reload** reads the files separately and rebuilds synchronously. Expect a short pause.

## Limits

- **Shared clips need one skeleton.** The rest angle of every animated joint must agree within a degree. Hands on a prop do not follow another arm length: use a [limb](animation-graph.md#ik).
- **Dropped GLBs** load in their rest pose. They, Pocket Cosmos and the built-in browser camera have no reloadable file set.
- **Fades.** Interrupting a fade with another blend leaves a mixed pose without a source clip.
- **Clocks.** Reversing time or switching clocks resamples the clip and ends any blend. Startup seek and pause arguments apply only at launch.
- **Viewer bounds** include the stage and every clip, so large rotations can leave space around a model. Vertex alpha can need a single-frame fallback in Studio.
- **Surface reconstruction** cannot remove a ripple in the geometry or repair moving shadow bands.
- **The rig checker** refuses clips over 60 s, over 200,000 poses or over 200 million estimated vertex or palette and morph visits.

## When it fails

- **Sharing clips is refused.** The error names the clip whose name is taken or the bone that rests at another angle. The model is unchanged.
- **No clip targets the exported scene.** The compiler keeps the previous rig. Check the selected scene, action and Animation setting and export again. A clip can hold a single pose: step with **J/L** to check.
- **Shift+U finds no match.** Inspect clip names in the imported model. If the selected name is missing, blank or ambiguous, or a camera track changed during a take, the old scene stays active. Restore the name or keys and retry. Or press **U** to accept the new first clip, then **T** to play a new track from the start.
- **A reload follows an interrupted fade.** Resume playback, let it finish and retry, or press **U** to restart.
- **Validation fails.** Correct the file named in the title or notification and retry. If a device failure also stops the old pipeline returning, relaunch with known-good files.
- **The checker reports a mismatch.** It names the first clip, tick, vertex and channel. For a rejection, check for degenerate normals or singular transforms, then re-export and retry.
- **A call returns false.** `advance`, `seek` and `selectClip` return false for invalid times and unknown clip names. Check each return value.
- **UV maps disagree.** The compiler names the material and the two indices. [Select the intended map in Blender](engineering/import-report.md#keep-the-right-uv-map) or bake them onto one layout and recompile.
- **A texture is WebP or KTX2.** Keep the embedded PNG or JPEG fallback, which the compiler reads without a decoder. A required WebP map needs a re-export as PNG. For KTX2 output, append the trusted Basis transcoder directory and rebuild the [matching material library](../raysynapse/animation/README.md#compile-gltf) if the image name changed.
- **`rig-surface` is rejected.** The player refuses an absent rig, a missing draw, vertices shared across draws and conflicting UV orientations. Split the vertices, or remove the line and reopen the stage to keep authored shading.

[Compiled example](../examples/model-viewer/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#play-an-animation)
