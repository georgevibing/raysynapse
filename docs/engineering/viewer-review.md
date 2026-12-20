# Model viewer review CLI

Portable Node 24 CLI (`examples/model-viewer/review.mjs`, zero third-party dependencies) for grading [model viewer](../../examples/model-viewer/README.md) image captures, motion sequences, and per-frame GPU/CPU timing samples.

## Capture the railway hall

Use the [Night Line](../../examples/night-line/README.md) pack. The [measurement target](../../examples/model-viewer/metrics/CMakeLists.txt) calls the viewer at a fixed 1672 by 941 with no interactive UI and waits after each draw. Chromium still renders into a canvas. This does not measure display pacing. Asset load and device setup are separate.

Run the following in a Windows x64 PowerShell developer environment with Ninja, Slang and Emscripten on PATH. Use a test installation of Playwright with Chromium installed. Set `VIEWER_PLAYWRIGHT` to the absolute entry point of `@playwright/test` when it is outside this checkout. Only the test driver uses it.

```powershell
$tool = "examples/model-viewer/metrics"
$run = Join-Path $PWD "out/measure-01"
& "$tool/build.ps1" -SourceRoot $PWD.Path -OutputRoot $run
$players = @("--native", "$run/native/player", "--web", "$run/web/player")
$stage = @("--pack", "out/night-line/night-line.pack", "--stage", "examples/night-line/night-line.stage")
$looks = @("--variants", "default,studio,viewer,cinema")
node "$tool/runner.mjs" @players @stage @looks --out "$run/probe" --mode preflight
node "$tool/runner.mjs" @players @stage @looks --out "$run/take" --mode timing
node "$tool/convert.mjs" "$run/take"
node examples/model-viewer/review.mjs "$run/take/web-viewer.review.json" --compact
```

### Verify the mip inspector

Use the players and variables above. [The panel](../../examples/model-viewer/metrics/mip-panel.mjs) repeats one rectangular map at six scales and adds a masked copy and a single-level tile. It moves away and returns. Each tile centre must agree with the pinhole calculation to within one 8-bit code on both APIs.

```powershell
node "$tool/mip-panel.mjs" build "$run/panel"
foreach ($n in 1,4) {
    node "$tool/runner.mjs" @players --pack "$run/panel/panel.pack" --poses "$run/panel/poses.json" --out "$run/tiles$n" --mode capture --frames 5 --samples $n --variants debug7
    node "$tool/mip-panel.mjs" check "$run/tiles$n"
}
node "$tool/runner.mjs" @players @stage --out "$run/mip-timing" --mode timing --variants default,studio,debug7
```

The timing check rejects an all-grey proof frame. Pick a visible textured surface before timing. Use the [colour key](../finish.md#diagnostic-modes) to interpret the estimate.

### Verify the normal inspector

Build the metrics players above and [make the OPEN panel](import-report.md#keep-the-lettering-on-a-glowing-sign). This command checks a known +Z patch at the centre of the frame.

```powershell
node "$tool/runner.mjs" @players --pack out/open.pack --out "$run/normal-1" --mode control --frames 1 --trials 1 --warm 7 --variants default,debug6 --normal-center 0,0,1 --samples 1
```

Use `--mode preflight --samples 4` in a fresh directory for a timestamp check. The tiny 1× panel can take less than one browser timer step. Keep that run as an untimed image check. For pass costs use the hall above with `--variants default,studio,debug6 --route orbit --samples 4 --frames 360 --warm 60 --trials 3` and `--mode timing`. The supplied world vector must be unit length. The centre 3 × 3 pixels must match its encoding to one code value per channel. Omit `--normal-center` for a model whose central normal is unknown. The normal preflight always requires at least 100 unit-length samples, a visible response to the camera and, on a static pack, identical pixels as the light moves. The default control must still respond to light. Keep an insensitive view as a failed control and choose another pose before timing. Use `--mode capture` separately to inspect a whole motion path.

### Switch quality in motion

Build the [counter](../../examples/night-line/README.md#flip-the-counter-sign) web player with the hall, counter stage and sign rig. Use the Chromium setup above on RTX 4090 and a new output directory.

```powershell
node examples/model-viewer/review/quality-switch.mjs out/counter/web out/review-switch
```

The [driver](../../examples/model-viewer/review/quality-switch.mjs) opens the paused take at frame 35. It compares holding High with switching between High and Cinematic at the same camera times. Expect six matching images in each set and no new draw after a settled switch. Check the first differing pair under `high/` and `switch/` on failure. The check controls the source player's frame callback and requires an unminified build. Use the timing driver for performance.

### Exercise a failed resize

The [interactive viewer](../../examples/model-viewer/web/quality.mjs) can keep drawing after a failed resize if the renderer restores the previous pipeline. To check the failure without exhausting device memory, prepare a separate host copy. This [probe](../../examples/model-viewer/review/resize-probe.mjs) throws just before resizing the GPU pipeline to a width of 1184. The canvas has already changed size at that point. The normal viewer and renderer contain no injection switch.

Use the same counter files and Playwright setup as above in PowerShell with Emscripten active. Start with new output directories.

```powershell
node examples/model-viewer/review/resize-probe.mjs out/probe-src
emcmake cmake -S out/probe-src -B out/probe-web -G Ninja -DCMAKE_BUILD_TYPE=Release "-DRAYSYNAPSE_ROOT=$PWD" -DBUILD_TESTING=OFF
cmake --build out/probe-web --target model-viewer
Copy-Item out/counter/web/demo.pack,out/counter/web/demo.stage,out/counter/web/demo.rig out/probe-web/player/
node examples/model-viewer/review/resize.mjs out/probe-web/player out/review-failure probe
node examples/model-viewer/review/resize.mjs out/counter/web out/review-normal regular
```

The [route](../../examples/model-viewer/review/resize.mjs) starts at frame 35, changes the viewport from 1280 × 720 to 1184 × 840 and continues the take. The probe must warn and fit the old image within the new window. The regular player must use the requested size. Check the portrait and return captures, paused resize, preset switch, cut, held W in free flight and return to the take. The test drives callbacks and saves screenshots. It does not measure pacing. Never distribute the probe build.

### Check a live replacement

Build the [counter](../../examples/night-line/README.md#flip-the-counter-sign) and [curled ticket](../../examples/night-line/README.md#bend-the-ticket). Start with a web player copy containing the hall, counter stage and counter rig. Use the same Playwright setup as above and a fresh output directory.

```powershell
node examples/model-viewer/review/reload.mjs --player out/counter/web --stage examples/night-line/ticket.stage --rig out/ticket/arc/ticket.rig --out out/review-reload
```

The check serves the player locally and intercepts the replacement files in memory. It checks the original paused sign after a malformed rig, then changes to one playing clip and back to three without a page refresh. It records the adapter, four UI captures and a pair of clean frames. Look for an unchanged paused frame after refusal. Use actual hardware for review.

On Windows launch the counter using **copies** of the stage and rig. Pause the take, truncate only the copied rig and press **U**. The title should report a failure and **J/L** should still work. Replace both copies with the ticket files and press **U** again. Press **T** to watch the ticket. Leave the ticket stage in place and restore only the counter rig. The surface draw no longer exists, so **U** must refuse the pair. Restore the matching stage too, reload and use **M** to blend. See [the results](../progress.md#live-asset-replacement).

### Check a moving actor

Build the [counter sign](../../examples/night-line/README.md#flip-the-counter-sign) and use the same measurement players. In PowerShell keep the output folders fresh.

```powershell
$counter = @("--pack", "out/night-line/night-line.pack", "--stage", "examples/night-line/counter.stage", "--rig", "out/counter/counter.rig", "--route", "take")
node "$tool/runner.mjs" @players @counter --mode capture --frames 461 --capture-at 0,36,38,40,121,122,191,192,270,460 --variants viewer --out "$run/flip"
node "$tool/rig-bounds.mjs" "$run/flip/native-viewer-capture/frames.json"
node "$tool/rig-bounds.mjs" "$run/flip/web-viewer-capture/frames.json"
node "$tool/runner.mjs" @players @counter --mode timing --variants default,viewer --out "$run/flip-time"
```

The [checker](../../examples/model-viewer/metrics/rig-bounds.mjs) tests every row, including ticks without pictures. A negative overflow is space inside the scene bounds. It reports the first excessive excursion or change to the model box or shadow fit. Exit 1 means a failed control and 2 means invalid input. Rebuild and capture again if the rig fields are missing. Check contact and moving shadow quality separately. The camera take plays the first clip. Use the actual viewer for interactive clip changes.

For a timed camera take, add `--route take` to both runner commands. The ordinary 60 warmup and 360 measured ticks include both cuts. Use `--route take --mode capture --frames 601 --variants viewer --capture-at 0,96,193,194,195,385,386,387,600` for selected stills. The driver advances both players at 60 Hz. Tick 194 is authored frame 97. It independently checks the shader inputs, submitted eye and direction, stage time and cut resets without forcing manual cuts. A take cannot use `--poses`. The two independent preflight pairs still use orbit views to change the light or clock separately from the camera.

Choose a fresh output directory for each run. **default** disables history and finishing. **studio** enables temporal sampling alone as a control. **viewer** matches the ordinary Studio toggle. **cinema** is an additional warm grade test, separate from a qualified preset. Run `--mode capture --frames 120 --route light` in a fresh directory for a moving key. Avoid timing during captures or builds. Keep both failed and passing controls. The hardware driver checks for an RTX 4090, required counters, active lighting and time, and expected frame dimensions. A numerical pass leaves the [rest of qualification](../qualification.md) open.

### Locate a browser submission spike

Use the same inputs as [the moving actor test](#check-a-moving-actor). First time without instrumentation, then repeat with the queue trace.

```powershell
node "$tool/runner.mjs" @players @counter --api web --mode timing --variants viewer --out "$run/normal"
node "$tool/runner.mjs" @players @counter --api web --mode timing --variants viewer --trace --out "$run/traced"
```

Open `web-viewer-trial-0/frames.json` in each output. Match the slow tick and camera. Each traced row includes `queue.issued` in milliseconds since the Unix epoch, `writeBytes`, `writeCalls`, `writeMs`, `submitCalls` and `submitMs`. The two times measure synchronous JavaScript calls. The rest of `cpuMs` includes scene updates and command encoding. Requested bytes exclude textures. A bad source range or missing submission fails the run. Check the browser console and rebuild the measurement players if their manifest is stale.

Keep traced runs separate from acceptance results. Repeat with the order reversed and line up available GPU clocks, GPU passes and completion times before attributing an outlier. Remove `--trace` to disable these hooks. They never run in the interactive player.

### Find the slowest frames

After a completed timing or control run, inspect its directory without rerunning the player.

```powershell
$report = node "$tool/spikes.mjs" "$run/traced" --compact | ConvertFrom-Json
$report.trials[0].spikes.cpuMs.neighbors | Format-Table
$report.trials[0].clocks.queue
```

The [reader](../../examples/model-viewer/metrics/spikes.mjs) checks the camera route, timestamps, trial order, summaries and frame counts. It reports CPU submission, completion and available GPU peaks separately. `frameIndex` counts from the start of the file, `measuredIndex` from the end of warmup. Both start at zero. Inspect the two frames either side, all tied indices and the list above 33 ms. Check pass times and bytes before attributing a spike to a queue call.

If a run is incomplete, keep its evidence and rerun into a fresh directory. An absent measurement has no inferred value. Queue counters flagged as unalignable need a new trace. GPU timestamps give durations. Hardware clock frequency and a common wall-clock origin require separate evidence.

### Find a one-frame flash

Capture both players on the same route. Allow about 2.5 GiB for the two lossless sequences. The [comparison tool](../../examples/model-viewer/metrics/compare.mjs) uses the existing `pngjs` development dependency.

```powershell
node "$tool/runner.mjs" @players @stage --out "$run/flight" --route take --mode capture --frames 601 --variants viewer
node "$tool/compare.mjs" "$run/flight" viewer
```

Open the same `fileIndex.png` under `native-viewer-capture` and `web-viewer-capture` and step one frame either side. The report lists up to eight worst frames. At the first peak in reading order, `a` gives Windows RGB and `b` gives browser RGB. Coordinates start at the top left. The simulation `tick` can differ from the file number on custom schedules. `over2` and `over64` count a pixel once per frame when any RGB channel exceeds that absolute difference. Alpha is excluded. A small global RMS can hide a flash. A match can hide a shared error. Compare each player to a separate reference before choosing a fix.

Only a complete paired capture works. The tool checks the recorded route, submitted settings, frame order, size and decoded RGBA digests. If a frame is missing or changed, keep the old run and capture again into a fresh folder without `--capture-at`. Nothing changes in the player. A timing report still needs its own review.

### Measure the illuminated sign

Use the same PowerShell variables and the [fixed route](../../examples/night-line/marquee.json). Install NumPy and Pillow in a test environment for the offline measurement.

```powershell
node "$tool/runner.mjs" @players @stage --out "$run/marquee" --mode capture --frames 120 --variants viewer --poses examples/night-line/marquee.json
python examples/night-line/centroid.py "$run/marquee/native-viewer-capture"
python examples/night-line/centroid.py "$run/marquee/web-viewer-capture"
```

The [diagnostic](../../examples/night-line/centroid.py) compares 15 bulbs to their unjittered positions on the slow opening move. Inspect residual span, drift and the individual frames. Use the [motion comparison](motion-review.md) to localize differences and check return poses. This route is now a regression test. Reserve new motion for sign-off.

### Check the sign joint and return path

Repeat the capture with the [fanlight route](../../examples/night-line/fanlight.json). Keep the same pose file for both steps. The centroid script is calibrated for the marquee route only.

```powershell
$poses = "examples/night-line/fanlight.json"
node "$tool/runner.mjs" @players @stage --out "$run/fanlight" --mode capture --frames 120 --variants viewer --poses $poses
python examples/night-line/motion_review.py "$run/fanlight/native-viewer-capture" "$run/fanlight/web-viewer-capture" --poses $poses --thresholds 1,2,4,8,16,32,65 --compact --out "$run/fanlight/motion-review.json"
```

The threshold counts include equality. Read the 65 bucket for RGB differences greater than 64 codes. Check the cut at tick 67, the trim above the enamel through tick 74 and the bevel near (1259,545) on ticks 84–86. The camera returns to 59 earlier poses. The clock, motes and history can differ. This is a known regression case. Keep a separate unseen route for acceptance.

## Usage

Run from the repository root (no GPU required):

```sh
node examples/model-viewer/review.mjs manifest.json --out out/review-report.json
node examples/model-viewer/review.mjs compare ref.rgba cand.rgba --width 1280 --height 720
node examples/model-viewer/review.mjs compare ref.png cand.png --max-err 2 --p95-err 1 --min-psnr 45
node examples/model-viewer/review.mjs timing timing.json
node --test examples/model-viewer/review.test.mjs
```

Paths inside `manifest.json` resolve relative to the manifest directory. The CLI prints a machine-readable JSON report to `stdout` (`--compact` for single-line output).

### Manifest schema

```json
{
  "schemaVersion": 1,
  "preflight": {
    "entryPoints": [
      {
        "name": "model-viewer",
        "path": "out/viewer/player/model-viewer.exe",
        "expectedRevision": "a431ea6",
        "actualRevision": "a431ea6",
        "sourcePaths": ["examples/model-viewer/main.cpp"]
      }
    ],
    "target": {
      "adapterType": "hardware",
      "expected": { "backend": "d3d12", "quality": "standard", "width": 1280, "height": 720 },
      "actual": { "backend": "d3d12", "quality": "standard", "width": 1280, "height": 720 }
    },
    "evidence": {
      "camera": { "before": "ev/cam-a.png", "after": "ev/cam-b.png" },
      "tick": { "before": "ev/tick-0.png", "after": "ev/tick-1.png" },
      "featureOff": { "enabled": "ev/feat-on.png", "disabled": "ev/feat-off.png" }
    }
  },
  "images": [
    { "id": "hero", "reference": "captures/ref.png", "candidate": "captures/cand.png" }
  ],
  "motion": [
    { "id": "orbit", "reference": ["captures/r0.png", "captures/r1.png"], "candidate": ["captures/c0.png", "captures/c1.png"] }
  ],
  "timing": {
    "gpuBytes": 268435456,
    "gpuSource": "d3d12-timestamp-query",
    "trials": [
      { "id": "trial-1", "order": ["reference", "candidate"], "warmupFrames": 60, "gpuMs": [11.2], "cpuSubmitMs": [1.4] }
    ]
  }
}
```

Image entries accept a `.png` path, `{ "path": "frame.rgba", "width": W, "height": H }`, or in-memory `{ width, height, data }` when importing [review.mjs](../../examples/model-viewer/review.mjs) directly.

## What to expect

1. **Preflight fails early** before accepting any measured results:
   - **Entry points**: every entry point must reference an existing regular file with a valid 64-hex SHA-256 hash (computed from disk when hydrated, and matched against `expectedSha256` when provided), matching non-empty `expectedRevision`/`actualRevision`, and a positive `mtimeMs` not older than `sourcePaths`/`sourceMaxMtimeMs`.
   - **Target**: requires explicit `adapterType` (`"hardware"` unless `allowSoftwareAdapter: true`) and non-empty `expected` and `actual` objects containing at least `backend` and `quality`, with every `expected` field matching `actual`.
   - **Sensitive evidence**: `camera`, `tick`, and `featureOff` pairs must be at least `8x8` (and match `target.actual` dimensions when set), distinct across all three probes (no reused pair, response content hash, or response file path), and differ by at least `minEvidenceAbsRgb` (default `4`).
2. **Image and motion metrics**: reports per-pixel absolute RGB code error (`meanAbsRgb`, nearest-rank `p95AbsRgb`, `maxAbsRgb`), `worstCoordinate`, IEC sRGB-to-linear `linearPsnrDb`, and signed temporal difference error (`(cand[t+1] - cand[t]) - (ref[t+1] - ref[t])`) across motion steps. Rejects invalid sizes, mismatched dimensions, repeated pairs, and frozen motion frames.
3. **Timing budgets**: requires a known GPU timestamp query `gpuSource` (`d3d12-timestamp-query`, `vulkan-timestamp-query`, `vk-timestamp-query`, `metal-timestamp-query`, `opengl-timer-query`, `webgpu-timestamp-query`, or `gpu-timestamp-query`), unique non-empty trial `id`s, at least 3 warmed (`>= 60` warmup frames) trials in a fixed cohort strictly alternating forward and reversed order, and `>= 360` per-frame samples per trial with strictly positive (`> 0`) `gpuMs`. Default budgets check all-trial maxima and pooled percentiles: GPU p95 `<= 16.67 ms`, GPU p99 `< 20 ms`, CPU submit p95 `<= 4 ms`, CPU submit p99 `<= 8 ms`, GPU memory `< 1 GiB`. Missing, unknown, or CPU-inferred GPU timings are always rejected.

### Exit codes

| Code | Meaning |
| ---: | --- |
| `0` | Pass (`accepted: true`) |
| `2` | CLI usage error |
| `3` | Invalid input, bad image size, repeated pair, missing or inferred samples |
| `4` | Preflight failed (stale entry point, target mismatch, or insensitive evidence) |
| `5` | Image or temporal comparison threshold failed |
| `6` | Timing or GPU memory budget failed |
| `7` | Both image and timing checks failed |

## Limits

- Built-in PNG decoding supports non-interlaced 8-bit RGB (type 2) and RGBA (type 6) PNGs with strict chunk bounds and CRC-32 verification, dimension/pixel caps (`<= 16384` per side, `<= 33,554,432` pixels), and bounded zlib inflation (`maxOutputLength` capped to the expected scanline byte count); use raw RGBA buffers for other bit depths or color types.
- Nearest-rank percentiles are used for both pixel error histograms and frame timings.
- This tool grades captured outputs and JSON samples only; it does not launch the viewer or query GPU hardware. Synthetic coverage lives in `examples/model-viewer/review.test.mjs`.

## Recovery

- **Exit 4 (`MISSING_ENTRY_POINT` / `STALE_ENTRY_POINT` / `INVALID_TARGET` / `TARGET_MISMATCH` / `REPEATED_EVIDENCE` / `*_INSENSITIVE`)**: rebuild the viewer binary from the current revision so its file path, SHA-256, and mtime are valid, populate `adapterType`, `expected`, and `actual` target fields, and re-capture distinct `>= 8x8` camera/tick/feature-off probes before re-running.
- **Exit 3 (`MISSING_GPU_SOURCE` / `INVALID_GPU_SOURCE` / `MISSING_GPU_TIMING` / `GPU_INFERRED_FROM_CPU` / `DUPLICATE_TRIAL_ID` / `NON_ALTERNATING_ORDER` / `INVALID_SAMPLE`)**: label `gpuSource` with a known GPU timestamp query source, collect strictly positive per-frame GPU timestamps (never `0` or CPU submit times), assign unique trial IDs, and strictly alternate the same cohort forward and reversed across `>= 3` warmed trials of `>= 360` frames.
- **Exit 5 or 6**: inspect `worstCoordinate`, `worstSignedTemporalError`, and per-trial `p95Ms`/`p99Ms` (both `maxTrialP95Ms` and `pooledP95Ms`) in the JSON report to isolate the failing frame or trial spike.

## Compare a surface correction

Use the [stress rig and ink](../../examples/night-line/README.md#check-the-difficult-bend) and the two measurement players above. The control and comparison files must match apart from comments and one `rig-surface` line. The runner checks actual activation, camera and motion and compares captured output through the timing entry before the warmed trials.

```powershell
$fixture = "examples/night-line"
$pair = @("--pack", "out/night-line/night-line.pack", "--rig", "out/ticket/stress/ticket.rig",
          "--stage", "$fixture/ticket-control.stage", "--surface-stage", "$fixture/ticket-surface.stage",
          "--route", "take", "--variants", "viewer,surface", "--proof-at", "41")
node "$tool/runner.mjs" @players @pair --mode timing --out "$run/bend"
```

The two Studio views differ only in surface reconstruction. `--proof-at` is a zero-based tick in the submitted route. Choose a tick where the surface bends. To diagnose a failure, compare the clean and check images at that tick, verify the rig's draw number and run the offline checker before timing again. Omit the comparison stage and use `--variants viewer` for the control alone.
