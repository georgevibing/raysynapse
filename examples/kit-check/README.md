# Check shaders and text on a GPU

## Raster options

Use fresh output directories for each command.

```sh
out/kit-check/player/kit-check.exe out/options-win --options --debug
node examples/kit-check/check.mjs --options out/options-win
node examples/kit-check/check.mjs --options --web out/kit-check-web/player out/options-web
```

In a browser the whole set takes several minutes. `--options --part 3/12 --web out/kit-check-web/player out/options-web-3` draws and checks the third of twelve parts, about a minute each. Pictures that are compared with each other stay in one part. The program draws the same parts: `kit-check out/options-win-3 --options --part 3/12`, then `node examples/kit-check/check.mjs --options --part 3/12 out/options-win-3`.

The fixture pairs fog, ambient occlusion, screen reflections, indirect surfaces, cascades, terrain and material lobes. Each permitted pair draws eight frames. Lobed cases draw plain materials on frames 2 and 3 and then restore transmission. The standalone lobe check grades the packed colour and scalar channels against sphere references. Inspect the skinning, cutout, glass, light and shade in the PNGs. The automatic check rejects flat or empty images. It also replays each allowed pair twice, removing one contribution at a time. Compare the floor strip below the ball with and without the reflected ball, including in the layered scene. For a pair `a-b`, inspect `a-b.png`, `a-b-no-a.png` and `a-b-no-b.png`. The [grader](options.mjs) counts pixels changed by more than two codes in each receiving region. It rejects a repeated control in place of each effect. The separate prepared-profile check has no matched partner. The prepared profile case switches the map size, coverage and cascade fit and tries an invalid selection. For the larger field list run the `raysynapse-raster-options-tests` CTest. Edit `raysynapse/device/raster-options.def` and run `node tools/raster-options.mjs --write` when adding a setting.

The automatic diffuse pairs use a scene emitter and the shared technique, including separate controls for a host surface, vertex displacement, cloth sheen, brushed metal anisotropy and the animated GPU skin. The glass control is `lobes-diffuse`. Look for at least 10,000 receiving pixels changing by over two codes with diffuse off, plus a change in the paired effect's own region. The skin control holds its palette still. For automatic local shadows, compare `automatic-shadows.png` with `automatic-unshadowed.png` from the same point light. At least 100 pixels in the lower part of the room must darken by over two green codes. Both draws check the reported technique.

The `diffuse-mode-*.png` series repeats the host material with off, shared, automatic, low and enhanced in that order. Each enabled mode must change at least 10,000 pixels by over two codes. Automatic must select `surface` on both players and match shared byte for byte. Only an explicit enhanced request can select `rayTraced`. WebGPU falls back to `surface`.

## Reproject the previous pose

Compare the existing velocity and history views on the two players. Use fresh output directories.

```sh
out/kit-check/player/kit-check.exe out/vectors-win --vectors --debug
node examples/kit-check/check.mjs --vectors out/vectors-win
node examples/kit-check/check.mjs --vectors --web out/kit-check-web/player out/vectors-web
```

The [motion check](vectors.hpp) pans a rigid surface and replaces a streamed page while its neighbour moves. It also plays the starter robot's Walk clip on the CPU and four independent phases on the GPU. In the crowd test the first camera cuts every frame. The second keeps moving. The reference rasterizes both CPU poses in an orthographic view and projects each current point back onto its previous triangle. Both frames must show that same triangle throughout the surrounding 3 × 3 pixels. The planar checks use exact translation and include jitter. A fifth route lifts the mesh with [a material](wave.slang) that changes both phase and time. Dropping either input gives the wrong previous position.

The [grader](vectors.mjs) decodes the red and green velocity channels, checks that the projected point is covered in the earlier image and writes worst positions to `vectors.json`. Maximum error is 0.25 output pixel at 960 × 540. Reversing motion or setting it to zero must fail. An equal-depth page replacement must reject history locally, preserve the other draw and recover on the next frame. Keep the four PNG and JSON pairs per route for inspection. Check that the shader directory and `robot.rig` came from the same build if a pose is missing.

## Thin detail in motion

Run the [temporal replay](temporal.hpp) in fresh output directories after building both players.

```sh
out/kit-check/player/kit-check.exe out/detail-win --temporal --debug
node examples/kit-check/check.mjs --temporal out/detail-win
node examples/kit-check/check.mjs --temporal --web out/kit-check-web/player out/detail-web
node examples/kit-check/check.mjs --temporal --gates out/detail-web
```

The last command regrades the saved browser files and returns a failure for any missed image limit. Use the same command with `out/detail-win` for Windows. Without `--gates`, image misses print as `GATE NOT MET` and regressions in cuts, target isolation or the walking history check fail the run. Keep both sets of results. An old capture with only the stock controls can still be graded.

At one and four scene samples, compare `pan-stock` with `pan-native`, `pan-scale67` and `pan-scale50`. Each repeats a 120-frame turn over wires and small lamps. The [grader](temporal.mjs) measures changes against a spatial reference with 16 × 16 samples per pixel and, for reduced resolutions, against the new native resolve. Each ratio uses the matching single-sampling error against that same reference. At both reduced scales repeat the occlusion, sun, exposure, resize and cut checks against both images. Test each target alone and beside a second camera running in reverse. Inspect the top of the dark card and the bottom border for flashes. Check the last `still` frame against native and the `trail` series for a bright square lingering on the dark wall. The test verifies the active scale and internal size at every candidate draw. For the limits and the original failing frame see [the comparison plan](../../docs/engineering/temporal-plan.md).

The `slide`, `skyline` and `mirror` runs move a turned card past a wall, open sky and a mirroring wall while the lens pans. The grader compares the pixels within one pixel of its outline with the 16 × 16 reference at six frames. With the larger history and one sample, the error must stay within what FSR 2.2.1 leaves on the same frames, and nothing over two codes may stay behind the card. The stock filter must stay below 0.9 of single sampling there, and keep 75% of the contrast of the wires in `pan-stock-1x`. A mirrored view at native size draws the stock filter, so that run has no native row. Build with `-DKIT_CHECK_COST=ON` and run `kit-check --temporal-cost` for the indicative D3D12 cost of the resolve.

The `start` and `leave` runs show five thin wires halfway to a wall, in perspective. They rest for twelve frames. Then the camera sets off in `start` and the wires do in `leave`. The grader looks at three later frames where the 16 × 16 reference is even and allows two codes. The last frame at rest is the control and must fail. `start` is a regression check. `leave` misses its limit and prints `GATE NOT MET`.

The `drive` run repeats the first half of the pan in a world 100 times larger, so the camera covers 22.5 m/s and the picture has to stay the same. It may be one code away from the pan. In `roll` the camera leans 6 degrees to each side and passes level at its fastest, where the still reference holds.

The kit opts in to `quality.temporalHistory = gpu::TemporalHistory::surface` for the scaled chart sequences. The renderer default `automatic` keeps the previous reconstruction at rest. The surface option is experimental. A fine pattern can briefly break up when the view settles.

Inspect `technique` and `coverage` in `temporal.json` for the final tick of each scaled sequence. On D3D12 and WebGPU, the surface option on `supersampled` uses coverage from tick 2 of `still` while the view and objects stay fixed. Expect `estimated` for one scene sample and `samples` for four. The first two ticks and the moving sequences must report `none`. The test checks `temporalState()` after each draw, including viewport, history allocation and coverage on independent targets and resizes. Configure the kit again with `-DKIT_CHECK_OUTPUT_HISTORY=ON` to force `shared` with `none` for coverage. Use fresh output folders. Restore `OFF` to repeat the surface request. Compare both with the [same limits](../../docs/engineering/temporal-quality.md). A strict failure records the original miss even when the candidate matches the vendor reference.

Before the native one-sample still, a separate pipeline changes node visibility, draw visibility, emission, base colour and both shadow-casting flags one at a time. Each change and its reversal must interrupt coverage immediately. A settled view can accumulate again two ticks later. A failure names the edit and tick. The scored still starts on a fresh pipeline.

For a separate composition test, configure and rebuild the kit on each API with `-DKIT_CHECK_TEMPORAL_EFFECTS=ON` and run the existing `--options` and `--exposure` checks below in fresh folders. The selected pairs and their controls ask for 67% and test the submitted technique. The atmosphere controls exercise one and four scene samples. Keep the switch off for the ordinary full-size checks.

### Record resolve inputs

For an offline comparison, use a separate build with `KIT_CHECK_RECORD_INPUTS=ON`. This test-only build instruments a private engine copy and runs the opaque chart with automatic history. It excludes the separate edit probe and the surface opt-in. The normal kit and SDK stay unchanged. Use Node 24, the kit's usual dependencies and hardware WebGPU in Chromium. The Windows capture enables the debug layer.

```powershell
cmake -S examples/kit-check -B out/record-win -G Ninja -DCMAKE_BUILD_TYPE=Release -DKIT_CHECK_RECORD_INPUTS=ON
cmake --build out/record-win --target kit-check
emcmake cmake -S examples/kit-check -B out/record-web -G Ninja -DCMAKE_BUILD_TYPE=Release -DKIT_CHECK_RECORD_INPUTS=ON
cmake --build out/record-web --target kit-check
node examples/kit-check/record/capture.mjs --win out/record-win/player out/input-win --pilot
node examples/kit-check/record/capture.mjs --web out/record-web/player out/input-web --pilot
$env:KIT_CHECK_RECORDED_INPUTS='out/input-win'
node --test examples/kit-check/record.test.mjs
```

Run the test again with the browser directory. For complete scoring remove `--pilot` and choose fresh directories. The six supersized spatial controls remain PNGs. Use the other PNGs only to check a replay. Saved inputs exclude all previous colour and detail histories. Keep readback and compression outside timed runs.

Read `record.json` or each sequence's `step.json`. Every tick in `inputs` points to `<sequence>/<tick>.bin.gz`. A second target uses `other` and `<tick>-other.bin.gz`. Width and height describe the complete backing textures. The scene occupies the top-left rectangle given by `sceneWidth` and `sceneHeight`. After gzip decompression the little-endian fields are in the following order. Set N to width × height × samples. Every plane is row-major with consecutive samples per pixel.

| Bytes | Contents |
|---|---|
| 768 | Resolve frame constants, including both view matrices, jitter and exposure |
| 8 N | RGBA16F scene colour before the resolve |
| 8 N | RGBA16F motion, previous depth and current depth |
| 4 N | Unsigned draw index, or `0xffffffff` for clear |
| 112 | Output constants for the metering and display passes, zero when inactive |
| 32 | Prior meter state for comparison only. Rebuild exposure from the start when replaying. |

This recorder relies on the chart's opaque unit alpha and small draw indices. It carries the exact index plus one in covered alpha and restores unit alpha when saving. Do not apply it to blended materials. If capture reports a missing map or stale adapter, check the selected build and update the named insertion point in [the test adapter](record/prepare.mjs) before rebuilding. `node --test examples/kit-check/record.test.mjs` tries all five observations against the engine without a device or a compiler.

To supply the optional [thin mesh widths](../../raysynapse/render/README.md#supply-the-width-of-a-thin-mesh) for the wires, grille and lights, configure with `-DKIT_CHECK_THIN_GEOMETRY=ON`. The two spatial reference resolutions keep their original geometry. A separate colour recording retains the actual coverage in alpha. To collect draw numbers as well, configure a second build with both thin geometry and `-DKIT_CHECK_RECORD_IDENTITIES=ON`. Use `-DKIT_CHECK_RECORD_INPUTS=ON` for both. The identity pass disables colour blending and carries the nearest draw index in alpha. Only the colour pass is suitable for display comparisons.

```sh
node examples/kit-check/record/capture.mjs --win out/colour/player out/chart-colour
node examples/kit-check/record/capture.mjs --win out/identity/player out/chart-identity
node examples/kit-check/record/merge.mjs out/chart-colour out/chart-identity out/chart-paired
```

For WebGPU substitute `--web` and the matching browser player folders, using new output paths. Merge checks camera constants, current and previous depths and coverage masks before replacing only the unsigned ID plane. Inspect `velocity.jsonl` for half-float rounding differences between the two runs. Keep the primary colour pass's motion and exposure. If the checks fail, rebuild both players from matching inputs and repeat the two captures.

To observe the output-resolution foreground separately, add `-DKIT_CHECK_RECORD_FOREGROUND=ON` to both builds. This selects the 87 scaled sequences and surface history. The primary folder contains the actual composed PNGs and the background before reconstruction. Its sibling ending in `-fg` contains the separate per-sample foreground before depth testing against the reconstructed background. Foreground RGB is premultiplied and A holds coverage. Its viewport spans the output. Both folders preserve the same frame constants because the foreground vertex shader removes jitter explicitly. Merge the two foreground recordings into `out/chart-paired-fg` as follows.

```sh
node examples/kit-check/record/merge.mjs out/chart-colour-fg out/chart-identity-fg out/chart-paired-fg
```

Set `KIT_CHECK_RECORDED_INPUTS` to the merged background path and run the test above. The test checks both layers. Set `KIT_CHECK_RECORDED_LAYER` too if the foreground folder uses another name. The scaled selection needs matching ordinary controls and spatial references for full chart grading.

### Native spatial reference on Windows

Measure what the wire chart can retain without temporal reconstruction. From the renderer root, use a separate D3D12 build, the usual kit dependencies and two fresh capture directories. The capture waits for readback on every frame. Keep it separate from timing.

```powershell
cmake -S examples/kit-check -B out/ceiling-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKIT_CHECK_TEMPORAL_CEILING=ON -DKIT_CHECK_CEILING_GRID=16
cmake --build out/ceiling-build --target kit-check
out\ceiling-build\player\kit-check.exe out/ceiling-raw --temporal --debug
node examples/kit-check/temporal-ceiling.mjs out/ceiling-raw out/ceiling-display
node examples/kit-check/check.mjs --temporal --gates out/ceiling-display
$env:KIT_CHECK_TEMPORAL_CEILING_CAPTURE = 'out/ceiling-display'
node --test examples/kit-check/temporal-ceiling.test.mjs
```

In `temporal-samples.json`, each `ceiling` step draws every tick with a regular grid of unjittered samples per output pixel. The example uses 16 × 16. Repeat with `-DKIT_CHECK_CEILING_GRID=8` for the default 64-sample comparison. Two full 16 × 16 render targets exceed the combined memory budget. Those two target checks draw the left and right halves separately on the same sample grid. Each half still draws both views in the paired check.

The automatic sequence replays the measured gain from the same tick of its single-sample control. The [display filter](temporal-ceiling.mjs) averages linear light before Reinhard and sRGB, producing 320 × 180 PNGs except during the three smaller resize frames. The original 8× and 16× stills and turning-light images remain independent scorer inputs. The history-weight walk still runs on the temporal pipeline. Its spatial colour counterpart is saved separately.

Read `ceiling.json` for the [original scorer](temporal.mjs) results, including the motion ratio against the one-sample control. `ratio4` uses the same ceiling with the four-sample control. Compare still captures with `still-ceiling-1x-119.png`. A missed gate returns a nonzero status and keeps the scores and frames. If the manifest is missing, verify that the build has only the ceiling reference enabled. Use a standard build for ordinary player comparisons.

### AMD FSR 2.2.1 reference on Windows

Use a separate Ninja build from an x64 Visual Studio developer prompt. Install the normal kit dependencies, put `slangc` and the Windows SDK's `fxc` on PATH and enable the D3D12 debug layer. The [test build](fsr.cmake) downloads a [pinned archive](../../NOTICES.md#optional-windows-test-dependency), runs its Windows shader compiler and builds the API and Direct3D 12 backend from source. Use a new capture directory.

```bat
cmake -S examples/kit-check -B out/ref-win -G Ninja -DCMAKE_BUILD_TYPE=Release -DKIT_CHECK_FSR2=ON
cmake --build out/ref-win --target kit-check
out\ref-win\player\kit-check.exe out/detail-fsr --temporal --debug > out/detail-fsr.log 2> out/detail-fsr.err
set KIT_CHECK_FSR2_CAPTURE=out/detail-fsr
node --test examples/kit-check/fsr.test.mjs
node examples/kit-check/check.mjs --temporal --gates out/detail-fsr
```

The [capture test](fsr.test.mjs) checks the log, per-step metadata and frame counts. Expect 20 first dispatches on the RTX 4090, one per scale and sequence, with no D3D12 warnings or errors. The last command applies the same image gates to the saved files. A missed threshold still exits nonzero. Read the original limits and measured values even when comparing against reference parity.

Only `native`, `scale67` and `scale50` steps marked `AMD FSR 2.2.1 DX12` in `temporal.json` use the reference. These are one-sample pan, uniform reveal, still, bright-square and moving-outline runs. Native uses identical input and output dimensions. Both reduced sizes round up. The single-sample and stock pans remain controls. The larger still and light frames supply the grader's spatial references.

The [adapter](fsr.hpp) keeps a context per view. It takes the renderer's exposed HDR before display mapping, strips the attachment scale and composites the clear colour. The [conversion pass](fsr-prepare.hlsl) preserves previous-minus-current UV motion and the signed projection jitter. Both use input dimensions for the pixel conversion. FSR assumes perspective depth. For the orthographic chart, the pass re-encodes the D32 sample as perspective device depth at the same axial distance and clipping planes. The chart keeps its projection and passes its nominal 0.8 radian field of view to FSR's perspective calculations. This is an approximation for an orthographic lens. No sharpening or optional masks are applied. The final pass keeps normal display mapping with its own temporal feedback disabled.

This comparison executable is only for the reference run. Use the ordinary build for all other checks, the browser and packaged games. The option defaults off. If the hash or compiler check fails, verify the pinned archive and build tools before retrying. The build adds its call where the Direct3D 12 backend names the constants that the shared resolve reads. `make check` and the configuration both stop when a line that the build extends has changed. Then update the [adapter](fsr.cmake) and inspect the generated `kit-fsr2/transport.cpp` before scoring anything.

## Indirect light

For the [experimental panel path](../../docs/ambient-occlusion.md#try-one-rectangular-light), add `-DRAYSYNAPSE_EXPERIMENTAL_PANEL_GI=ON` to both CMake configurations in fresh build directories. Run the same commands with those players. The slide checks that panel sampling ran, then switches to per-pixel rays and back. The sphere should keep its contact shadow while the floor behind the moving block brightens. Rebuild with the option off for the baseline.

With the builds below, use fresh directories for each capture.

```sh
out/kit-check/player/kit-check.exe out/indirect-win --indirect --debug
node examples/kit-check/check.mjs --indirect out/indirect-win
node examples/kit-check/check.mjs --indirect --web out/kit-check-web/player out/indirect-web
```

### Automatic diffuse light

The final four 320 × 180 shots check probe repeatability and traversal. `room-probes-software`, `room-probes-repeat` and `room-probes-prefer` use fresh fields, the same view and 16 warmups. The first two must match exactly in all three colour channels. If they differ, rebuild the grid shaders and check that every probe update reads the same [previous field](../../docs/progress.md#give-every-probe-the-same-previous-light). `room-probes-return` switches back to software in place. In `room.txt` only the third can report `hardwareProbes`, on a supported DXR device. All four must report `probes` on WebGPU. A software fallback can pass image checks but cannot prove acceleration. Check that at most 1% of pixels differ from software by more than two codes in any RGB channel. The disabled control must differ at over 10% of pixels. For a failed comparison inspect the saved images and [geometry limits](../../raysynapse/device/README.md#hardware-traversal-for-probes).

The room sequence slides the short block under a stationary panel at 1920 × 1080. The wall beside the moving block should dim gradually. In `room.json`, `motion["traced-slide"]` records the mean green code of two 16 × 16 patches for ticks 0 through 17. The changes from 8 to 9 and from 16 to 17 must each stay within four codes on the wall. The floor exposed between ticks 5 and 8 must brighten by more than four. After the slide, `room-traced-path-0.png` through `room-traced-path-3.png` hold the pose. Rays start twice at every pixel, then twice at light points on the same view. Both history fields must keep the exposed floor lit. Check `observations["traced-slide"]` for the largest wall step across all 18 frames, including its sign and ending tick. For a failure, compare the adjacent `room-traced-slide-*.png` files, check the selected technique in `room.txt` and rebuild both the player and its shaders before repeating in a fresh directory.

Track the first floor row below the projected front edge on ticks 6–17. The positive green step to the next row must average at most five codes per tick. No more than 5% of columns may exceed 15. Across the next ten rows, at most 5% of samples may sit more than six green codes below the mean of their vertical neighbours. Also check the tall block at x 807, rows 458–709. Its mean red difference from the two adjacent columns must stay within one code at each tick. The checks inject bright floor rows, dark dashes and a dark column. If a column flashes, compare motion depth to the stored history depth on a still frame before adjusting the shadow.

On the stationary back wall, check pixels 940–1289 across and 318–474 down, counting from zero. The mean absolute difference per displayed RGB channel must stay within 0.75 codes between horizontal neighbours at slide tick 5 and 1.75 codes between matching pixels in path frames 2 and 3. Both checks in `room.json` must reject an alternating ±4 code checkerboard added to the measured frame in memory. The saved images stay unchanged.

Before the first room image, the kit draws a non-shadow-casting emitter with two triangles, then 204,800, then two again. The mesh budget must cause `diffuseLimited()` to switch from false to true and back. The shared technique must stay active throughout.

The [synthetic room](indirect-room.hpp) is built from primitives at the same positions, sizes, colours and emitter radiance as the [Blender room](../light-room/room.json). Its two grading cameras are the front and doorway. The [reference sampler](indirect-reference.mjs) reads linear RGB from [Cycles](../light-room/room.py) before display encoding. To reproduce the frozen [sample file](indirect-room.bin), render the 1920 × 1080 reference set into `out/room` as described in the [example](../light-room/reference/README.md), then run from the project root with Node 24.

```sh
node --input-type=module -e "import {roomSamples} from './examples/kit-check/indirect-reference.mjs';import {writeFileSync} from 'node:fs';writeFileSync('out/room/samples.bin',roomSamples('out/room'))"
```

Each sample is the mean of a 6 × 6 pixel tile. Each consecutive 12-byte record is RGB in little-endian float32. The source order is front, moved block, moved light, doorway, removed wall. Their tile coordinates come from `roomRegions()` in the reference sampler. The wall region lies on the shadowed floor past the 6 cm partition. The rear region includes floor lit through the doorway. Reference noise can vary between Cycles builds, so use the committed bytes for all comparisons.

The [sequence](indirect-images.hpp) and [grader](indirect-images.mjs) cover the [frozen image limits](../../docs/engineering/indirect-light-plan.md#frozen-fixtures-and-image-gates). In each capture directory, `room.txt` records the active technique per image. The grader writes `room.json` with values, limits, negative controls and both edit histories. Shared, automatic and enhanced each run the full sequence. Low has a front-view presence check. A fallback must match the shared front view exactly.

- Grade the first light segment to the mesh panel plus all diffuse returns against Cycles combined. The panel is the only light. Use fixed gain 1 with `Measurement::exposed`, repeat each motion once per colour channel and exclude the visible emitter in the whole-frame settle test. A switch on a lit view includes an invalid sample-count edit and the next valid frame.
- The front camera moves 0.15 m sideways and back in 20 steps. Reproject the strip points to the nearest pixel each step. The still sequence captures 30 frames after 60 held frames. The motion gates use display codes, while the changes after moving the light or block use linear RGB on the 372 floor samples visible in both poses.
- `room-shared-merged-0.png` groups the same partition triangles into one indexed draw. Compare its mean linear red on the rear floor at x = 142–178, y = 89–96 with the three-draw doorway. Reject a difference above 10%. The sealed shutter must fail. Check the wall and rear regions separately against Cycles red, keeping the 2% excess limit relative to floor red. Removing the partition must fail both.
- **Short block mask.** A ray against the [source boxes](../light-room/room.json) shows that four of 392 frozen samples hit the floor at contact. These are row 150 at x = 215, 217, 219 and 221, counting from zero. The first is 9 mm beyond the face. The other 388 hit the short block. The test retains **all 392**. In the first Windows run the automatic path's peak error was 110.32% at (215, 150), above 100%. On just the 388 face samples the peak was 28.48%. That narrower figure helps locate the fault and cannot pass the test.

**Specks.** Ten frames after the short block jumps, at most 0.5% of the pixels may be more than a quarter away from the settled light, for `probes` and `traced`.

**Closed house.** `room-probes-house` and `room-traced-house` look into a corner of a house with walls of 10 cm, closed on every side, in sun and sky. At most 1% of the pixels may be brighter than 4 codes. The remaining bright pixels in the reference run come from the sun along a seam.

Turn off the sun and keep the sky at unit intensity to isolate probe coverage. After 60 draws the brightest RGB channel in `room-probes-house-sky-every` and `room-probes-house-sky-points` must be at most one code. The latter enables shadow pages to exercise light points even at this small size on Windows. The same view with probes off (`room-off-house-sky`) must exceed four codes on more than 10% of pixels. A completely black test run fails.

**Camera cuts between sealed rooms.** Each `room-probes-cut-` run starts with a fresh pipeline in the only lit room. At tick 1 the camera cuts 768 m along X (1024 probe cells) or 780 m for the control. It stays there for tick 2 and returns to the lit room at tick 3. Both runs read probes at every pixel at 320 x 180 with one sample, no jitter and no ambient occlusion. On the central 16 x 16 floor patch, mean exposed green must reach 0.01 at startup and again at tick 5. At both destination ticks the mean must stay at or below 0.0001 and the peak at or below 0.001. Substituting tick 2 for tick 5 must fail the recovery check.

**Disabling probes on a live view.** The slide ends with `room-off-mode`, `room-off-strength` and `room-off-geometry`, each followed by a `room-traced-restart-` shot. The first selects off at full strength. The second keeps probes selected at zero strength. The third excludes all draws from bounce lighting while leaving them visible. The exposed floor must go dark, then light again after each restart. The player also checks that high screen-space contact replaces tracing on each off frame and that probe reads stop immediately. Run the entire sequence without changing the order.

**Repeat a partial group.** The two `room-traced-tile` shots use fresh fields at 960 × 540. The last row of groups spans seven of its eight rows of light points. Require a lit frame and an exact repeat across all three colour channels.

**Rays from light points.** The pair `room-traced-large-` draws the front at 1280 × 720 with [traced contact](../../docs/ambient-occlusion.md#contact-shadows-for-probes), once with a ray at every pixel and once from light points. At most 1% of the pixels may differ by more than 4 codes. The small views must trace at every pixel.

**Light points.** The `room-probes-1x-` and `room-probes-4x-` pairs draw the front, the doorway and the yard with settled probes, once read at every pixel and once at [light points](../../docs/indirect-light.md#light-a-level-with-probes), with one and four samples. At most 1% of the pixels may differ by more than 4 steps. The same view without probes must fail that. In the browser the check also stops if `Pipeline::lightPoints()` reports the wrong one.

The supplemental cases are **observational**. Their existing presence checks catch a missing contribution, and `room.json` reports the peak SDR code difference against the same view with diffuse off. Compare `room-shared-closed.png` with `room-off-closed.png` for the room with a front wall, seen from inside. In `sealed` the second room should be dark. The `window` control opens the shutter above a 90 cm sill in the same 6 cm partition. The `yard` pair places a sphere under a sunlit overhang. Repeat with `room-automatic-` and `room-enhanced-`. These cases have no separate Cycles error thresholds.

### Time the room

Configure Windows with `-DKIT_CHECK_COST=ON`. Use a Release build and run each command separately on an idle RTX 4090, without the debug layer. The browser test requires Chromium hardware WebGPU with `timestamp-query`. If unavailable, record timing as unsupported. Check the browser's GPU records in the probe log. The first run stopped before measurement because Chromium listed two NVIDIA entries. Repeated entries must identify the same device ID, model and driver. A second model or software adapter fails the check. Keep the old samples and retry in a new directory.

```sh
out/kit-check/player/kit-check.exe out/cost-win --indirect-cost
node examples/kit-check/check.mjs --indirect-cost out/cost-win
node examples/kit-check/check.mjs --indirect-cost --web out/kit-check-web/player out/cost-web
```

[Cost::draw](indirect-room.hpp) drives both players at 1920 × 1080 with the [frozen High settings](../../docs/engineering/indirect-light-plan.md#frozen-performance-gates). Check the tick 60 still and moving probes against off before reading the trials. The moving replay translates the panel and short block together over a 120-frame cosine cycle. Off runs first, followed by shared, automatic, low and enhanced. Later creations can use driver caches.

On Windows `firstMs` includes room and pipeline construction through completion of frame zero. In Chromium, tick `0xffffffff` prepares the pipeline during loading and tick zero draws with it. The probe reports preparation (`prepareMs`), time to complete the first draw from that prepared state (`firstMs`, limit 1 s) and their sum (`totalMs`). These exclude process startup, browser launch and downloads. Check a fresh process separately for cold startup.

Each variant has three trials with 60 warmup and 360 timed frames. Trial two reverses the order. The extra moving trials halve and double `diffuseSamples` around eight. `room.jsonl` holds the probes and raw times. [The grader](indirect-cost.mjs) writes `timing.json`. Arrays give median, p95, p99 and maximum in milliseconds. Subtract the off statistic of the same trial and motion. The single-frame spread is maximum minus median on the active path.

CPU time ends on return from draw. Windows waits for the benchmark query after submission. WebGPU brackets submitted commands with timestamped passes and maps one query buffer after playback. Queue writes before submission and browser presentation are outside that GPU interval. The browser waits every six frames outside the CPU interval. No colour readbacks run during either timing loop.

`addedBytes` is the peak `Pipeline::diffuseBytes()` working set. `allocationDelta` on Windows is the delta of peak local process usage reported through DXGI. In Chromium it is the difference of cumulative buffer creation sizes, excluding textures and opaque driver costs. The first Windows automatic run used 2,044,944 explicit bytes but added 118,255,616 process bytes. The original grader displayed both and gated only the first. It now rejects **either** over the original memory cap. Preserve the old logs and grade the same captures again. These measurements cover the room only.

The same commands finish with an untimed memory check. A tiled floor, wall and emitter use 63 independent meshes and 106,528 indexed triangles. This matches the target level's mesh and triangle counts only. There are no imported materials, textures or game objects. Compare the same two memory measures against off over six frames, three trials with reversed order on the second. The limits are 128 MB for surface visibility and 256 MB for ray tracing, using decimal MB and the actual technique. Splitting two tiles keeps the same triangle count at 65 draws. All five modes must still draw. An enabled mode must report active lighting and a nonzero working set.

Inspect `scale.jsonl` for raw samples and `scale.json` for deltas. This grader requires fresh five-mode captures and the scale log. A surface fallback measures only the surface path.

### Supplied panels

[Indirect light](../../docs/indirect-light.md) uses [these fixtures](indirect.hpp) and an independent [double-precision reference](indirect-reference.mjs). The [checks](indirect.mjs) compare paired linear measurements, track fixed floor receivers over a half turn and inspect the whole frame for noise and trails. A missing divider, old light, swapped colour or absent return must fail its control. Compare the same temporal target alone and alongside a different target in one present. Direct window draws would reset the target. Before the first capture the kit tests the grid-4 boundary with one reflector and 15 blockers, rejects a sixteenth blocker, retries at grid 3, checks zero strength and rejects simple fog.

The colour check covers 420 floor samples at 0.02–0.98 m from the sunlit wall. The grader also reports the original mid strip and the near-contact deficit. For the turn it projects each fixed point into each frame, then grades the worst single-channel step between nearest pixels. The mid strip plus centre remains gated at 4 codes. The [full strip failed at contact](../../docs/progress.md#bound-indirect-light-work) at 64 codes in frame 3 against 4. Only that supplied-panel assertion is retired. The log still prints its current measurement, original failure, limit and missing-light control. Inspect `turn2.png`, `turn3.png` and [the 4× view](../../docs/indirect-sun-4x.png) of `sun-view.png` (D3D12, grid 4, each source pixel repeated 4 × 4).

To migrate, draw the emitters and walls as scene geometry, enable `Quality::diffuseGrid`, remove `Quality::indirectSurfaces` and the `setIndirectSurfaces` calls, then set `Effects::diffuseLight` to `gpu::DiffuseLight::shared` with `Effects::indirect = 1`. Recheck contact on the actual geometry under the room gates above.

For indicative Windows timestamps configure with `-DKIT_CHECK_COST=ON` and run `kit-check.exe --indirect-cost`. It times the off and one-wall controls and 8, 4 and 2 down-facing panels at grids 2, 4 and 8. The 32-panel rows must report refusal naming `Effects::indirectGrid` at each grid. See [the uncapped cost and work limit](../../docs/indirect-light.md#cost-and-limits).

The final 12 of 231 images check [reflections](../../docs/reflections.md) on the same floor at roughness 0.08. Each of `gloss1-` and `gloss4-` has six frames in order — both strengths zero, bounce only, reflection only, both, both without a wall proxy, and both with a cut every frame. In the 17 × 9 patch centred at (128, 72) the diffuse and reflected terms must add at least 30 and 1 red codes respectively, each with the other on and off. Removing the proxy must lose the diffuse gain. Cutting history must lose the reflected gain.

## Other checks

The WebGPU exposure check also exercises a final panel that changes the viewport and scissor. It rejects the middle call, retries, then draws without the panel. The HUD must match the initial picture until the check hides it. If the adapter supports timestamp queries, the profiler must report both accepted panel frames and leave the rejected frame unmeasured. A second part poses a skinned shape in a render target, refuses the window and moves the shape again. The next target must match a picture that never saw a refusal.

The exposure run includes 30 two-target presents followed by 30 loading screens. Chromium simulates a change in display capability at each boundary and checks the output on every frame. It also checks refusal and recovery for a fog grid 64 bytes over a 128 MiB binding when that limit applies. The fog run compares a restored medium after one empty frame with a fresh view and a continuous-history control.

A test host for [surface shaders](../../docs/shaders.md) and [HUD text](../../docs/text.md). It draws simple shapes, reads the frames back and compares them. It is not a game.

```sh
cmake -S examples/kit-check -B out/kit-check -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/kit-check
out/kit-check/player/kit-check.exe out/kit-check/shots --debug
node examples/kit-check/check.mjs out/kit-check/shots
```

Run these in a Visual Studio x64 developer shell with `slangc` on PATH. The output folder must be new. `--debug` turns on the Direct3D debug layer.

For WebGPU configure with `emcmake`, set `PLAYWRIGHT_PATH` to a Playwright package and run `node examples/kit-check/check.mjs --web out/kit-check-web/player out/kit-check-web/shots`.

`kit-check <new folder> --lobes [--debug]` and `node examples/kit-check/check.mjs --lobes <folder>` check [material lobes](../../docs/surfaces.md#glass-cloth-and-brushed-metal). A row of spheres per lobe (stock, sheen, anisotropy, specular, thin glass, volume glass, every lobe) must match a CPU evaluation of the same lighting with `raysynapse/render/lobes.hpp` within 3 SDR codes on average per sphere, and within 0.5 codes, at 1× and 4× samples, with shadow pages and sun cascades, into a render target, with the output pass, blended, with alpha cutouts, with a host shader loaded, with a 1 × 8 map for each lobe that changes halfway down every sphere (texels near the change are skipped), with automatic exposure held at gains of 0.5 and 2 on a first frame whose pre-exposure is the inverse gain, with HDR output at a headroom of 1 (which shows the SDR picture), and after the view is drawn with the bloom pyramid at two thirds of its size, at full size, with HDR on and with HDR off. The comparison skips grazing views (N·V below 0.3) and the band where the sun crosses the terminator (N·L from −0.05 to 0.2), so the sheen terminator softening is checked on the CPU only. A grey furnace must stay within 1.02 of the background. A glass slab must displace the lines behind it within 2 px of Snell's law and tint within 5% of Beer–Lambert. A thick glass globe must match its CPU mirror of the bounded screen offset within 3 codes, and keep the unrefracted pixel where its lookup lands on a nearer post. On a lit floor the shadow of each caster must be within 0.1 of `1 − transmission × (1 − metallic)` with the sun map, shadow pages and sun cascades, and full with lobes off. A lobed sphere with a moving host shader must draw the same bytes as without its lobes, and a glass pane in front of it must show its moved outline within 1 px. Each check has a control that must fail: the row with lobes off, a glowing sphere in the furnace, the slab without refraction and without absorption, the globe without the bound and seeing the post, shadows of glass as opaque and as absent, the host sphere drawn with stock lobes, the surface not moved, the transmission and specular maps and the two colour maps bound the wrong way round, the direction map with green flipped, and glass without the exposure gain at both gains. The GPU skinning steps pose the starter robot on a Stage on the GPU, packed from `examples/starter/template/models/robot.glb` at build time. The robot stands beside a sheen sphere, an anisotropic sphere and a clear pane. With lobes on it must stay within 1 code of the frame with lobes off, and through the pane within 2 codes of the frame without it. Its body is then given transmission 1 and its trim sheen, and must match a static copy posed on the CPU within 2 codes at three poses and once at 4× with cascades. Seen from above, the glass body must cast no shadow and the sheen trim a full one on the sun map, pages and cascades. The live skin leaves `Effects::packedMotion` unset to check inference. The static CPU copy explicitly sets it to false. Over 30 frames of the walk with colour history, the lobed parts may show at most 10% more pixels with a second difference over 8 codes than with lobes off. The controls are a tinted pane, another pose and the moved shadow. Ray tracing, sample cutouts, joint filtering and the forward Device must be refused naming `Quality::lobes`. In the browser use `--lobes --web <player folder> <new folder> <native folder>`. `kit-check <new folder> --lobes --part 2/4` draws the second of four parts, or of up to eight. The check needs the files of all parts in one folder.

The same command checks [clear coats](../../docs/surfaces.md#car-paint-and-lacquer), and `--coats` runs them alone. Seven coated spheres stand in a row: one whose coat follows the base, then smooth coats over a rough, a bumpy metal, a bumpy mapped, a brushed, a cloth and a glass base. Each must stay within 0.5 codes of the CPU model on average, with the sun map, shadow pages, cascades, four samples and a far lamp. White ones in an even room may reach 1.02 of its light. With screen reflections, a smooth coat over a black, rough, bumpy base must stay within 0.5 codes of a polished black sphere, with and without an environment. Where a bumpy surface turns away from the sun, the coat may not show more light through the shadow map than the same sphere without a coat. The controls that must fail are the model without a coat, with a coat that follows the base, with a coat on the bumps and without the maps, the strength and roughness maps swapped, a tilted coat in the mirror, and no reflections. `coat-limited` adds sheen maps of two sizes. A browser and Vulkan then have no room for the coat maps, draw the coat evenly and must say so. Add `--vulkan` after `--lobes` or `--coats` to check pictures of the Vulkan player. `coat-facing` shows flat cards of the same materials, of skin and of hair, with normals that all point at the camera. Two neighbouring pixels may differ by 3 codes, on hair under the sun too.

`kit-check <new folder> --scatter [--debug]` and `node examples/kit-check/check.mjs --scatter <folder>` run the part of `--lobes` that checks [light under skin](../../docs/skin.md). Flat panels with a known answer stand in a row: evenly lit, thin and lit from behind, with a step of light, with a map and with a lit strip narrower than the glow. With the blur each must stay within 0.5 to 1 SDR codes of exact diffusion on average and keep its light within 2%, at 1× and 4× samples, with every kind of shadow map, below fog, behind glass, into a render target and after an edit or a new size. Without the blur each must match the reference that has none, and the pipeline must say which of the two it drew. Pixels without skin may not change. A strap 8 mm wide shades a curved body of cloth, of skin and of a plain material. Along 3 mm its shadow may change its width by 1.5 mm at most. A body in `Scene::deform` must hold the limit without a lobe, also with [contact shadows](../../docs/contact-shadows.md). The plain body is the control and must miss it. So must a step without a blur, with half as much distance again and with two channels of the map swapped.

`kit-check <new folder> --eyes [--debug]` and `node examples/kit-check/check.mjs --eyes <folder>` run the part of `--lobes` that checks [eyes](../../docs/eyes.md). Five eyes with a cornea and a painted one stand in a row of views: plain, turned, mirrored, with a mirrored texture, and with a wide pupil and a normal map. Every eye must stay within 1 SDR code on average of a CPU copy of the same light, and 99 of 100 values within 6, with the single sun map, shadow pages, cascades, a lamp and a spotlight, at 1× and 4× samples, in even light and after a scene edit. Without lobes they must match the stock surface. Under a board that shades half of each eye the limit is 2 codes. The controls that must fail are an eye without a cornea, a mirrored texture and one shadow for both cornea and iris.

`kit-check <new folder> --hair [--debug]` and `node examples/kit-check/check.mjs --hair <folder>` run the part of `--lobes` that checks [hair](../../docs/hair.md). Five balls of hair and a smooth one stand in a row of views: plain, turned, mirrored, wound against its normals, and with maps for the direction of the strands and for occlusion. A single card with no hair in front of it stands beside them. Each must stay within 3 SDR codes on average of a CPU copy of the same light, with the single sun map, shadow pages, cascades, a lamp, a point light and a spotlight, at 1× and 4× samples, from the front and from behind, in even light and after a material change. Without lobes they must match a brushed stock surface. The controls that must fail are light that hair does not weaken, strands a quarter turn away, a missing occlusion map and no hair at all. Two more pictures show cards almost edge-on below a bright sky and below a lamp. The inner side of a card must stay within 4 codes of its outer side under the sky and keep half of the lamp's light. A card whose normals are turned over must stay dark.

`kit-check <new folder> --lobe-shade [--debug]` and `node examples/kit-check/check.mjs --lobe-shade <folder>` run the part of `--lobes` that checks [ambient occlusion](../../docs/ambient-occlusion.md) on lobed surfaces. Balls of paint, hair, cloth, skin and an eye stand on a floor under even light. Each must darken like the stock ball in its place, within 1 SDR code on average and 3 at any pixel, at every pixel and at light points. Balls whose lobes change nothing, stock surfaces beside lobed ones and a blended card behind a glass pane must stay within 1 code of a frame without them, also with holes, at 4× samples, and in probe light with and without traced contact. The run fails if a lobed surface sends the view back from its light points to every pixel, or if the shade, the probes, the rays, the pane or the holes do not show.

`kit-check <new folder> --exposure [--debug]` and `node examples/kit-check/check.mjs --exposure <folder>` check [automatic exposure](../../docs/exposure.md) and [HDR output](../../docs/hdr-display.md) against CPU references. The temporal steps capture every frame: jittered history while the exposure adapts must end within 1 code RMS of a fresh run at the final gain, and so must every frame after a switch from automatic to manual and after turning on HDR in manual. It also checks bloom while adapting (within 1.5 codes RMS and 4 codes per pixel of a fixed exposure at the same gain), a render target's own exposure and a target swap, 4× samples, the atmosphere and that ray tracing is refused by name. In the browser use `--exposure --web <player folder> <new folder>`. `node examples/kit-check/check.mjs --agree <folder> <folder>` requires the two backends' readings to agree within 0.05 EV.

`kit-check <new folder> --bloom [--debug]` and `node examples/kit-check/check.mjs --bloom <folder>` check the [bloom pyramid](../../docs/finish.md#bloom-pyramid). A one-pixel emitter on black moves right by 1/8 pixel a frame for 32 frames, with no bloom, the local filter and the pyramid, at 1× and 4×, with and without the atmosphere, through manual and automatic exposure, HDR output and a render target. Each pyramid pan must keep its halo energy within 3% of its mean at every phase, leave black 400 pixels away at code 0 and show a halo. A flat card must stay within 1 code, automatic exposure must meter the same gain with and without the pyramid, and reserving the pyramid must leave the local and off frames byte for byte as without it. Squares of 0.375, 0.5, 0.75 and 2 pixels and a sphere drawn with `render::filterEmissiveSphere` are reported without a limit: the small squares pulse because the raster misses them. A pan that switches the `Quality::alternateRaster` profiles from 1× to 4× and back must keep the same 3% limit. After a pyramid frame, the local filter, a resize and a resize back, the next pyramid frame must equal a fresh pyramid's byte for byte. With the sun in view no lit pixel may turn black. Pictures with `Finish::sharpen` at 0.5 and 1 must follow the published formula within 4 codes, 99.9% of pixels within 2, through manual and automatic exposure and a render target, and a flat card must stay within 1 code. The refused combinations must throw naming both settings, and measurement at `bloom = 0` must be accepted. The halo is judged against its own mean: absolute energy is gated by the [finish probe](../../docs/engineering/finish-oracle.md#schema-3-the-bloom-pyramid). In the browser use `--bloom --web <player folder> <new folder>`.

`kit-check <new folder> --focus [--debug]` and `node examples/kit-check/check.mjs --focus <folder>` check the [layered focus blur](../../docs/game-optics.md), from [focus.hpp](focus.hpp) and [focus.mjs](focus.mjs). A small lamp behind and in front of the sharp distance must become a disc of the calculated radius with its own light, also while it moves by quarter pixels. A sharp card before a blurred wall may not change or stain the wall. A blurred card before a sharp wall must thin outwards evenly. A slanted near edge that is only just out of focus may not be rough. One and four samples, temporal views at native size and 67%, automatic exposure, a render target and a resize take part, and a frame without blur must equal one without the feature. In the browser use `--focus --web <player folder> <new folder>`.

`kit-check <new folder> --occlusion [--debug]` and `node examples/kit-check/check.mjs --occlusion <folder>` check [ambient occlusion](../../docs/ambient-occlusion.md) with grey surfaces lit by ambient light alone, from [occlusion.hpp](occlusion.hpp) and [occlusion.mjs](occlusion.mjs). An open floor seen from 90° down to 5° must stay at 0.99 or above. A wall meeting the floor, in perspective, orthographic and at 4×, must be within 0.05 of the CPU reference on average and darken toward the crease. The far wall beside a thin post may not darken by more than 2 codes, and with sky and bounce light at zero the image must not change at all. A still view may not vary by more than 1 code a pixel over 120 frames, and a pan with a sideways move or a rolling ball may not end more than 2 codes darker than the same frame held still. Each of these runs twice: with history, and with the renderer restarting motion every frame as a game whose `Effects::center` follows the player does. The ball also rolls under the panning camera, with history. A cut (a teleport, a turn, `ViewInput::cut`, `Pipeline::reset()`, a resize or a render target's first frame) must draw that frame without occlusion and the next with it. With sky and bounce light at zero, the image must not change at 4× or with a local light either. At 4× the pixels at a ball's lower rim may not be lighter than both the ball and the floor beside them. A box moved by its vertex function and a stalk bent by the pipeline must be occluded like the same shape placed there, and unlike the shape where it was. The atmosphere, sun cascades, volumetric fog, a render target, a surface shader, 4× and the low and high tiers must each darken the crease, and the twelve unsupported combinations, including the terrain layer program, must throw naming both settings. In the browser use `--occlusion --web <player folder> <new folder>`. The steps look at every pixel. Most run a second time at [light points](../../docs/engineering/how-it-works.md#shade-at-light-points), and the check stops if the wrong technique drew. At light points a cut must show the shade at once. The frozen limits not met at every pixel are the still view (1 pixel), the pan and the rolling ball, each in both runs, and the ball rolling under the panning camera. At light points the same four have far smaller records of their own. See the [parked issues](../../docs/roadmap.md#parked-issues).

The check passes when all of these hold with the sun map, with shadow pages and with [sun cascades](../../docs/sun-shadows.md).

- A fully dissolved object matches a hidden one, shadow included.
- A shader that is loaded but not selected matches the stock surface.
- Toon and dissolve change the image.
- Holes cut through `s.alpha` and the material cutoff match holes cut with `discard`, shadow included.
- A surface cut along noise, as hair is, shows the floor through every gap and never the clear colour.
- The same text gives identical pixels through `Pipeline::setHud`, `Pipeline::present` and `Device::present`, also after new characters arrive and after the sheet overflows.

## Moving surfaces

[wave.slang](wave.slang) moves a strip with a travelling sine through `materialVertex`. [vertex.hpp](vertex.hpp) draws it in five modes: the sun map, shadow pages, 4 samples, a GPU-skinned bar, and shadow pages with `Quality::movingShadows`. [vertex.mjs](vertex.mjs) compares every frame with the analytic shape that kit-check writes to `vertex.jsonl`. These must hold on both backends.

- The silhouette lies within 1 pixel of the curve, also in a display target and the layer view. The unmoved strip fails the same test.
- The shadow edges on the ground lie within 2 texels of the moved strip's shadow. With shadow pages a texel is the finest page's. The unmoved strip's shadow fails.
- A plate whose rest bounds lie outside the view is drawn when `Material::displacement` covers the move, and culled without it. Three copies under node scales of 0.1, 10 and (0.5, 2, 1) declare the same move in mesh units and are drawn the same.
- A plate dropped from above the sun box casts its shadow when the move is declared, also under a node scale of 10. A plate dropped over ground 24 m from the origin, under a low sun, casts its shadow only when declared, with the sun map and under the shadow page tile that covers that ground. With shadow pages near the origin, an undeclared drop can still cast from a page its rest bounds reach. That is the documented failure of an under-declared reach.
- With shadow pages, a wave whose time does not change redraws no page. When it moves, only the pages its padded bounds touch redraw: 4 of 10 with the camera 24 m away.
- After 60 temporal frames at a constant speed, the image differs from a single-sample frame at the same time by at most 2 codes away from edges. The velocity view is nonzero on the strip and zero on the ground.
- In a front view the velocity on the strip matches the analytic vertical speed within 0.25 px, and the horizontal velocity is zero. After 60 jittered temporal frames in front of a wall, pixels more than 1.5 px outside the analytic strip, edges included, match the wall within 2 codes. The sky keeps no history, so the wall is needed.
- The vertex function moves the skinned bar after its pose.
- A plate that slides past a wall ends with the same picture as one drawn there at once, to the byte. With `Quality::movingShadows` its pages take the plate alone, and the wall and the ground stay.
- The debug box of an under-declared reach lies at that reach, within 3 pixels, and the crests leave it.

The frames from before the moving shader existed must stay byte-identical. Compare them with a build of the previous commit.

## Sun cascades over a long ground

The same run draws a 480 m ground with four 2 × 10 × 2 m posts 2, 10, 40 and 120 m away and a 160 m beam, under a sun 35° up, with four cascades of 1024 out to 160 m. [reach.mjs](reach.mjs) re-fits the cascades from the camera to know which one shades each point, then checks at 4K:

- every post's shadow is at least 30% darker than the lit ground beside it, through the window, a render target, four samples and an orthographic camera,
- the shadow edge of the 2 m post is at most 4 cm from 10% to 90%,
- a dissolved post or beam leaves the same image as a hidden one, in every cascade,
- turning 90° in 120 steps from 30 m up, walking 20 m in 120 steps from 8 m up, and turning 90° and walking 20 m at a player's 1.7 m eye height, no shadow edge moves more than a texel of its cascade between frames and no point away from an edge changes from lit to shadowed. Each sequence has 64 edge points on the shadows it faces, and at least 48 must be read in two frames running. A point is read by averaging the pixels within 5 m along its edge into half-texel bins across it, so it needs at least 4 pixels in each bin and pixels in 8 texel-wide stretches along the edge. The output counts the points read and gives the reason for each one dropped,
- along the beam's shadow and the lit ground beside it, facing across the sun and twice facing away from it, no step in a blend band between cascades exceeds 2 colour codes,
- a cut to another place matches a new pipeline that never saw the first view.

The thresholds are fixed. A failure names the frame, the point and its cascade.


## Shadows on curved ground

The default run and its check include this step. `kit-check <new folder> --receiver [--debug]` and `node examples/kit-check/check.mjs --receiver <folder>` run it alone. It looks for dark specks on curved ground lit by a low sun. In the browser use `--receiver --web <player folder> <new folder>`. [receiver.hpp](receiver.hpp) builds the scenes and [receiver.mjs](receiver.mjs) traces every pixel against the same triangles, so it knows which ground is lit without reading the renderer.

The ground is a corrugated sheet (241 × 241 vertices, 0.5 m apart, height `3 sin(0.175 column) cos(0.125 row)`) and a saddle (`0.15 x z` over ±20 m). The sun is 5°, 11°, 25° and 60° up. Each view is drawn again after ten 10 cm camera steps. All of this runs with four sun cascades, with nested sun pages and with the single sun map, using the soft, compact and hard page filters at 1× and 4×. Two more settings add [contact shadows](../../docs/contact-shadows.md) to the soft cascades and have the same limits. Where they are reserved but off, and on Direct3D 12 without shadow pages, the picture must stay the same to the byte and the pipeline must say that it drew none. A build with `-DKIT_CHECK_SKY=ON` draws the views for specks twice more at 4×, under an [open sky](../../docs/open-sky.md) and over wet ground, which have camera programs of their own.

- **Panels.** Eight panels lie 0° to 8° off the rays of a sun 60° up, with vertex normals that lean toward it, 10 m under a lid. No pixel of them may see more than 2% of the sun. The same panels without the lid show how much they shade themselves, without a limit.
- **Specks.** A speck is a pixel of lit ground that is darker than the median of its 3 × 3 neighbourhood by more than 6 codes, when the same view without shadows is not darker there. Pixels within 4 px of a true shadow edge, the sky, a box, the edge of the fixture or a silhouette do not count. The count with silhouettes included is printed beside it. The quality limit is 0 in every view and every step, with cascades and with pages. It is not met yet, so the check prints `limit of 0 specks not met` with the count and does not fail. What fails the run is a **regression bound**: sun cascades may not exceed 22 specks at 1× and 12 at 4× over all 88 views for each filter. That is about twice what they draw today. The shaders before 20 December 2026 drew about 10,570, so a return to the old comparison fails loudly. The sun map is reported without a limit.
- **Contact.** A 5 cm cube stands on a flat plane and on the sheet. The sun is 11° and 60° up, as a point with no penumbra. The shadow must start within 1 texel of the cube. No pixel more than 1 texel from its sides and 2 texels from its far end may be lit.
- **Leaks.** A wall 2 cm thick and 3 m tall must leave no lit pixel more than 2 texels inside its shadow.
- **Thin casters.** A post 2 cm square and 2 m tall must keep a continuous shadow wherever a pixel is at most half the post's width.

**What it finds today.** These are the counts over all 88 views, compared with the shaders before 20 December 2026:

| Shadow | Before | Today |
|---|---|---|
| Soft cascades, 1× | 10,567 | 6 |
| Soft cascades, 4× | 6,420 | 3 |
| Soft nested pages, 1× | 818,150 | 19,225 |

Contact, leaks, thin casters and the regression bound pass. The 0 limit is reported as not met. The [test log](../../docs/progress.md#specks-on-curved-ground-under-a-low-sun) has the counts and all four trials.

Fog reports improvements and regressions against the record for each backend, occlusion against the record for each card: an RTX 4090 with Direct3D 12 or in the browser, and an Apple M5 in the browser. Other cards use the RTX 4090's. Parked failures keep a nonzero exit. Browser captures carry `backend: "webgpu"` in the measurement JSON. Capture again before grading older untagged browser results, which otherwise use the Windows reference.

## Baked static light

`kit-check <new folder> --baked [--debug]` draws 53 shots of [baked static light](../../docs/baked-light.md) from [baked.hpp](baked.hpp). For clustered shots the browser keeps the pipeline alive across frames while its allocation is pending. A permanent fallback still fails the draw count check. `node examples/kit-check/check.mjs --baked <folder>` compares them with known values through [baked.mjs](baked.mjs). In the browser use `--baked --web <player folder> <new folder>`.

Each white patch on a wall carries a known bounce, sky share and lamp shares, from its vertices, its draw or both. The patches cover stock, metal, lobed and host materials, a host vertex program, a GPU pose and vertices past the end of the stream. The wall repeats with shadow pages, 4× samples, ambient occlusion, the fog programs, a thin mesh and the atmosphere. Lamp shots compare with the sum of single-lamp shots. Six shots let the host material take a part or all of its bounce away. Others check a mirrored floor, an environment, live edits, appended meshes and six refusals.

The wall comes once more with 2,048 triangles a patch and [virtual geometry](../../docs/virtual-geometry.md). Patches with values for their vertices must keep their triangles, and the state must count them. All others must come from clusters, show the same known values and, under lamps, be the picture of every triangle within 1 of 255. One patch gets values during the game and loses them again.

Build with `-DKIT_CHECK_COST=ON` and run `kit-check --baked-cost` for the indicative D3D12 cost.

## Shade under characters

`kit-check <new folder> --shade [--debug]` draws 52 shots of [shade under characters](../../docs/body-shade.md) from [shade.hpp](shade.hpp). `node examples/kit-check/check.mjs --shade <folder>` compares 176 readings with the CPU formulas in [body-shade.hpp](../../raysynapse/render/body-shade.hpp). In the browser use `--shade --web <player folder> <new folder>`.

The shots cover the sky, single lamps, lamps with and without a shadow page, 4× samples, baked light, an environment, ambient occlusion, fog, a glowing panel in probe light with and without traced contact, a mirrored floor, half strength, a body on its own surface, a cleared list, lamps that the page pool refuses and six more refusals. A build with `-DKIT_CHECK_COST=ON` times it with `--shade-cost`.

Nine more shots are the [contact shadows of lamps](../../docs/contact-shadows.md), alone, together with the sun, with 4× samples and with a shorter and a longer `length`. The short ones must leave the end of the shadow lit. Three boxes that no shadow map holds must still darken the floor behind them, on a stock material, one with lobes and a host shader. A bracket right below a lamp must not. Seven further shots pair the sun and one lamp with contact shadows under ordinary and reversed depth: the two display pictures must agree within 2 codes (allowing at most 600 channels, 200 pixels, at the quantized shadow edge), and measured readings verify both sun and lamp contact shadows against the same view with contact shadows off.

`kit-check <new folder> --rays [--debug]` draws [ray-traced shadows](../../docs/ray-traced-shadows.md) from [rays.hpp](rays.hpp), and `node examples/kit-check/check.mjs --rays <folder>` compares them with rays that the processor sends through the same triangles. A box, a turned box, a card with holes and a body that changes its shape stand in a wide sun and under a lamp. Clear glass must throw no shadow and milk glass a full one. One more box arrives in an edit. A thin wire in the shade of a lamp must stay dark, though it writes no depth that rays could start from. A pipeline without the cameras for rays must refuse them with the name of the missing call, and then draw the maps when it is made again without rays. In the browser use `--rays --web <player folder> <new folder>`. No browser can trace, so the same requests must draw the shadow maps byte for byte.

Eighteen more pictures reserve rays beside probe light, baked light, occlusion, reflections, skin, the smaller shadow filters, cut-outs with 4× samples, supplied panels, a second raster profile, a host shader that keeps its lobes and one that looks behind its surface. Each has [camera programs of its own](../../docs/engineering/how-it-works.md#ray-traced-shadows), and all of them must show the shadow of a box. A place that only rays find dark must be dark too. A pane that looks behind itself and one of glass must have the shadow maps half a metre above the floor, as without rays, and the shade of the floor when they lie on it. A game without those programs must be told which call is missing.

## A picture as the sky

`kit-check <new folder> --sky [--debug]` draws 37 shots of [a picture as the sky](../../docs/sky.md) from [sky.hpp](sky.hpp). `node examples/kit-check/check.mjs --sky <folder>` compares 195 readings and 8 pairs of pictures through [baked.mjs](baked.mjs). In the browser use `--sky --web <player folder> <new folder>`.

The picture is a formula of the direction, so each reading has a known value: ahead, across the seam, straight up and down, with 4× samples, with reversed depth, after a quarter turn and in a mirrored floor. A picture of one colour must match a clear colour of the same value at edges, through glass and with the fog programs. A checkered sky must stay sharp in a pan with history, at native size and from 67%. With the motion of the sky left out, those pans differ by 80 to 97 codes where 40 and 60 are allowed. A build with `-DKIT_CHECK_COST=ON` times it with `--sky-cost`.

## HUD shapes

`kit-check <new folder> --hud [--debug]` draws ten shots of [HUD quads](../../docs/display.md#turn-sweep-and-light-up-the-hud) from [hud-check.hpp](hud-check.hpp). `node examples/kit-check/check.mjs --hud <folder>` draws the same quads on the CPU from 256 samples a pixel and compares them in [hud.mjs](hud.mjs). In the browser use `--hud --web <player folder> <new folder>`.

Quads without a style must match within one code. Turned, swept and rounded ones may miss an edge pixel by 16 codes, or 24 where a line is thinner than a pixel, and their total light by 0.5%. A quad with a clip must equal the open one inside it and leave nothing outside. The lines of a grid at a third of its size must each keep their light within 20%. The forward Device and the Pipeline must agree. Hard edges, a turn the wrong way, light that covers and a grid with one level must all fail. `--exposure` reads added light and a turned box in an HDR window.

## Shadows of lamps

`./dev lamps` builds the browser player and opens a page that times the shadows of up to eight lamps at the settings of the starter's Low, Medium and High. It takes about three minutes. Leave the page in front, then copy its text. The first column is the whole frame on the graphics card, the second what the shadows add to the same lamps without them. Rows with contact shadows of lamps, and at Medium those with moving things or eight shadows, strayed by up to 0.05 ms on an RTX 4090, so do not choose a setting for a smaller difference. `node examples/kit-check/check.mjs --lamps --cost <player folder>` prints the same. On Windows a build with `-DKIT_CHECK_COST=ON` does it with `--lamps-cost` and adds what the drawing of the pages takes.

`node examples/kit-check/laptop.mjs` times a laptop in one go: these lamps at the start and at the end, and in between [virtual geometry](../../docs/virtual-geometry.md) against detail levels in three scenes, in both orders. It builds what it needs, looks quickly whether everything works, lets the computer cool down for five minutes and writes `out/laptop/times.txt`, a file to send to somebody. The names of your folders are left out of it. Plug the computer in and leave it alone meanwhile. The first run also takes Chromium and the project's packages from the network, into this checkout. If something fails, the file says what.

## A window beside render targets

`kit-check <new folder> --views [--debug]` draws 126 shots of [a live view in the HUD](../../docs/display.md#show-a-live-view-in-the-hud) from [views.hpp](views.hpp). `node examples/kit-check/check.mjs --views <folder>` compares them in [views.mjs](views.mjs). In the browser use `--views --web <player folder> <new folder>`.

A camera goes round a walking robot for 40 frames, and a second robot turns on a stand that only the target sees. The same frames run without a target, and with one that opens, is held for six frames, goes on and closes. Outside its box the window must be the same to the last bit, with the sun map, four samples and cascades beside a target with shadows and one without, automatic exposure with fog, occlusion, outlines and reflections, both kinds of bounce light, and the settings of the starter's High level. With probes one code in 1,000 pixels is allowed, because two runs of the same window differ that much. A held target must keep its picture, and a target as large as the window must draw what the window draws. A HUD that names a target without a picture or outside the set is refused, the window keeps its picture, and the next good frame is the one that would have come.

A build with `-DKIT_CHECK_COST=ON` times it with `--views-cost`. In the browser use `node examples/kit-check/check.mjs --views --cost <player folder>`.

## Light layers, outlines and cutaways

`kit-check <new folder> --marks [--debug]` draws 108 shots of [light layers](../../docs/many-lights.md#light-only-chosen-objects), [outlines](../../docs/outlines.md) and [cutaways](../../docs/cutaways.md) from [marks.hpp](marks.hpp). `node examples/kit-check/check.mjs --marks <folder>` compares them. In the browser use `--marks --web <player folder> <new folder>`.

Five cards in different layers stand in front of a wall, one with a host shader and one with cloth sheen. A lamp and a sun for some of the layers must light each card exactly as the open one does, or not at all. The check reads 90 places with the sun map, with shadow pages and cascades, and with four samples.

A card half behind another one must have its lines and tints in the right place. A pixel at least 0.75 inside a line may miss its colour by 2 codes, and the picture outside may change by 2, or 6 after temporal reconstruction. With one sample a shape covers whole pixels, so that margin is 1.25. Each straight side must be as wide as asked within 0.3 pixels. The window, an HDR window, a render target, 1 and 4 samples, native size and 67% all pass the same test. The tint of a ball that a shader moves, cuts or gives a sheen must cover the pixels that the ball covers.

A roof hides a floor, and a hole opens in it. Each pixel of the open picture must show the roof or what is behind it, within 2 codes. In ten rings around the middle the share of what is behind must follow the formula within 0.03, or 0.06 after temporal reconstruction. A pane must thin out evenly instead. Nothing outside the hole may change, and the sun's shadow of the roof must stay whole. Stock, host-shaded, pierced, glossy and see-through roofs pass with the sun map, shadow pages, four samples, screen reflections, native size and 67%.

## Virtual geometry

`kit-check <new folder> --clusters [--debug]` draws the shots of [virtual geometry](../../docs/virtual-geometry.md) from [clusters.hpp](clusters.hpp). `node examples/kit-check/check.mjs --clusters <folder>` compares them. In the browser use `--clusters --web <player folder> <new folder>`. [cluster-models.mjs](cluster-models.mjs) makes the models during the build.

Bumpy rings and crowns of 1,500 leaves stand between two and forty metres away. Drawn from clusters they must look as they do with every triangle: near, far, in the wind, while the camera moves, through a [cutaway](../../docs/cutaways.md), as glass in front of smoke, with a `DrawStyle::cutoffScale` for each object, in the frame in which a wall before 96 of them goes away, while three doors open one after the other, and as the camera comes round from the side in eight frames. At most 1% of the blocks of 8 × 8 pixels may differ by more than 2 of 255 and none by more than 16, and never more blocks than with detail levels. Without shadow pages the state must name what is missing and detail levels must draw.

The doors and the way round are drawn three times more, and a browser then [looks for hidden pieces](../../docs/engineering/how-it-works.md#virtual-geometry) in only two of three frames. Each time that begins a frame later, so one of the three pictures comes from a frame without a look. At the doors not one pixel may differ. The way round may differ by 1 of 255, as two runs of it with every look do. While pieces stream, every frame has to look. So does every frame after a cut from a view from above, where nothing hides anything, to a wall that hides it all, and after a turn to such a wall in ten frames. Where nothing behind the wall draws from clusters, the frames in which it comes into view have to look.

One scene starts with nothing that has clusters and gets its models later. D3D12 must draw them from clusters at once. A browser must say that it still compiles and draw detail levels, then change over by itself. After that the picture must be the one of a scene that had the models from the start, shadows included.

Two shots make the list of a shadow too short. The 96 models behind the wall ask for fifty times finer detail. In one of them they join later, in the other the wall moves a little soon after the start. The shadow is then drawn without the models that nobody sees, and once more with all of them when the wall goes away. It may get coarser, and no part of it may be missing.

A board with images of 1,024 texels is drawn from its pack, from a file, from a server that only sends whole files and with every read failing. The first three must be the same within 2 codes in all but 0.1% of the pixels. The last must cover as much of the picture, be blurred in at least 1% of it and name the error.

### A browser without the memory

`check.mjs --refused` takes the place of a browser that has no memory for a buffer of virtual geometry or of [occlusion culling](../../docs/culling.md). It counts the buffers that a shot asks for and draws the shot again for each of them. That one is refused, and then that one and all after it. The shots are a scene that stays, one that 9,000 objects and a new model join while it draws, a walk without virtual geometry, a window that somebody drags to a larger size, one body, and 40 more that come while it moves. Before that three runs of up to 700 frames get no memory at all and count the frames in which the page asks: once, then after 300 frames each, and at once when models join.

Then it refuses the images and buffers of a [fire](../../docs/volumes.md#when-it-fails) behind glass in the same way. After one refusal the fire burns in the reduced version, after two the scene looks as if there was none. The reason names the memory each time.

Last it refuses larger [shadow pages](../../docs/sun-shadows.md). The small ones go on, the picture is the one that they draw and the reason names both sizes. When the game asks again, it gets the large ones. The first pages have nothing in their place, so there the error of the next frame has to name them.

Then it refuses the window its [finer history](../../docs/lighting-motion.md). With the larger pair refused the smaller one has to come, and with both refused the stock resolve draws for 300 frames before the page asks again. The state has to name what draws in each frame. Each frame has to look like that of the run with enough memory.

At the end a [render target](../../docs/display.md#show-a-live-view-in-the-hud) shows the same bodies in a corner of the window. A larger picture for it is refused, first with its finer history and then without. The earlier picture has to go on, and the corner is black where there was none. A smaller target has to come at once, and the refused one after 300 views. When only the finer history is refused the target has to come without it. Look at the files that start with `target-`.

Then the window gets other sizes, in one step and in 24. Two images can be refused: the small one that shows the scene of the earlier size, and those of the new size. Without the small one the window may be empty until the new size draws, and without both until the page asks again, after 300 views or for another size. No refusal may cause an error. In three runs the answers come 5 to 8 frames late, once when the window already has its first size back. Five runs draw the same frames as a run with enough memory, and each frame that they show has to look like the one there. A white glyph from the HUD has to be in every frame that a window shows. The last run puts a fault into the pass of the HUD while the small image is granted, and the next draw has to name it. Look at the files that start with `window-`.

```sh
node examples/kit-check/check.mjs --refused out/kit-check-web/player out/kit-check-web/bodies-player out/refused
```

All of it takes several minutes. Add `smoke`, `pages`, `window`, `clusters`, `culling` or `bodies` for one kind of shot, or `rests` for the long runs alone.

Any browser error fails the check. Using a refused buffer causes one. Every frame must show the models as the simpler versions do, and none may be coarser. For the growing crowd the run with enough memory must itself stay close to the detail levels in every frame. At the end `reason` must name the memory, unless the picture is the same as without the refusal. A shot that got its memory after all first cuts and draws 64 frames more, so that no colour from before is left. Only one code of difference is allowed, in at most twice as many pixels as differed between runs with enough memory. A run without a refusal follows, and has to look like the first. No size may be asked for more than twice as often as without one. At the end the device goes twice while an answer is on its way. The next frame must then fail, and nothing may wait for ever.

### Animated models

`kit-check-bodies` is a player of its own. It draws models that follow joints from [virtual geometry](../../docs/virtual-geometry.md#animated-models) beside the same frame from every triangle and from [simpler versions](../../docs/lod.md#animated-models-on-a-stage). Build it beside `kit-check`.

```sh
cmake --build out/kit-check --target kit-check-bodies
out/kit-check/bodies-player/kit-check-bodies.exe out/bodies-win --debug
node examples/kit-check/bodies.mjs out/bodies-win
node examples/kit-check/bodies.mjs --web out/kit-check-web/bodies-player out/bodies-web
```

The folder for the pictures must be new. `PLAYWRIGHT_PATH` names Playwright when it is not installed here. [body-models.mjs](body-models.mjs) makes the models during the build: a trunk of eight joints with cut-out leaves, a star with up to eight weights a corner and a stalk with shape keys.

[bodies.mjs](bodies.mjs) says how far each picture is from every triangle and ends with `bodies: passed`. It fails when

- at next to no error a block of 8 × 8 pixels differs by more than 3 of 255
- at one pixel of error, near, far or with 12 bodies, more than 1% of the blocks differ by more than 2, or one by more than 16
- close to a low sun, or on a walk from 1.2 to 8 m, more blocks differ than with simpler versions
- the camera looks away and back, or the detail changes, and the body is not as it should be at once
- a body with too little memory leaves something out
- a model that streams is drawn before its images are there. They come last on purpose
- on Windows a shadow from rays does not follow a new pose in the same frame, or no rays draw
- on Windows the memory for the first pieces of a body comes in one frame, or a view waits longer for them after a cut
- a render target that looks from behind and the window beside it do not both draw as above
- shape keys, a see-through body or missing matrices do not fall back to the same picture, or do not say why
- with [baked light](../../docs/baked-light.md) any of this goes wrong for bodies on a baked ground, the light of a body stays behind while it walks from a dark room into the open, or outlines, cutaways, lobes, a host shader, one that keeps cloth or looks behind its surface, contact shadows, a mirror or a second view change a body more than they change its triangles
- joints that are one frame old go unseen. That is the control.

`LIMIT NOT MET` is not a failure. It names shots in which single pixels differ by more than 3 of 255 at next to no error. [The plan](../../docs/engineering/virtual-characters.md#bodies-in-the-camera) has the numbers and the reason.

To look at a model of your own, import it and give its `.rig` file. Its frames have no limits. The picture then has a row for each shot, with virtual geometry, simpler versions and every triangle from left to right.

```sh
out/kit-check/bodies-player/kit-check-bodies.exe out/hero-win --rig out/hero.rig
node examples/kit-check/bodies.mjs --web out/kit-check-web/bodies-player out/hero-web out/hero.rig
node examples/kit-check/bodies.mjs --beside out/hero-win out/hero.png near far edge
```

`--cost` times groups of bodies at 1920 × 1080 with every triangle, from simpler versions, from virtual geometry and as the renderer chooses: here 12 of them 3 m away and 24 at 20 m. Every way runs twice, the second time in the opposite order. The player for Windows needs `-DKIT_CHECK_COST=ON`. Add `--web` and the folder of the browser player to time a browser, and `--world <folder>` to put them in a town of [dense-scene.mjs](reference/dense-scene.mjs).

```sh
node examples/kit-check/bodies.mjs --cost out/kit-check-cost/bodies-player/kit-check-bodies.exe 12:3,24:20 out/hero.rig
```

## Hidden objects

`kit-check <new folder> --culling [--debug]` draws 128 pictures of a walk with and without [hidden objects](../../docs/culling.md) from [culling.hpp](culling.hpp). `node examples/kit-check/check.mjs --culling <folder>` compares them in pairs. In the browser use `--culling --web <player folder> <new folder>`.

The camera walks through rows of walls with objects behind them, turns fast, cuts to another place and jumps without saying so. A wall vanishes, comes back, and objects leap from behind it. Every picture must be the same byte for byte in all of these: with copies in one draw and with objects sorted front to back, one and four samples, temporal reconstruction, a mirror, [baked light](../../docs/baked-light.md), beside models with virtual geometry and in a render target beside a window that looks elsewhere. On the walk at least a quarter of the tested objects must be hidden, or the pictures prove nothing.

## Edits during play

`kit-check <new folder> --edits [--debug]` draws 48 pictures of a town of 4,000 draws, or 44 in the browser, from [edits.hpp](edits.hpp). `node examples/kit-check/check.mjs --edits <folder>` compares them in pairs. In the browser use `--edits --web <player folder> <new folder>`.

Something small changes in every frame: a place, 100 vertices, the map of a material, one crate that goes and one that comes. Other shots make 15 edits in a frame, edit before the first frame, let the buffers grow between two edits, change an image twice, make 60 large edits without a frame, make edits that must be refused, or on Windows lose the graphics card with an edit under way. Each picture must be the same byte for byte as one from a new pipeline that saw only the result, except with probe light, which does not repeat to the byte. There the mean of all pixels may be 0.05 of 255 apart. Every shot runs with little reserved and with lobes, baked light, ambient occlusion and a render target. Two pairs have probe light, where a wall sinks or loses most of its triangles.

`kit-check --edits-cost` prints what [an edit](../../raysynapse/device/README.md#edit-a-scene-under-its-pipeline) of each kind takes on the processor: the median of 1,000, the longest, and the frame that draws after it. Beside the clock it counts the cycles the thread worked. An edit that is long by the clock and short in work was put aside by Windows, or it waited, for the driver for example. Waits that come back at the same distance are ours. Each edit over 1 ms gets a line that says what it sent and whether a buffer grew. `node examples/kit-check/check.mjs --edits --cost <player folder>` does the same in Chromium.

## Shaders that a Mac refuses

A graphics driver can refuse a shader that every other one takes. Run this on a Mac before a release, and after a change to the shaders of surfaces or of the sky. GitHub has no Mac with such a graphics card. It draws nothing.

```sh
emcmake cmake -S examples/kit-check -B out/kit-sky-web -G Ninja -DCMAKE_BUILD_TYPE=Release -DKIT_CHECK_SKY=ON
cmake --build out/kit-sky-web --target kit-check
node examples/kit-check/compile.mjs out/kit-sky-web/kit-check-shaders
```

It compiles every camera program of the kit check with the open sky and weather in nine versions, two of them whole, and names each one that is refused. When all is well it says so in one line, after about 14 minutes on an M5. A word after the folder, such as `lobes`, chooses programs by their names.

## Closing a renderer in a browser

`node examples/kit-check/memory.mjs <player folder>` opens and closes renderers on six pages of the browser player, ten times each. The buffers and images that are left must take as many bytes after every turn as after the first. Then it closes some while they still draw. The browser must not report an error.

## Techniques that no browser has

`kit-check-techniques` is a small player of its own for the browser. It asks for [ray-traced shadows](../../docs/ray-traced-shadows.md), a ray-traced scene and an upscaler of the graphics driver. A request that may choose has to draw the nearest technique and give the reason. One that insists has to be refused with a reason. The next pipeline then draws the same picture, byte for byte, as if nobody had asked.

```sh
emcmake cmake -S examples/kit-check -B out/kit-check-web -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/kit-check-web --target kit-check-techniques
node examples/kit-check/techniques.mjs out/kit-check-web/techniques-player out/techniques
```

It ends with `techniques: 8 steps, 3 refusals and 6 equal pictures passed`. The upscaler compiles its programs one after another, so the first run in a new browser can take a minute or more.

## A card without memory

`kit-check-refusals` is a player of its own, for Windows only. It stands between the renderer and `CreateCommittedResource` and refuses each piece of memory that a frame asks for: one at a time and then all of them, in the first two frames and in one where bodies, fires, painted pictures, night, another quality of the sky or a storm arrive. It also refuses twice in a row, and while the window grows or shrinks. Once more, a panel of the game fails when everything else has been recorded.

```sh
cmake --build out/kit-check --target kit-check-refusals
out/kit-check/refusals-player/kit-check-refusals.exe out/refusals --debug
```

It fails when one of the next ten frames does not draw, the error does not name what was missing, or the picture differs in any byte from a run without the refusal. Only the next frame under an open sky may have up to eight pixels that are one step of 255 apart, and the line then says so: one or two did in 12 of 804 runs, and nobody has found out why. A frame that did not draw starts the history of the picture and the gas again, so there the other run gives the same frame up before the renderer begins. Ambient occlusion and fog go on from the last picture, and at most 25,000 of the 129,600 pixels of the next one may differ from a run that lost nothing. A render target without its finer history has its targets set again, and a control run does the same. Where a state says that an effect does with less, its picture is not compared. What the renderer gets when it asks again in the same frame counts as given, and the line says so. In the scenes of FSR each use of graphics memory must end at the same size, except the pieces for what a frame loads, which stay for a while. `--only fire` plays one scene, and `--tell` lists what each frame says without judging it.

## A game that does not use a change

Two checks compare this engine with one from before a change, unpacked with `git archive`. A game that does not turn the change on must not pay for it.

```sh
node examples/kit-check/same-programs.mjs <engine before> <new folder> windows web --keep=<folder>
node examples/kit-check/same-start.mjs <web build with the engine before> <web build with this one>
```

The first one compiles every program of the kit check with both engines and compares the texts. It also lists what each player ships more than before. The second one opens the same game built with both engines. It fails when the game loads other files or makes other buffers and images. It prints the bytes of the download, the time to the first picture from a cold start and the time of each part of a frame.

## Bounce light among detailed models

`kit-check <new folder> --dense-light [--debug]` draws [probe light](../../docs/indirect-light.md#light-a-place-full-of-detailed-models) from [dense-light.hpp](dense-light.hpp). `node examples/kit-check/check.mjs --dense-light <folder>` grades it with [dense-light.mjs](dense-light.mjs). In the browser use `--dense-light --web <player folder> <new folder>`.

Two closed rooms share a wall. A ball glows in one of them. Their eleven rough slabs have 64,000 triangles each. Seen from the dark room less than a thousandth of the light may come through, and the lit room must keep within 10% of its brightness with plain boxes. This holds with levels in the scene, levels in the draw style, clusters alone and mirrored copies. Without any simpler version the walls do not fit, and the lamp must go out and report it.

A second pair of rooms has a wall of 480 bricks and 200 small things in the dark one. A third scene is a floor of 768 slabs with a glowing panel above it, seen from 18 m with 160 small things beside the camera. With 1,024 draws both must keep within 10% of plain boxes and report nothing left out. With 128 they must report it, and the floor must stay dark.

The last shots turn `DrawStyle::bounces` off with probes, the surface grid and DXR. A wall must then let light through and still be lit, and a lamp must give no light. The room beside the bricks must fit into 512 draws without its small things and keep its light within 1%. With traced contact shadows less than 0.2% of the lit room may be black.

Build with `-DKIT_CHECK_COST=ON` and run `kit-check --dense-light-cost` for the time of the probes and of a whole draw on the processor at 1920 × 1080 on Direct3D 12. It prints one row for each scene and size.

## Smooth edges behind glass

`kit-check <new folder> --panes [--debug]` draws 22 shots from [panes.hpp](panes.hpp). `node examples/kit-check/check.mjs --panes <folder>` compares 13 pairs of them. In the browser use `--panes --web <player folder> <new folder>`.

Slanted bars stand behind a pane that passes half of the light. At twice the exposure the picture must match the one without the pane, still and in a pan, with the original filter, native and 67% reconstruction and four samples, for stock, host and lobed panes. A see-through card and a filtered lamp cross the view and must leave no trail. A polished wall whose opacity reads 254 of 255 must not show the reflection traced for the glass in front of it.

## Painted pictures

`kit-check <new folder> --painted [--debug]` draws 26 shots of [pictures that the game paints](../../docs/painted-pictures.md) from [painted.hpp](painted.hpp). `node examples/kit-check/check.mjs --painted <folder>` compares 14 pairs of them and reads seven refusals. In the browser use `--painted --web <player folder> <new folder>`.

A surface shader reads two pictures that arrive a piece in each frame, or works out the same texels by itself. The two frames may differ by one step of 255, for rounding. The pairs cover four samples, native and 67% reconstruction, shadow pages with a hole that a picture cuts, reflections, glass, an outline and ambient occlusion, a render target, a scene that grows, and the filter against an ordinary texture. A build with `-DKIT_CHECK_COST=ON` times parts of a large picture with `--painted-cost`.

## Behind a surface

`kit-check <new folder> --behind [--debug]` draws surfaces whose shader [looks behind them](../../docs/shaders.md#look-behind-the-surface) from [behind.hpp](behind.hpp). `node examples/kit-check/check.mjs --behind <folder>` compares the pairs. In the browser use `--behind --web <player folder> <new folder>`.

A sheet of water lies over a beach and a wall whose planes are known. Its shader asks for the distance, the depth, the place and the colour behind each pixel, beside it and along a bent ray, or works them out from the planes. A sheet that only shows the colour behind it must leave the picture as it is without the sheet. The pairs cover one and four samples, native and 67% reconstruction, reversed depth, an orthographic camera, both fogs, fire under the water, shadow pages, occlusion and reflections, a render target, prepared profiles, a camera close to the water and one that moves. A blur must lie in its place in pictures of 360, 540, 810 and 1080 lines. Rough glass is drawn at the same heights with the camera upright and on its head, and both must show the same picture. A post in front of the water may not show in it, two sheets and glass must show each other in the right order, and a shader that nothing uses must change no pixel. Pictures named `water` are there to look at.

## Lobes under a host shader

`kit-check <new folder> --kept [--debug]` draws a row of glass, velvet, brushed metal, lacquer, wax, hair and an eye with the stock surface and with [host shaders that keep the lobes](../../docs/shaders.md#keep-glass-cloth-and-lacquer) from [kept.hpp](kept.hpp). `node examples/kit-check/check.mjs --kept <folder>` compares them. In the browser use `--kept --web <player folder> <new folder>`.

The shaders change nothing, so the two pictures of a pair may differ by one step of 255, for rounding. One shader only passes the surface on. The other also moves its vertices and looks behind itself. The pairs cover one and four samples, native and 67% reconstruction, the sun map, shadow pages with a lamp, reversed depth, prepared materials, fog, screen reflections, a mirrored floor, ambient occlusion, contact shadows, light probes, reserved baked light, a render target, blended glass, maps that a browser cannot pack, and lobes switched off. Others change the row between two frames with `Pipeline::edit`: lobes that come and go, a shader that takes over, maps that no longer pack, a new image and a row of new objects. Each must be the same byte for byte as one from a new pipeline that saw only the result. Pictures named `look` have bands and bumps from the shader and are there to look at.

A Windows computer without a graphics card can draw nine pairs of `--behind` and `--kept` with the processor. Build the target `kit-check-host-shaders`, then run `node examples/kit-check/host-shaders.mjs <build folder>/host-shaders-player/kit-check-host-shaders.exe <new folder>`. It draws them at 640 × 360, once with the debug layer and once without, and compares them by the rules of the whole check. Each picture with lobes has a process and 90 seconds of its own, so one that fails does not hide the next. CI does this and keeps the pictures in its artefact `windows-drawn`.

## Volumetric fog

`kit-check <new folder> --fog [--games] [--debug]` draws 293 shots of [volumetric fog](../../docs/fog.md) from [fog.hpp](fog.hpp) and writes `fog.json`, which lists each check with its reference and limit. `node examples/kit-check/check.mjs --fog <folder>` runs [fog.mjs](fog.mjs) on them. In the browser use `--fog --web <player folder> <new folder> [--games]`. `--games` moves `Effects::center` 1 mm a frame, as a game that centres the sun map on its player does; each shot ends at the same centre so compared shots match. Values are read through `Effects::measurement` exposed radiance, so they are linear and before display encoding. Every check has a control, a shot made to fail it, and the control must fail.

- Beer-Lambert. Unlit emissive cards at 5, 20 and 80 m behind a non-scattering medium of 0.02 /m keep `exp(-0.02 d)` within 2%, with 1 and 4 samples. Control: the grid ends at 40 m.
- In-scatter. Black cards at the same distances in a uniformly sunlit medium show `E·p·(1 − exp(-σ d))` within 5%. Control: half the albedo.
- Shaft. Seen across a 1 m slit in a roof, orthographically, the beam is at least 5 times the shadow beside it and its edge is at most 2 froxels (16 px) from 10% to 90%. Control: the roof opened. In perspective, looking along the beam, the ratio holds with the sun map, shadow pages and sun cascades. Control: cascades that end before the room. For the sun map, pages and cascades, the beam's centre is within 5% of `E·p·(1 − exp(-σ 30 m))` and its half-way point within one froxel of the slit's edge, and one froxel outside the edge the fog is under a tenth of the beam. Controls: the reference read half a metre aside, the edge half a metre out, the roof opened.
- Halo. A local light in a medium of 0.03 /m that only scatters matches single scattering, integrated numerically along each ray, within 10% where the ray passes 0.5, 1 and 2 m from the lamp. Control: twice the intensity. The same on the first frame after a cut (control: the doubled light's reference) and with a shadow page on the light. A local light and `Lighting::point` 2 m behind a wall, each with its page, leave the fog in front of the wall within one slice's in-scatter from behind it. Control: no page.
- Depth order. A half-transparent pane at 20 m in front of a glowing card at 45 m reads what the fog in front of the pane, the pane and the fogged card give, within 2%, with 1 and 4 samples. Control: the fog applied in the wrong order. A box of fog between 25 and 35 m dims a pane behind it and leaves one in front of it, within 5%. Control: the two swapped.
- Off. An empty medium draws the same bytes as a pipeline without `fogTile`. Control: a lit medium. The same with the bloom pyramid.
- Ambient. Beside the beam the fog is `Fog::ambientScale · ambient · (1 − T)` within 5%. Control: scale 1 read against 0.5.
- Stability. 90 still temporal frames after frame 30 have a 99th percentile per-pixel standard deviation of at most 1 SDR code. Control: every frame a cut and the extinction alternating between 0.05 and 0.07.
- Pan. Three frames after an orthographic pan stops, no 8 × 8 block differs by more than 2 codes from the settled view. Control: settled 3 cm aside.
- Cut. The first frame after a cut that moved the slit shows no old beam. Control: the frame before the move. Each signal that starts the fog again (`ViewInput::cut`, `Pipeline::reset`, a resize, a 3 m jump, a fog setting, an exposure step of 2.5) draws the same bytes as a new pipeline's first frame. Controls keep the history: no cut, a resize to the same size, a 2 m step, `Effects::center` moved 1 cm, an exposure step of 1.5.
- Render target and resize. A target drawn between window frames matches the target drawn alone, a target resized and restored matches it too, and a view resized and resized back matches one that never was, within 2 codes. Controls: another view, and fog a fifth thicker. Reports give the fog's figure where the scene without fog is the same.
- Refusals. Each refused combination throws and names both settings.

The `-nofog` twins of the stability, pan, target and resize shots draw the same frames without fog and are reported beside them, so a difference the scene makes on its own is not taken for the fog's. Build with `-DKIT_CHECK_COST=ON` and run `kit-check --fog-cost` for the indicative D3D12 cost per grid.

## Screen-space reflections

Use [the same fixtures](reflect.hpp) to compare [screen-space reflections and mirrored views](../../docs/reflections.md). From a Windows developer prompt, give each player a new capture folder. Set `KIT_CHECK_REFLECTION_REFERENCE` to a separate directory of ray-traced PNGs of the same size, camera, light and ticks (`crossing-0.png` through `crossing-40.png` and `room-dark.png`). Leave it unset for a partial check that skips the ray comparisons.

```bat
set KIT_CHECK_REFLECTION_REFERENCE=out\reference\ideal
out\kit-check\player\kit-check.exe out/reflect-win --reflections --debug
node examples/kit-check/check.mjs --reflections out/reflect-win
node examples/kit-check/check.mjs --reflections --web out/kit-check-web/player out/reflect-web
node --test examples/kit-check/reflect.test.mjs
```

Keep the D3D12 debug log and browser adapter and error output. Check each folder's `reflections.json` for the expected shots. The [grader](reflect.mjs) writes `reflections-results.json` with individual measurements and failed controls. Compare `crossing-results.json` and `plane-crossing-results.json` for the same lamp and worst tick with each technique. To regrade the browser frames, use `node examples/kit-check/check.mjs --reflections out/reflect-web`. A missed limit or an ineffective negative control returns a nonzero status. Measured shots read `Effects::measurement` exposed radiance with single sampling.

- Mirror. An unlit post on a metal floor at roughness 0.05: the reflection's edges within 1 px of the post mirrored in the floor, row by row, at 1× and 4×, with an environment, in a grazing perspective view, in the frozen orthographic view (whose lower rows see no floor, [limits](../../docs/reflections.md#limits)), on the rows of that view where the floor is drawn, and in a steeper orthographic view added after the first run; its value the post times the split-sum weight within 3%; and never above the post times Schlick's Fresnel. Controls: the reference 2 px aside, half strength, 0.9 of Schlick. The original shallow parallel view still misses rows behind the camera. See the [trial log](../../docs/progress.md#reflect-a-lamp-beyond-the-screen).
- Rough. At roughness 0.4 the reflection's edge is 1.5 times wider far from contact than near it in a single frame; settled, the post's reflection has one maximum across its width (no rise after a fall above 10% of the peak); and over 30 temporal frames the per-pixel deviation's 99th percentile is at most 1.5 SDR codes. Controls: the mirror floor, two posts side by side, and a cut every frame.
- Edge fade. Rays leaving the image at its sides fade with no step above 2 codes between neighbouring columns, and rays leaving through its top with none between neighbouring rows. Control: `edgeFade` 0.01.
- Empty mirror. A mirror with nothing to reflect is within 1 code of the pass at strength 0. Control: the post above it.
- Thin post. A thin post between a mirror wall and a far wall adds at most 0.5% red pixels outside its analytic reflection at the default thickness.
- Wide panel. A panel 0.9 m wide and 8 cm deep keeps to the same limit at a thickness of 0.1 m. Control: the default, which takes it for the front of something deep.
- Thick block. A block 1 m deep beside the mirror wall still stops rays at the default thickness: at most 5% of its analytic reflection shows the wall behind it. Control: thickness 0.05 m.
- Block behind a post. The same limit without temporal history, when the rays to the block first pass behind a thin post. Control: thickness 0.05 m.
- Cut. Two frames after a cut no reflection of the old view remains, within 2 codes of a new pipeline. Control: no cut.
- Rolling ball. Its reflection lags its mirror image by at most one frame of motion plus a pixel, and its trail outside the exact ball is at most 1.5 times the analytic ball's own under the temporal resolve plus one frame of motion across the ball. Controls: the image three frames ahead, and the roll at three times the speed.
- Strength. One frame after `Effects::reflections` changes from 1 to 0.8 the rows no reflection reaches match the same frame at 1 within 2 codes: the history is kept. Control: the same frame with a cut.
- Render target. A target drawn after another in each batch matches the target drawn alone within 2 codes. Control: the other target.
- Off. Strength 0 draws the same bytes as a pipeline without the pass. Control: strength 1.
- Fog. The reflection's error against the true path through the fog is reported.
- Combined draws. Check analytic colour on the mirror with cutout samples, joint filtering of a normal map, differential motion, compact and hard shadow pages and directional refinement. Disabling the box while retaining both atlases must restore the open sky.
- Off-screen lamp. Track an 8 × 8 patch on the mirror for 41 poses as a lamp rises through the top edge. Its green signal must stay within 10% of the ray reference on every hidden pose. No adjacent step may exceed four display codes. The virtual image, empty floor and fixed final bake distinguish a missing light from a misplaced bake.
- Room. A wall outside the camera must keep the reflected patch within two luminance codes above a dark ray reference. The sky through the open wall must be at least 32 codes brighter.
- Refusals. Each refused combination throws naming both settings, and the next valid draw works.

### Mirrored views

The `plane-` shots supply a bounded rectangle in `Quality::reflectionPlanes`. The fixture checks `reflectionState()` after the draw and fails if the active technique or plane index differs from the expected one. Use the same camera and limits as the screen shots.

- Inspect `plane-mirror` and `plane-mirror-4x` row by row to the point of contact. The post must stay within one pixel of its analytic image. Check the five samples across the edge in `plane-split` for a gap. The `plane-edge` check requires colour within 3%.
- Compare the floor under `plane-emitter` against `plane-sphere`. A tiny source filtered in the primary camera must reflect exactly like the same mesh without the filter. An empty floor must break this match. The invalid distance after `plane-mirror` must preserve the reported target, technique, probe and plane.
- In `plane-window`, a clear pane with refractive index 1 and zero specular strength must transmit the floor reflection on the first frame. The `plane-through` check allows 3% error at the middle of the reflected post. The half-strength control `plane-window-half` must fail.
- Compare `plane-under` with `plane-clear`. The submerged post must leave no changed pixels. The visible post in `plane-mirror` must break that match. The sky in `plane-empty` must agree with `empty-off` within one code. Inspect `plane-thin` and `plane-block` on the side mirror for leaks.
- Follow `plane-crossing-0` through `plane-crossing-40`, including all 19 hidden poses from tick 22. Inspect `plane-ball` for lag and trails. Check `plane-rough`, `plane-rough-settled` and the 30 `plane-noise-` frames for softening away from contact without a moving pattern.
- `plane-force` requests the screen path. `plane-away` moves the rectangle out of view. Each must match `mirror` exactly. `plane-low` and `plane-matte` must also report the screen path. If these cases select a plane, check the tier, projected rectangle and roughness threshold before comparing images.

Build with `-DKIT_CHECK_COST=ON` and run `kit-check --reflections-cost` for the indicative D3D12 cost per tier.

### AMD FidelityFX SSSR 1.5 reference on Windows

The comparison in the [test log](../../docs/progress.md) used the renderer of commit `9a86bf2` with the scenes of commit `05d43548`. Today's scenes ask for features that this renderer does not have, and its own adapter fits no later renderer. So both stay in the Git history. To repeat it, check out the scenes and follow the section with this name in `examples/kit-check/README.md` there. It says how to extract the renderer, build AMD's code, take the 198 shots and grade them. If a commit is missing from a shallow clone, fetch the earlier history first.

```bat
git worktree add --detach out\sssr 05d43548
cd out\sssr
```

AMD's sample uses one ray per quad with variance-guided tracing, a fixed edge fade and perspective rays. Its environment is a cube without the room box. Keep those differences in mind when you read its orthographic, edge and baked-probe results.
