# Sponza GI benchmark

Run [indirect light](../../docs/indirect-light.md) on Intel's 2022 Sponza atrium with the Curtains add-on. Use the [light room](../light-room/README.md) for a controlled panel light. Here sunlight falls across several storeys, drapes face both ways and most of the ground floor is in shadow.

## Obtain the two inputs

Read the [credits and terms](CREDITS.md). The repository and renderer releases contain no Intel assets. Get the **Base Scene** and **Curtains** archives from [Intel GPU Research Samples](https://www.intel.com/content/www/us/en/developer/topic-technology/graphics-research/samples.html). Check their SHA-256 digests against [assets.json](assets.json) before extracting. Preserve each `credits_license.txt`.

Use Node 24, pnpm and the [starter prerequisites](../starter/README.md#what-you-need) in a source checkout. Unzip under `out/sponza` so each layer keeps its own `textures` folder. Allow about 10 GB for the archives, glTF inputs, intermediates, build and pack, more if extracting every source format. Run these commands from the repository root in PowerShell.

```powershell
pnpm install --frozen-lockfile
$d = "out/sponza"
node examples/sponza-gi/prepare.mjs "$d/main_sponza/NewSponza_Main_glTF_003.gltf" "$d/pkg_a_curtains/NewSponza_Curtains_glTF.gltf" "$d/sponza.glb"
node --max-old-space-size=4608 raysynapse/animation/model.mjs "$d/sponza.glb" "$d/sponza.pack" --no-virtual-geometry
```

The converter joins both layers at the original scale, removes the external swatch strip, camera and disabled lights, and limits PNGs to 1024 pixels on the longest side. It filters colour in linear light and data maps as data. Use `--max-size 512` for a smaller trial with a new filename. Preserve ordinary detail levels for the GI tree budget. The default pack contains 420 draws, 5,744,328 triangles, 1,398 simpler versions, 32 materials and 80 textures.

## Capture and check

Use Windows, a D3D12 GPU and a developer shell with Ninja and Slang on the path. On other platforms build without the timestamp option for CPU inspection only. This is a batch test with a fixed camera and no jitter by default.

```powershell
cmake -S examples/sponza-gi -B "$d/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPONZA_TIMESTAMPS=ON
cmake --build "$d/build" --target sponza-gi --parallel 2
$player = "$d/build/sponza-gi.exe"
& $player --inspect "$d/sponza.pack"
& $player "$d/sponza.pack" "$d/day" --contact --timings 2
node examples/sponza-gi/check.mjs $player "$d/sponza.pack" "$d/day"
node --test examples/sponza-gi/prepare.test.mjs
```

The first pair uses the pose of Intel's PhysCamera001, with a directional light and fixed exposure. `off.png` has ordinary ambient fill. `probes.png` uses probes to estimate sky visibility and bounce. `contact.png` adds traced ambient occlusion. Keep the generated `CREDITS.md` with any pictures. The checker verifies the adapter, techniques, pack statistics, invalid inputs and non-identical pixels. It reports reduced coverage. A difference alone says nothing about accuracy.

Use a fresh output directory per run. For a view down the aisle with light on the right-hand curtains, run

```powershell
& $player "$d/sponza.pack" "$d/aisle" --eye -8.7 1.65 0 --target 4.5 2.45 0 --sun -0.31 1 -0.23 --ambient 1.2 --energy 21 --warmup 64 --width 1600 --height 900 --contact --timings 12
```

Read `report.json`. Check the actual adapter, `diffuseLight` and `diffuseLimited` after each mode. Try `--dxr` to prefer hardware tracing. Unsupported hardware falls back to software probes. The daylight control turns off the 22 emissive bulb draws. `--lamps` keeps them and should report reduced coverage because only four mesh lights get explicit sampling. Serialized GPU samples omit capture, startup and CPU work. Use them for diagnostics only. Omit `--timings` with a normal build.

## Try textured bounce

Repeat the aisle command with a fresh directory and `--texture-mips`. This opts into [texture colour at indirect hits](../../raysynapse/device/README.md#texture-colour-at-indirect-hits). It retains four encoded bytes per complete map in deferred packs. The player records `textureMips` in the report. Compare the shaded columns, the red folds on the left and the doorway at the back. Both runs should give the same `off.png`. For a closer look from the opposite end, try

```powershell
& $player "$d/sponza.pack" "$d/reverse" --eye 5.85 1.52 0.1 --target -6.75 2.98 0 --sun 0.165 1 0.34 --ambient 3.6 --energy 42 --width 1920 --height 1080 --warmup 96 --contact --texture-mips
```

## Compare hardware and software

Use the same pack and build for both views. The timestamp build accepts these commands. Omit `--timings 128` on a normal build.

```powershell
$view = '--eye 5.85 1.52 .1 --target -6.75 2.98 0 --sun .165 1 .34 --ambient 3.6 --energy 42 --contact --texture-mips --filter-normals --taa --width 1920 --height 1080 --warmup 128 --timings 128'.Split(' ')
& $player "$d/sponza.pack" "$d/software" @view
& $player "$d/sponza.pack" "$d/hardware" @view --dxr
node examples/sponza-gi/check.mjs $player "$d/sponza.pack" "$d/hardware"
```

In the second report look for `hardwareProbes` on both lit captures. `probes` means the software path ran. Check [the DXR limits](../../raysynapse/device/README.md#hardware-traversal-for-probes) and rebuild the player with its shaders if needed. The first images to compare are `off.png` in both directories. Then inspect curtain edges in the lit pair. See the [timings and differences](../../docs/progress.md#trace-the-selected-meshes).

Keep `--filter-normals` on for both builds when [timing the sun filter](../../docs/progress.md#skip-the-sun-filter-in-full-shadow). Check the lit curtain folds and the moving shadow edge with `--route`. The shortcut can help all three captures, including `off.png`, because they use the same camera shader.

To check [sky visibility](../../docs/progress.md#check-a-skylight-above-the-horizon), repeat the hardware command in a fresh directory, replacing the width, height, warmup and timing arguments with `--width 960 --height 540 --warmup 32 --timings 3 --route --debug`. Compare the upper gallery in `contact-192.png` and the next two frames as the sun returns. Omit `--dxr` to check software. The sunlit floor and the ceiling under the arch are separate controls. For the [sky interpolation check](../../docs/progress.md#blend-sky-under-small-openings), inspect the stone at x 385–564 and y 90–159. Look for excess light between shaded arches and for darkening around real openings. Compare the same pixels on ticks 165–192 to catch new brightness steps.

For a display comparison add `--filmic --contrast 1.25` to **both** commands with fresh directories. This changes every image, including the control. Try `1.08` for more readable dark folds. These switches expose the renderer's existing finish controls. Contrast is display-linear about 0.18 and accepts 0.5 to 2. The defaults remain `filmic` false and `contrast` 1 in the report. Keep both fixed when measuring a lighting change.

To compare colour rendering, repeat one capture with `--luminance-shoulder --contrast 1.25`. Check that `filmic` and `luminanceShoulder` are true in the report. Inspect the sunlit red folds and the blue embroidery. The experimental [finish](../../docs/finish.md) leaves indirect light alone. It can make the first jittered sample after a light switch more conspicuous. Inspect route ticks 192–194 and the cut at 225. Omit `--luminance-shoulder` and keep `--filmic` for the original curve.

With the current shaders, `--contact --dxr` also lets traced contact reuse the hierarchy on hardware updates. For a fallback check, copy the built player directory and omit `ambient-occlusion-point-query*.dxil` from the copy. Repeat the hardware command there using another fresh output directory. With active hardware probes, both reports should retain `hardwareProbes` and traced occlusion. The contact image can differ slightly. The [timing record](../../docs/progress.md#reuse-probe-geometry-for-contact) describes how to tell the two dispatches apart.

## Inspect the fabric

Repeat the reverse view with `--taa` and a fresh output directory. This uses the renderer's native-resolution jitter and history. Add `--filter-normals` to sample normal detail over the pixel footprint. Try both together by appending `--taa --filter-normals`. The same switches apply to every image in a run. Look at `sampling` for the active technique in each mode. The settled native view can report `supersampled`. The [still review](../../docs/progress.md#inspect-sponza-curtain-detail) keeps these results separate from the single-frame GI measurements.

## Measure reconstruction cost

Use the Windows build with `SPONZA_TIMESTAMPS=ON`. Keep the camera, output dimensions and exposure fixed. Give every run a fresh directory.

```powershell
& $player "$d/sponza.pack" "$d/scaled" --eye 5.85 1.52 .1 --target -6.75 2.98 0 --sun .165 1 .34 --ambient 3.6 --energy 42 --width 1920 --height 1080 --warmup 128 --timings 160 --contact --texture-mips --filter-normals --dxr --luminance-shoulder --contrast 1.25 --taa --render-percent 67
node examples/sponza-gi/check.mjs $player "$d/sponza.pack" "$d/scaled"
```

In each capture, check `sceneWidth` and `sceneHeight` for the actual scene viewport. At 67% expect 1287 × 724 inside a 1920 × 1080 output. Each axis rounds up independently. Check `sampling` for the active history. The automatic setting normally gives `supersampled` here. Add `--output-history` to test the smaller `shared` history. It can soften the weave and the stone letters. Reduced rendering and the history switch require `--taa`. The benchmark stops on a mismatched viewport or history request.

Try 50 for a lower resolution. Use 100 or omit `--render-percent` for native and omit `--output-history` to restore automatic history. Add `--route` to inspect camera motion and the sun switch. [Compare the measured costs](../../docs/progress.md#compare-reconstruction-costs) separately for these cases. On devices without compatible DXR, check for `probes` in place of `hardwareProbes`.

### Time the walk without intermediate image copies

First check the motion with the usual 34 pictures per mode. Repeat with `--last-only` for timing. This needs `--route`, `--timings` and the Windows timestamp build.

```powershell
$walk = '--eye 5.85 1.52 .1 --target -6.75 2.98 0 --sun .165 1 .34 --ambient 3.6 --energy 42 --width 960 --height 540 --warmup 32 --timings 3 --contact --texture-mips --filter-normals --dxr --luminance-shoulder --contrast 1.25 --taa --render-percent 50 --output-history --route'.Split(' ')
& $player "$d/sponza.pack" "$d/pictures" @walk
& $player "$d/sponza.pack" "$d/timed" @walk --last-only
node examples/sponza-gi/check.mjs $player "$d/sponza.pack" "$d/timed"
```

With contact, expect six PNGs instead of 105. Each mode saves its warm still and tick 353. All 354 GPU samples, including cuts and lighting changes, count toward `gpuMs["contact.png"].fullWalk.total.p95`. The draw calls still wait for timestamps. Compare serialized GPU intervals on the same machine. They exclude loading, CPU work and presentation.

In `report.json`, `lastOnly: true` keeps camera, lighting and history at the usual checkpoints with `file: null` for skipped pictures. The checker reads the final frame and omits spatial comparisons for this walk. For `--identical`, use the same capture mode twice. Omit `--last-only` when checking for flashes or missing details.

### Isolate sunlight during recovery

Compare two full walks at the same tick. The sun goes dark at tick 161. In the first walk it returns at tick 193. In the second it returns at a very small positive radiance, so both walks trigger the lighting change. Subtracting tick 192 from tick 193 in a single walk can mix together the sunlight, different sampling positions and a history reset.

Use the Windows timestamp build above and two fresh directories. This example includes the two native restart frames at 67% scale.

```powershell
$pair = '--eye 5.85 1.52 .1 --target -6.75 2.98 0 --sun .165 1 .34 --ambient 3.6 --energy 42 --width 960 --height 540 --warmup 32 --timings 3 --contact --texture-mips --filter-normals --dxr --luminance-shoulder --contrast 1.25 --taa --render-percent 67 --output-history --recover-edges --route'.Split(' ')
& $player "$d/sponza.pack" "$d/relight-day" @pair
& $player "$d/sponza.pack" "$d/relight-dark" @pair --relight-energy 1e-8
node examples/sponza-gi/check.mjs $player "$d/sponza.pack" "$d/relight-dark" --relight-baseline "$d/relight-day"
```

`--relight-energy` accepts a positive value up to 10000 with `--route`. It applies from tick 193 through the cut and turn. The report adds `relightEnergy` and keeps the initial `energy`. Omit the option for the original walk. On a device without hardware probes, check for `probes` in both captures.

The paired check requires a dimmer second walk, TAA, all pictures and an ordinary baseline. It compares recorded settings, sampling and history, checks the stills and saved frames through 192 for exact equality, then requires a visible RGB response in each mode. Inspect `relight.modes["contact.png"].differences` at 193, 194, 197 and 224. These values measure absolute differences in the displayed images. To measure indirect energy, inspect linear light before reconstruction and separate direct sunlight from bounce. If the check fails, compare the named frames and their history counts, confirm both runs used the same pack and build, and recapture without `--last-only`.

### Check the sky above the arch

Use the pack, standard timestamp build and `$pair` from [the paired walk](#isolate-sunlight-during-recovery). On Windows, build the D3D12 sky history experiment in a different directory. Keep the executable beside its own shaders.

```powershell
cmake -S examples/sponza-gi -B "$d/sky" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPONZA_TIMESTAMPS=ON -DRAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY=ON
cmake --build "$d/sky" --target sponza-gi --parallel 2
$sky = "$d/sky/sponza-gi.exe"
& $sky "$d/sponza.pack" "$d/sky-day" @pair
& $sky "$d/sponza.pack" "$d/sky-dark" @pair --relight-energy 1e-8
node examples/sponza-gi/check.mjs $sky "$d/sponza.pack" "$d/sky-dark" --relight-baseline "$d/sky-day"
```

Compare the two builds at the same tick and sun setting. At 960 × 540 inspect the stone over the arch around (450, 130) in `contact-192.png`, then check ticks 193, 194 and 197 as the light returns. A small part of the gallery should darken. Watch for a new dark flash or lost detail beside an opening. The paired checker tests the light change within a build. It cannot certify the shadow. The `off-192.png` pictures should match across builds. To restore ordinary rendering, use the standard build. [Results and remaining errors](../../docs/progress.md#keep-sky-visibility-out-of-colour-rejection).

### Inspect moving bright edges

Keep the sky experiment and `$pair` above. Add the separate D3D12 adaptive resolve switch to a new build on Windows. The example requests the output pass when you supply `--recover-edges`. Use the same pack and camera in both builds.

```powershell
cmake -S examples/sponza-gi -B "$d/tiles" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPONZA_TIMESTAMPS=ON -DRAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY=ON -DRAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE=ON
cmake --build "$d/tiles" --target sponza-gi --parallel 2
$tiles = "$d/tiles/sponza-gi.exe"
& $tiles "$d/sponza.pack" "$d/tiles-day" @pair
& $tiles "$d/sponza.pack" "$d/tiles-dark" @pair --relight-energy 1e-8
node examples/sponza-gi/check.mjs $tiles "$d/sponza.pack" "$d/tiles-dark" --relight-baseline "$d/tiles-day"
```

Alternate `contact-111.png` through `contact-113.png` in `sky-day` and `tiles-day`. Inspect the blue curtain at the right edge. A few oscillations get worse even when the average improves. This adjustment also affects the GI-off control. The first two native frames after a reset should still match. If shaders are missing, build the target again and keep its shader directory with the executable. Use the sky build to remove the adaptive pass or the ordinary build to disable both trials. [Costs and remaining flashes](../../docs/progress.md#revisit-moving-edges-with-a-fixed-tile-budget).

Check the bright red folds near the top of `contact-096.png` at rest. The extra display contrast can affect any stable tile. To isolate reuse in traced contact, leave the tile build unchanged and create another build. Keep the camera, exposure, route and render percentage fixed.

```powershell
cmake -S examples/sponza-gi -B "$d/reuse" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPONZA_TIMESTAMPS=ON -DRAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY=ON -DRAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE=ON -DRAYSYNAPSE_EXPERIMENTAL_CONTACT_REUSE=ON
cmake --build "$d/reuse" --target sponza-gi --parallel 2
$reuse = "$d/reuse/sponza-gi.exe"
& $reuse "$d/sponza.pack" "$d/reuse-day" @pair
& $reuse "$d/sponza.pack" "$d/reuse-dark" @pair --relight-energy 1e-8
node examples/sponza-gi/check.mjs $reuse "$d/sponza.pack" "$d/reuse-dark" --relight-baseline "$d/reuse-day"
```

Compare `tiles-day` and `reuse-day`. Off and probe images should match. Look for changes in traced contact around the shaded gallery and openings, including after the light switch. Check the report for hardware probes, traced occlusion and light points. The packed directional fit is approximate. Use the tile build to remove reuse. [Time the walk](#time-the-walk-without-intermediate-image-copies) separately with each player. Both options remain experimental.

### Check transparent lighting and shadow work

Use the same PowerShell session, pack and `@pair` settings as [the contact comparison](#inspect-moving-bright-edges). Build into an empty directory on Windows. The blend option and the shadow switch default off. Run the two switches separately before combining them.

```powershell
cmake -S examples/sponza-gi -B "$d/blends" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPONZA_TIMESTAMPS=ON -DRAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY=ON -DRAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE=ON -DRAYSYNAPSE_EXPERIMENTAL_CONTACT_REUSE=ON -DRAYSYNAPSE_EXPERIMENTAL_BLEND_POINTS=ON
cmake --build "$d/blends" --target sponza-gi --parallel 2
$blends = "$d/blends/sponza-gi.exe"
& $blends "$d/sponza.pack" "$d/blend-only" @pair
& $blends "$d/sponza.pack" "$d/trim-day" @pair --trim-sun
& $blends "$d/sponza.pack" "$d/trim-dark" @pair --trim-sun --relight-energy 1e-8
node examples/sponza-gi/check.mjs $blends "$d/sponza.pack" "$d/trim-dark" --relight-baseline "$d/trim-day"
```

Compare `reuse-day` to `blend-only` for nearby overlays. Check the stone ledge and curtain seams in motion. Compare `blend-only` to `trim-day` for [static caster trimming](../../docs/sun-shadows.md#trim-static-casters). Expect matching images and `trimSun: true` only with the flag. Keep `--group-sun` off. If shadows change, remove `--trim-sun` and preserve both reports. Return to the reuse build to remove the blend approximation. [Measure separately](#time-the-walk-without-intermediate-image-copies) with the same settings. See [measurements and remaining limits](../../docs/progress.md#trim-shadow-work-and-check-lighting-on-blends).

### Time a native grid camera

For the [whole frame profile](../../docs/progress.md#profile-the-native-frame-and-reuse-shadow-bounds), run the command below twice with scheduling **on**, once at `57c055aa` and once with the current renderer. Change the build and output directories each time. For a separate fallback check on the new build, copy the player and shaders to a fresh directory, rename only `shaders/solid-page-vs.dxil` in the copy and repeat the walk. Compare the output images byte for byte. Solid pages should revert to the ordinary caster without changing cutouts.

Use the same pack and PowerShell session as above. Keep the scene size and temporal technique fixed. Repeat the following build in a second directory with the scheduling option off for the control. To isolate [point reads](../../docs/progress.md#schedule-point-reads-for-traced-contact), keep scheduling on in both builds and compare with revision `de1e89e4`. Use `--recovery-frames` in place of `--last-only` for the separate image check. Use separate output paths for every run.

```powershell
cmake -S examples/sponza-gi -B "$d/scheduled" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPONZA_TIMESTAMPS=ON -DRAYSYNAPSE_EXPERIMENTAL_SKY_RIM=ON -DRAYSYNAPSE_EXPERIMENTAL_BLEND_POINTS=ON -DRAYSYNAPSE_EXPERIMENTAL_CONTACT_REUSE=ON -DRAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY=ON -DRAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE=ON -DRAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE=ON
cmake --build "$d/scheduled" --target sponza-gi --parallel 2
$native = '--eye 5.85 1.52 .1 --target -6.75 2.98 0 --sun .165 1 .34 --ambient 3.6 --energy 42 --width 1920 --height 1080 --warmup 128 --timings 1 --contact --texture-mips --filter-normals --dxr --luminance-shoulder --contrast 1.25 --taa --render-percent 100 --route --last-only --trim-sun'.Split(' ')
& "$d/scheduled/sponza-gi.exe" "$d/sponza.pack" "$d/scheduled-run" @native
```

Check for hardware probes, traced contact and the same `sampling` value on each capture in `report.json`. Remove `--last-only` for motion review. Inspect thin overlays and highlights on the curtains. The blend fit can borrow light through a small gap. To isolate temporal scheduling from shading, keep all build options fixed and compare the two revisions linked in the [temporal review](../../docs/progress.md#share-the-depth-rule-across-a-history-tile). Check for `supersampled` on both runs. A walk using output history alone skips the four child histories. If a clip shows new flashes, disable scheduling and repeat from a fresh camera history. Turn off `RAYSYNAPSE_EXPERIMENTAL_BLEND_POINTS` to isolate the sun and point changes. Scheduling defaults off. For a fallback check, copy the scheduled player with all its shaders into a scratch directory, then rename only `shaders/points-grid-physical-occlusion-center-pages-ps.dxil` in the copy. Run the same view to a fresh output directory. Expect the ordinary bare shader on eligible opaque draws with unchanged lighting and temporal modes. Keep both versions for comparison. See the [walk measurements](../../docs/progress.md#schedule-grid-shading-at-native-resolution).

For a separate leakage comparison, repeat that configure command in a fresh build directory with `-DRAYSYNAPSE_EXPERIMENTAL_SKY_RIM=ON` added. Rebuild and repeat both relight runs with the new executable and fresh output directories. Compare the upper arch of `contact-192.png` with `contact-193.png` and `contact-194.png` as sunlight returns. Compare open surfaces and the floor as well. A small dip remains in the arch at 193. Return to the blend build to remove the second visibility check.



### Check a lossless change

Repeat the command in a second build with the same settings, naming the new directory `scaled-new`. Compare the two runs before interpreting timings.

```powershell
node examples/sponza-gi/check.mjs $player "$d/sponza.pack" "$d/scaled-new" --identical "$d/scaled"
```

Expect `identicalImages` to equal three with contact, 105 with the full walk or six with `--last-only` and contact. The checker compares recorded settings, sampling, poses and decoded RGBA values. Actual times and byte counts can differ. Use two different directories, the same source pack and the same capture options, including the timing count. If a frame differs, compare the named PNGs and their neighbours. Omit `--identical` for intentional changes of lighting or resolution.

### Compare a stationary view against a path tracer

Use Node 24 and the dependencies from the setup above. Replay the native grid camera without the walk. Supply four opaque RGB8 or RGBA8 PNGs from the same view. Keep the original framing and display output. The example uses a separate real-time renderer as the peer. The remaining images come from an independent path tracer at the same resolution. Save one halfway through accumulation, one at the end and a separate repeat after sampling stops. Each capture must have its own file.

```powershell
$still = @($native | Where-Object { $_ -notin '--route','--last-only' })
$still[[array]::IndexOf($still,'--timings') + 1] = '128'
& "$d/scheduled/sponza-gi.exe" "$d/sponza.pack" "$d/stationary" @still
node examples/sponza-gi/reference.mjs "$d/stationary" "$d/peer.png" "$d/half.png" "$d/final.png" "$d/repeat.png" --json
node --test examples/sponza-gi/reference.test.mjs
```

Record the source asset hashes, pack, active lighting passes, camera, sample counters and exposure separately. The [four-view study](../../docs/progress.md#compare-stationary-light-against-path-tracing) gives the settings. Keep the [scene credits](CREDITS.md) with the captures. The peer and path tracer are external inputs. The checker uses only the CPU and never starts another renderer.

Read the signed mean, mean absolute error and nearest-rank P95 across individual red, green and blue codes. Positive signed error means a brighter result. Off still includes the specified constant ambient. The contact image has both probes and traced occlusion. JSON includes file hashes, render dimensions and active modes. Omit `--json` for tables.

Exit 1 means missing or malformed inputs. Exit 2 flags suspect comparisons. Recheck the camera if the strongest edge correlation within three pixels moves by more than one or falls below 0.65 for the peer or halfway image, 0.5 for lit captures or 0.25 for off. For this test use a half-to-final mean absolute change up to one code and P95 up to three. Increase samples if either fails. Exact final and repeat RGB must match. Verify provenance if the peer or half frame is identical to final. Even a passing check cannot establish identical light settings, convergence or physical accuracy. Colour curves, surface shading and reflections contribute to these numbers. Keep motion and GPU timing runs separate.

#### Find the brightness range that contributes the most error

The same command reports `byReferenceLuma`. Group pixels by **final reference** display luma (0.2126 R + 0.7152 G + 0.0722 B) with inclusive upper limits of 8, 32, 128 and 255. Empty groups are omitted. Each image keeps the same pixels in each group, even if a shadow becomes bright. Inspect `pixels`, `meanAbsolute` per RGB channel and `lumaBias` (positive means too bright). A small bias can hide opposing errors.

Each `contactGap` is the contact mean absolute error minus the peer error in that group, weighted by its fraction of the image. Sum these contributions to recover the full-frame difference. A negative value favours contact. Contributions remain meaningful when the two total errors tie. Inspect the half-sample error before interpreting small differences. The groups describe displayed brightness. They cannot establish which pixels see the sky.

### Check the frame after a reset

On Windows, use the same build and pack as [the native grid camera](#time-a-native-grid-camera). Add `--recovery-frames` to `--route --taa --contact` to keep the third frame after startup, sun off, sun on, cut and turn. This adds ticks 2, 163, 195, 227 and 260 in each mode. Omit the option for the original 34 snapshots. Keep these readbacks out of timing runs.

```powershell
$player = "$d/scheduled/sponza-gi.exe"
$walk = '--eye 5.85 1.52 .1 --target -6.75 2.98 0 --sun .165 1 .34 --ambient 3.6 --energy 42 --width 960 --height 540 --warmup 32 --timings 1 --contact --texture-mips --filter-normals --dxr --luminance-shoulder --contrast 1.25 --taa --route --trim-sun --recovery-frames'.Split(' ')
& $player "$d/sponza.pack" "$d/native" @walk --render-percent 100
& $player "$d/sponza.pack" "$d/baseline" @walk --render-percent 67 --output-history --recover-edges
node examples/sponza-gi/check.mjs $player "$d/sponza.pack" "$d/baseline"
node examples/sponza-gi/recovery.mjs "$d/baseline" "$d/baseline" "$d/native" --json
node --test examples/sponza-gi/recovery.test.mjs
```

The self-comparison should give zero changes. Repeat the 67% run with the candidate build and a new directory. Pass that directory as the second argument. Keep the pack hash, exposure, draw sequence and lighting fixed. Confirm the active backend with `check.mjs` on all three runs. Native requires supersampled history. If native history or traced contact is unavailable, the ordinary walk remains usable but cannot certify this comparison. Remove `--last-only` for image checks.

The CPU checker compares contact luma at the same display pixel in four windows and at startup. It counts reversals over 16 codes with a native reversal of at most four. The next frame can still be wrong. Look at `stillWrongNext` for residual errors above 16 and `delayed` for newly abrupt drops or rises after an apparent repair. Exit 2 flags new reversals, steps over 16 where native changes by at most four, or newly large or substantially increased endpoint error. Exit 1 indicates bad inputs. Look at the reported pixel and both following frames. [Why the third frame matters](../../docs/progress.md#check-for-delayed-jumps-after-a-reset).

## Compare nearby reflections

Use this view across the aisle to see reflected light on the stone and in the curtain folds. Run the same command with the previous player and a different output directory.

```powershell
& $player "$d/sponza.pack" "$d/across" --eye 3.3 1.9 -1.3 --target -4.2 2.4 2 --sun -0.09 1 0.27 --ambient 2.4 --energy 32 --width 1280 --height 720 --warmup 96 --texture-mips --filter-normals --contact --taa --timings 3
node examples/sponza-gi/check.mjs $player "$d/sponza.pack" "$d/across"
```

Keep the exposure fixed. Check `off.png` for identical pixels, then inspect the shaded pillars and the statue through the rear arch in both GI modes. The [range test](../../docs/progress.md#estimate-the-distance-to-reflected-light) also measures the reverse view and reports where the estimate is too dark. To check the bulbs separately, add `--lamps` in a new directory. That run reports limited coverage.

## Check the shade under a ledge

Repeat the reverse view with `--taa --filter-normals --timings 48` on a timestamp build. Keep the same warmup, exposure and texture settings. Compare `probes.png` and `contact.png` with the same modes on the earlier build. Inspect the stone below the upper arches, the upper right curtain and the partially lit floor. A ledge should darken the wall beneath it without dimming the entire arcade. Check `off.png` separately. See the [measurements and remaining leaks](../../docs/progress.md#check-the-sky-from-the-wall).

## Look under the arcade

With the same pack and player, point the camera along the side aisle.

```powershell
& $player "$d/sponza.pack" "$d/arcade" --eye -1.85 1.68 4.4 --target 6.9 3.9 3.75 --sun 0.37 1 -0.15 --ambient 2.7 --energy 36 --width 1280 --height 720 --fov 58.512001 --warmup 96 --texture-mips --filter-normals
node examples/sponza-gi/check.mjs $player "$d/sponza.pack" "$d/arcade"
```

Compare `off.png` and `probes.png` at the same exposure. Look for bounced light on the brick and stone beneath the ceiling. Small openings should still admit sky. The check confirms the run and its settings. It cannot tell whether a bright area comes from sky or a reflection. For that distinction see the [linear measurements](../../docs/progress.md#catch-a-ceiling-between-samples).

### Check reflections at the curtain

In the same `arcade/probes.png`, look at the stone arch immediately right of the hanging fabric, near pixel (560, 150) from the top left. The wall should stay in shade even where the nearby floor sees sunlight. Also inspect the folds at (269, 648). A bright patch on the fabric can reveal light coming from beyond the curtain. Keep the camera, frame count and filtering fixed for the [comparison](../../docs/progress.md#keep-reflections-behind-folds).

### Look across the folds

Inspect the red fabric in the upper left of `arcade/probes.png`. Compare its dark recesses with the folds on the other side of the aisle. Those reflect sunlight from the floor. Keep the same settings for each off and on pair.

```powershell
& $player "$d/sponza.pack" "$d/opposite" --eye 6.85 1.6 -4.1 --target -0.6 2.05 0.4 --sun -0.12 1 0.20 --ambient 2.1 --energy 29 --width 1280 --height 720 --fov 58.512001 --warmup 96 --texture-mips --filter-normals --contact
node examples/sponza-gi/check.mjs $player "$d/sponza.pack" "$d/opposite"
```

Open `opposite/probes.png` and `opposite/contact.png`. Inspect the creases in the center and the stone above them. Check for [lost detail, light leaks and dark seams](../../docs/progress.md#light-both-sides-of-a-sheet). Use a fresh directory for each run.

### Check the vault

Use the same `opposite` run. Compare the stone near (578, 104) above the red drape and (368, 8) at the top of the frame. The ceiling blocks the sky, but reflected light should still reveal the stone. The wall at (908, 14) still gets excess light from the floor. See [measurements and remaining defects](../../docs/progress.md#check-a-skylight-from-the-surface).

Confirm `lightPoints.probes` is true for `probes.png` in `report.json`. If a shader is missing, rebuild the example and copy its complete `shaders` directory beside the new player. Keep `off.png` as the control.

## Check moving highlights

Keep the normal build above. Build the experimental sun filter in a new folder. Use the same camera and output settings for both players.

```powershell
cmake -S examples/sponza-gi -B "$d/filter" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSPONZA_TIMESTAMPS=ON -DRAYSYNAPSE_EXPERIMENTAL_SUN_FILTER=ON
cmake --build "$d/filter" --target sponza-gi --parallel 2
$filtered = "$d/filter/sponza-gi.exe"
$walk = @("--eye",5.85,1.52,0.1,"--target",-6.75,2.98,0,"--sun",0.165,1,0.34,"--ambient",3.6,"--energy",42,"--width",960,"--height",540,"--warmup",32,"--contact","--texture-mips","--filter-normals","--taa","--render-percent",67,"--output-history","--dxr","--luminance-shoulder","--contrast",1.25,"--timings",3,"--route")
& $player "$d/sponza.pack" "$d/standard" @walk
& $filtered "$d/sponza.pack" "$d/small" @walk
& $filtered "$d/sponza.pack" "$d/grouped" @walk --group-sun
node examples/sponza-gi/check.mjs $filtered "$d/sponza.pack" "$d/grouped"
```

Check the actual adapter, `diffuseLight`, `occlusionTraced` and `sceneWidth` in each report. A software probe fallback is allowed. Compare matching backends. `sunFilterBuild` identifies the opt-in build, even on views that keep the ordinary filter. At 67% the smaller direct-light footprint can reveal more of a fold. Check for shimmer during travel and missing light at the ledge in `contact-193.png` and `contact-194.png`.

Try edge recovery independently on the normal build. The first two samples after a cut cost more. The view then returns to 67%. The report records both dimensions for every saved frame.

```powershell
& $player "$d/sponza.pack" "$d/edges" @walk --recover-edges
node examples/sponza-gi/check.mjs $player "$d/sponza.pack" "$d/edges"
```

Compare `contact-193.png`, `contact-194.png` and `contact-197.png` at the ledge above the arch. On the fixed 960 by 540 route the first two scene widths should be 960 and the third 644. Check the right tip after the cut at tick 225. Omit `--recover-edges` if you see highlights persist or need a constant render size. Combining the smaller sunlight filter with edge recovery improved curtain detail but increased small flashes in the stationary view. See the [experiment](../../docs/progress.md#keep-the-lit-ledge).

Separately, `--group-sun` sets `groupSun` and tries [grouped shadow updates](../../docs/sun-shadows.md#group-fitted-updates). Look for moving shadow boundaries in the grouped run and compare `fullWalk.total.p95`. Return to the ordinary player without either option for the baseline. Use a fresh folder for each run.

## Replay a light change

From the same directory as the still test, run

```powershell
& $player "$d/sponza.pack" "$d/walk" --eye 5.85 1.52 0.1 --target -6.75 2.98 0 --sun 0.165 1 0.34 --ambient 3.6 --energy 42 --width 960 --height 540 --warmup 32 --texture-mips --timings 3 --route
node examples/sponza-gi/check.mjs $player "$d/sponza.pack" "$d/walk"
```

Each mode starts cold after the still. The camera walks forward and back over two probe cells. The sun goes out on tick 161 and returns on 193. The camera cuts on 225. The sun turns at constant power on 258. Near vertical it turns sideways. Elsewhere it swaps sides at the same elevation. Keep the default single sample to isolate GI. Repeat with `--taa --filter-normals --contact` in a fresh directory to check history and contact shadows.

In the second run, compare `contact-194.png` and `contact-197.png` with `contact-224.png`. Inspect the 8 × 8 pixels starting at (520, 64) from the top left. The arch should brighten as the sun returns, without briefly getting darker than the surrounding stone. Compare the same frames for probes and off. This checks [how quickly light returns](../../docs/progress.md#renew-a-reflection-after-sunrise). A held frame cannot tell you if the final brightness is right.

To check [contact on the first frame](../../docs/progress.md#keep-contact-on-the-first-frame), look at the stone under the arch at (326, 111) and the orange drape at (282, 52). Compare `contact-192.png`, `contact-193.png` and `contact-194.png` against the matching `probes-` images. At tick 193 the traced image should still have contact shade. Repeat on the camera cut at 225. Check `occlusionTraced` and both `lightPoints` flags in `report.json`. A smaller view can switch to tracing every pixel, which waits one frame after a cut.

To check [recovery after a turn](../../docs/progress.md#refresh-the-view-ahead-after-a-sun-turn), compare `probes-257.png` just before it with `probes-265.png` and `probes-353.png`. Look at the colour in the upper arches and the shade between the drapes. In the single-sample view the arch should be close to the later frame by tick 265. With temporal antialiasing the image takes longer to settle. When comparing builds, use the same late frame for both and confirm the `off-` frames match.

The route runs for 354 ticks at a fixed 30 Hz simulation step and saves 34 PNGs per mode. Stay within 2,073,600 pixels. For a short walk, move `--target` farther away. The checker compares matching poses and light settings. For example, `265vs353` measures the eighth frame after the turn against a later frame. These differences measure recovery. With `--timings` each entry of `routeGpuMs` gives serialized GPU milliseconds for one tick before any screenshot readback. Inspect `light`, `scene`, `shade`, `resolve` and `total`. The optional shadow pass (`shade`) is part of scene time and can read zero when those timestamps are inactive. Use the recorded total. Older reports omit some passes. This excludes capture cost and does not measure live frame pacing.

With `--timings` the checker reports `gpuMs` by mode. Compare `gpuMs["probes.png"].firstDraw.light` across builds. The walk discards the field before tick zero. `fullWalk` covers all 354 ticks including the cold start. Use `worstTick` to find the first slowest frame in `routeGpuMs`. Compare `fullWalk.total.p95` with the frame budget. `remainingWalk` covers ticks 1–353 including cuts. `still` measures the fixed view after warmup. Each range gives frame count, mean, median, nearest-rank p95 and p99, and worst time. Without `--route` only `still` is available. Check `probes-000.png` and `contact-000.png` alongside the timings. Reusing an intersection should preserve both images. A [faster first draw](../../docs/progress.md#reuse-geometry-when-a-probe-step-rounds-away) can still exceed your frame budget. If the scene opens dark after updating the renderer, restage the player and its grid shaders from one build.

## Check a stationary camera

Repeat the route command with `--width 640 --height 360 --warmup 39` in place of its dimensions and warmup. Keep temporal sampling off. Under `route`, read `coldVsStill` for `probes.png`. This compares the initial route image with the still after 39 warmup draws at the same camera. `overEightPixels` counts pixels where at least one channel changed by more than eight RGB8 levels. Inspect the left edge of the curtain and the right folds. Compare `0vs32` too. A single phase can miss the flicker. See the [stationary test](../../docs/progress.md#keep-stationary-probes-stable) for measured values.

If import fails, check the two paths and extract the original glTF, BIN and PNG files again. If capture fails, keep the executable beside its staged shaders and credit file. Run `--help` for camera and lighting controls. Compare exposure, framing, settings and input hashes before comparing [results](../../docs/progress.md#measure-daylight-in-sponza).
