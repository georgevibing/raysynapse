# Night Line

Look through the grille at a night ticket office. Follow the clock hand across the fanlight, pass the illuminated 07 sign and look down for the matching plate on the red case. The building, case, enamel letters, timetables, ceiling lamps and desk are modelled in [Blender](station.py). The regular [model viewer](../model-viewer/README.md) adds lighting, motion, a decal and airborne dust.

## Open the hall

Use a source checkout with the [viewer prerequisites](../model-viewer/README.md), Blender (tested with 5.1) and the [asset dependencies](../../raysynapse/assets/README.md). Run `pnpm install --frozen-lockfile` once. Set `BLENDER` to the executable if it isn't on PATH or in the standard Windows installation folder.

- From a Windows x64 developer prompt run `make night-line`.
- With the Emscripten environment active run `make night-line-web`. Open [the stage](http://127.0.0.1:8080/?stage). The bare URL loads the built-in camera. Add `&still` to pause at time zero.

Both targets share the generated pack in `out/night-line/`. A fresh build creates an editable `.blend`, a self-contained `.glb` and the compiled `.pack`. Preserve any local edits. When source changes, choose a fresh build directory, e.g. `make night-line BUILD=out/night-line-revision`. For custom output use `node examples/night-line/build.mjs --help`. This example is built locally and is separate from the downloadable alpha.

## Play the ten-second take

For a closer look at material response use [ink.stage](ink.stage). A small fixed light reflects across the plate as the camera moves. Compare the same shot with and without `--varnish`. Only the red and navy ink uses a lower [roughness multiplier](../../docs/fx.md#paint-roughness-under-a-mask). The finish needs a stage with a luggage plate.

```powershell
out/viewer/player/model-viewer.exe out/night-line/night-line.pack --stage examples/night-line/ink.stage --studio --quality high --shot-frame 42 --varnish --capture out/ink.png
```

For WebGPU, copy `out/viewer-web/player` into a fresh directory. Place `night-line.pack` and `ink.stage` there as `demo.pack` and `demo.stage`. Serve that directory with `node examples/model-viewer/serve.mjs <directory> 8080`. Open [the matte plate](http://127.0.0.1:8080/?stage&shot=36) and [the printed plate](http://127.0.0.1:8080/?stage&shot=36&varnish). Use **J/L** to step through the highlight. The original hall take also supports the option under dimmer light.

Press **T**. The first shot follows the 07 luggage plate, the second crosses the station clock and the last pulls back into the hall. **P** pauses or resumes. **J/L** step to the previous or next whole frame. Try stepping from 96 to 97 and back. The clock should replace the case immediately. **K** restarts playback. The last frame holds.

Use **backtick** to leave the shot and fly from its current position. The take waits until you return with **backtick**. Press **T** again to restore the previous orbit or **R** to return to the authored opening. Light and Studio edits persist across camera changes. Reload to restore all settings.

Open [frame 97](http://127.0.0.1:8080/?stage&shot=97) in the running browser player or capture it without UI on Windows.

```sh
out/viewer/player/model-viewer.exe out/night-line/night-line.pack --stage examples/night-line/night-line.stage --studio --shot-frame 97 --quality high --capture out/clock.png
```

Frames run from 0 to 300. For a different take, replace the final camera records in a copy of the stage. Each line gives an integer frame at 30 fps followed by eye and target in metres. The following two-second move holds for one second before cutting to the dial.

```text
cut 0 -3.09 0.39 2.85 -2.72 0.19 1.94
move 60 -2.53 0.28 2.60 -2.66 0.19 1.97
cut 90 0.82 3.22 2.32 0.03 3.61 0.54
```

Keep the first cut at zero. Avoid looking straight up or down. See [camera settings](../../docs/optics.md#stage-camera-takes) for limits. Remove all cut and move lines for an orbit-only stage. After changing the asset source, use a fresh build directory to protect earlier Blender files.

## Compare the image

1. Press **Y** to compare the Studio finish with single-frame rendering. Press **B** for bloom. Watch thin gaps in the grilles, the edges of the glowing numbers and detail inside the lamps. Studio starts enabled in these commands.
2. Drag to orbit. Press **backtick** to fly, move with **WASD** and **Q/E**, then press **backtick** again to return. **R** restores the stage's camera. **I** cycles debug layers. Return it to Off before a beauty capture.
3. Save a native PNG from a built player. Keep camera, resolution and time fixed. Repeat with [steady.stage](steady.stage) to remove just the dust and case plate.

```sh
out/viewer/player/model-viewer.exe out/night-line/night-line.pack --stage examples/night-line/night-line.stage --studio --quality high --capture out/night.png
```

Press **P** to pause or resume the staged clock and motes. The [review guide](../../docs/engineering/viewer-review.md) includes two repeatable camera moves. Use [marquee](marquee.json) to check bulb wobble. Use [fanlight](fanlight.json) to inspect the recessed joint above the sign after the cut and to compare the brass above the right grille on the way back.

## Flip the counter sign

Build the hall first. The optional [Blender script](counter.py) creates three actions on a brass hinge and a [new take](counter.stage) keeps the sign in view. Run Blender 5.1 from the repository root with a fresh output directory. Replace `blender` with its executable path if needed.

```sh
blender -b --factory-startup --python-exit-code 1 --python examples/night-line/counter.py -- out/counter
node raysynapse/animation/compile.mjs out/counter/counter.glb out/counter/counter.rig
out/viewer/player/model-viewer.exe out/night-line/night-line.pack --stage examples/night-line/counter.stage --rig out/counter/counter.rig --studio --shot-frame 1
```

For WebGPU copy the built `out/viewer-web/player` to a new directory, e.g. `out/counter/web`. Place the hall pack, `counter.stage` and `counter.rig` there as `demo.pack`, `demo.stage` and `demo.rig`. Serve that directory with `node examples/model-viewer/serve.mjs out/counter/web 8081`. Open [the paused take](http://127.0.0.1:8081/?stage&rig&still&shot=1) and enable Studio with **Y** if needed.

The sign starts green. Press **P** to watch it turn red, settle and return. Press **M** while playing to blend into the next action over a quarter second. The third action only tilts the sign. Try **Shift+M** to go back and **N** for an immediate cut. A paused blend waits for playback. **Backtick** leaves the shot for inspection and returns to it. **T** returns to orbit. See the [clock and seek rules](../../docs/playback.md) for precise stepping.

To [reload after editing](../../docs/playback.md#reload-a-running-scene), replace the compiled rig and press **U**. To switch between the sign and the ticket, replace the matching stage file too. Use copies for this experiment. **T** starts the new take.

The stage positions this model with `rig-origin` in metres. Only the example knows the counter height. Keep the rig separate from the hall pack when replacing either asset. Reopen the ordinary hall to restore the previous scene. The script refuses to overwrite an existing Blender file or GLB.

The optional counter take uses a seventh shadowed light under the trim. To see the cost and contact change, copy `counter.stage` and change only `shadow 0 2.46 0.49` to `point 0 2.46 0.49`. Keep the rest of the line. Compare the front feet at frame 60 and the wider moving shadow at frame 20. Reload the original to restore the shadow. The same change can affect the desk lamp behind the bars. Thin highlights on brass still flicker.

## Adapt the shot

Edit a copy of [night-line.stage](night-line.stage). The file uses metres in the pack's Y-up frame. Record one `view yaw pitch zoom azimuth` in radians with a zoom factor. Set directional RGB with `key`. Each `point` lists position, RGB candela, range and emitter radius. Use `shadow` for up to seven points with paged shadows. Each reserves six faces at five 256 px pages per face. `spin` takes a node name without spaces and a signed rate in degrees per second about its local Z axis. `fx` takes the projected plate centre followed by the emitter centre. Remove the line for unrelated geometry. These options belong to the example.

For your own asset, use metre scale, apply transforms, supply normals and use one UV set per primitive. Export a binary glTF. Try the static GLB in the browser first and inspect the [import report](../../docs/engineering/import-report.md). For the staged player compile the GLB with `node raysynapse/assets/compile.mjs input.glb out/custom.pack`. Pass the pack and a matching stage to the same executable. For web, serve the pair as `demo.pack` and `demo.stage` in a separate viewer build. A failed stage load can be bypassed by removing the query string.

### Inspect the pendant and plate

Play the take with **T**. After the second cut watch the rim of the right-hand pendant. Its closed brass shell now hides the rear face. Keep the rear face hidden when editing the solid. Open strips need their own material. The [motion log](../../docs/progress.md#c13-coverage-and-frame-comparison) records a separate trim flash that remains unresolved.

The plate needs one visible opaque draw covering the entire 170 × 90 mm rectangle. Shared triangle edges are fine. Overlaps, holes and panels at different depths can make the stage fail to load. Keep the projected panel flat within 0.01 mm and at most 256 clipped triangles to bound this example’s load-time checks. If it fails, restore the original receiver or open the pack without the stage to inspect the surface. The shared decal projector has no such triangle limit.

**Limits.** This is a front-facing set with a walkable inspection area. It uses a fixed rigid clock, the [CPU effects example](../../docs/fx.md), six shadowed lights (seven in the counter take) and additional unshadowed fills. The projection needs a stationary flat +Z surface. Glass volume, reflections, indirect transport, lens blur and GPU particle simulation remain outside this shot. Check the [test log](../../docs/progress.md) before drawing quality or performance conclusions. See [asset credits](../../NOTICES.md#night-line).

## Bend the ticket

Build the hall and viewer first. This example separates a paper ticket from its rigid brass clip. When the paper curls, the stock's printed lines follow the bend. Inspect the free edge and the shadow on the board. The close camera deliberately exposes shadow steps on the coupon.

Use the same [Playwright and Chromium setup](../../docs/engineering/viewer-review.md#capture-the-railway-hall) as the measurement tool. The ink generator draws original text and lines in IBM Plex Mono and Manrope. It runs locally. Choose fresh paths for each build.

```powershell
$example = "examples/night-line"
node "$example/ticket-ink.mjs" out/ticket/face.png
blender -t 2 -b --factory-startup --python-exit-code 1 --python "$example/ticket.py" -- out/ticket/arc
node raysynapse/animation/compile.mjs out/ticket/arc/ticket.glb out/ticket/arc/ticket.rig
out/viewer/player/model-viewer.exe out/night-line/night-line.pack --stage "$example/ticket.stage" --rig out/ticket/arc/ticket.rig --studio --shot-frame 38
```

For WebGPU follow the [counter steps](#flip-the-counter-sign) with a fresh web directory. Use the same pack and substitute `ticket.stage` and `out/ticket/arc/ticket.rig` as `demo.stage` and `demo.rig`. Open the [ticket camera](http://127.0.0.1:8081/?stage&rig&still&shot=38). Toggle Studio with Y. Press T to return to orbit and T again for the take. Backtick enters or leaves free flight.

The [stage](ticket.stage) selects actor draw 22. Remove the `rig-surface` line from a copy and reopen it to compare the original shading. Other models can use a different index. If the mesh order changes, inspect the compiled draws and update the index. The engine has no knowledge of the ticket, clip or camera.

For a diagonal cancellation stripe over the inspection coupon, use [ticket-stamp.stage](ticket-stamp.stage) in the same command or copy it to `demo.stage` in the browser. Compare frames 0, 38 and 60 with the unmarked stage. The stripe should bend with the paper, staying on the same printed characters and clear of the reverse side and brass clip. The [viewer](../model-viewer/README.md) binds it to the front of the paper once, using the existing rig without a new texture.

### Check the difficult bend

The five-joint stress version deliberately stretches and ripples. Keep it as a regression case for the [surface frame test](../../docs/playback.md#follow-the-deformed-surface). Run these commands from a C++23 developer shell after making the ink above.

```powershell
blender -t 2 -b --factory-startup --python-exit-code 1 --python "$example/ticket.py" -- out/ticket/stress --stress
node raysynapse/animation/compile.mjs out/ticket/stress/ticket.glb out/ticket/stress/ticket.rig
cmake -S "$example/review" -B out/ticket-review -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/ticket-review --target ticket-check
out/ticket-review/ticket-check.exe out/ticket/stress/ticket.rig out/ticket/stress/eval.txt 22
```

Expect 3,325 interior samples at each of 121 ticks, positions within 0.1 mm, normals within 0.5° of Blender, valid bounds and exact previous positions. Omit the final 22 to reproduce the expected normal failure. Repeat with the arc files for a gentler bend. The checker reads trusted local outputs in the layout written by [ticket.py](ticket.py). It excludes the cut edge and hardware. Rebuild both files together after an edit.
