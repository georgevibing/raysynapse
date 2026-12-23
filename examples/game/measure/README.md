# How much does a Night Shift frame cost?

Use the same 1920 × 1080 counter, split view and train departure to compare the forward Device and the photometric Pipeline. Target 60 frames per second on the RTX 4090. Record the exact adapter with every result. Other adapters are diagnostic and need their own measurements before making a claim.

## Measure the first download

Build [Night Shift for the web](../README.md#build-and-play) first. Use a fresh output folder per trial. Compare the shipped version to the same finishes applied at runtime.

```powershell
node examples/game/measure/run.mjs --backend web --renderer pipeline --adapter 4090 --mode check --limit-50mbps --out out/game-measure/baked
cmake -S examples/game -B out/game-web -DGAME_BAKE_WEB_SURFACES=OFF
cmake --build out/game-web --config Release --target game
node examples/game/measure/run.mjs --backend web --renderer pipeline --adapter 4090 --mode check --limit-50mbps --out out/game-measure/runtime
```

Check the screenshots match. Repeat with `--mode time` and fresh folders for timing. Compare `startupBodyBytes` and time to first submit. Restore `-DGAME_BAKE_WEB_SURFACES=ON` and rebuild. Keep `GAME_SURFACES=ON` for both.

The [Chromium download rule](https://chromedevtools.github.io/devtools-protocol/tot/Network/#method-emulateNetworkConditionsByRule) limits the local server connection to 6,250,000 bytes per second with no added latency. If this browser lacks the rule, update Chromium or omit the flag and label the result as loopback. Keep the two measurements separate.

## Keep both camera layouts ready

Compare a camera switch with and without a ready set of images. Use the same Pipeline player for both runs. Configure the Windows build with `cmake -S examples/game -B out/game -DGAME_KEEP_SPLIT_TARGETS:STRING=OFF` and run `cmake --build out/game` before this comparison. The browser starts with the active layout alone on a fresh build. To restore the Windows default, replace `OFF` with `AUTO`, rebuild and repeat the first command in a fresh output folder. Expect one layout at 1080p. [Automatic selection](../../../docs/night-shift.md#switch-cameras-without-rebuilding-targets) keeps the active layout alone for large views and low power.

```powershell
node examples/game/measure/run.mjs --adapter 4090 --renderer pipeline --mode check --out out/game-measure/active
node examples/game/measure/run.mjs --adapter 4090 --renderer pipeline --mode check --keep-split --out out/game-measure/keep
```

The two split images should match on each API. Compare `trials[].targets` in `report.json`. Look for `requested` and `ready` both true in the second run. The three entries in `bytes` are active, spare and total target image storage, in that order, on the last tick. D3D12 includes allocation padding. Every image takes 40 bytes per pixel. Reflections, the mirrored floor and the smoothing history add up to 140 more, as far as they fit. Shared textures, the window and overlap during replacement are separate.

At 1080p expect one layout request with reuse enabled and four for the short check with it disabled. During the full route expect one or five. The runner rejects `--keep-split` if reuse did not take effect. For timing, use `--mode time` with new folders and compare ticks 90 and 126. Choose `--backend web` or `--backend native` to isolate one player.

To change resolution on the same tick as the camera switch, add `--switch-scale` to the measurement command. The scripted route presses **V + 1** at tick 90 and **V + 2** at 126. At 1080p the player view changes from 1920 × 1080 to 720 × 810 per half and back. The HUD stays at the window size. The native player accepts `--measure-switch` and the browser accepts `?pipeline&measure=switch` for direct runs. The ordinary route still uses scale 1 throughout.

With reuse enabled the first new size replaces the set once. The player remembers the outgoing size for the return. Expect two layout requests including startup if the sizes fit. Check the first switch separately in the warmup samples. The second pass through the same cuts measures reuse. With reuse off expect five requests over a full run.

The monitor, player, split player and counter must all fit the 768 MiB target limit at 78 bytes per pixel. Every view but the monitor draws an image 1.5 times as wide and high at this size. If the set is too large or the adapter rejects its size, the original layout draws only the views needed for that frame. Resizing can allocate again. Turn the option off to save memory.

## Run a short comparison

Use Node 24 and the [Night Shift build](../README.md#build-and-play). Build both players from one revision. To build the optional native GPU probe, reconfigure the native build **before** the comparison. The timestamps remain off unless the player receives `--gpu-probe`.

```powershell
make game
make game-web
cmake -S examples/game -B out/game -DGAME_GPU_PROBE=ON
cmake --build out/game --config Release --target game
$env:PLAYWRIGHT_PATH = "C:\tools\qa\node_modules\playwright"
node examples/game/measure/run.mjs --adapter 4090 --mode check --out out/game-measure/views
```

Replace `4090` with part of the actual adapter name. The check rejects an unexpected adapter or a software fallback. Add `--low-power` to request the other adapter, for example `--adapter NAME --low-power --backend native`. The OS or browser may ignore that preference. A mismatch fails the run. On Windows choose the high-performance device for the two applications in Graphics settings before testing if necessary. See the [Playwright setup](../review.md#run-it). The native-only run has no Playwright dependency.

Check the saved split images at tick 291. Look for the key, monitor, clerk, HUD and counter camera. Verify that lighting and shadows actually change between renderers. The check verifies the renderer, split dimensions and win/reset sequence, records PNG hashes and rejects identical controls. The web check also validates the final render pass labels. Inspect the images before spending GPU time. A difference in hashes alone cannot tell you whether the image improved.

With exclusive use of the GPU, run the two commands sequentially.

```powershell
node examples/game/measure/run.mjs --adapter 4090 --mode time --out out/game-measure/pace
node examples/game/measure/run.mjs --adapter 4090 --mode probe --out out/game-measure/passes
```

- **time** measures ordinary offscreen native submission and headless browser animation callbacks. It requests no timestamp queries, frame captures or per-frame readbacks.
- **probe** measures native Pipeline and both browser renderers with extra instrumentation. The forward Device has no D3D12 query path. Probe data belongs in its own report. It cannot certify presentation pacing.
- Add `--runs 3` for repeated comparisons. The order alternates forward then Pipeline, Pipeline then forward, forward then Pipeline. Inspect every run and retain outliers. Keep the display refresh, power mode, drivers, compiler settings and background load fixed and record them beside the report.
- Use `--backend native` or `--backend web` to isolate one API. Select `--renderer pipeline` or `--renderer forward` for one path. For a nondefault build, point `--native` or `--web` at its **player** directory. Use a fresh `--out` for every command.
- `--strict` sets exit code 3 when measured thresholds are missed. Otherwise a completed measurement exits with 0 even on a miss. Setup, rendering and validation failures exit with 1. `--json` prints the report on stdout. Run `node examples/game/measure/run.mjs --help` for all options.

To compare the route signal, repeat a `--renderer pipeline` run with `--no-emitter-filter` in a fresh folder. Check `trials[].emitterFilter` for the configured setting. It does not indicate whether the lamp was small enough to filter on a given frame. Older players omit the field and cannot verify an explicit bypass.

## Inspect camera layers

Compare the same split frame on D3D12 and WebGPU. The second run counts surfaces covering each sample after cutouts and before depth testing. The monitor feed keeps its ordinary shading.

```powershell
node examples/game/measure/run.mjs --adapter 4090 --renderer pipeline --mode check --out out/game-measure/normal
node examples/game/measure/run.mjs --adapter 4090 --renderer pipeline --layers --mode check --out out/game-measure/layers
```

Check the legend and both camera images. In `report.json`, `settings.layers` records the request and `trials[].layersEnabled` confirms the player was still inspecting at the end. Missing or inactive reports fail the run. Rebuild both players from matching source if needed. Repeat with `--mode time` or `--mode probe` and fresh folders to measure the diagnostic itself. For the cost of ordinary gameplay, omit `--layers`. Layer count alone cannot predict shading cost.

## Compare printed finishes

Run both commands after the builds above. The first 57 ticks drop a parcel, sweep the flashlight and zoom. At 57 the player looks up and rejoins the shift. Split opens at tick 90. Both routes still need to win by the original deadline.

```powershell
node examples/game/measure/run.mjs --adapter 4090 --renderer pipeline --ticket matte --mode check --out out/game-measure/paper
node examples/game/measure/run.mjs --adapter 4090 --renderer pipeline --ticket gloss --mode check --out out/game-measure/ink
```

Inspect the ticket in both cameras. The runner compares `settings.ticket` with `trials[].ticketSurface` from the spawned parcel's material binding. Missing props and stale players fail the run. Repeat with `time` and `probe` in fresh output folders. Compare the same route with each finish. Omit `--ticket` to restore the usual route. For a single still use `--smoke 60 --ticket-run --varnish` or `?pipeline&smoke=60&ticket-run&varnish`.

## Compare a colour grade

Use the same Pipeline player for both checks. Look for a darker, warmer station in both halves of the second image. Check that the HUD stays legible.

```powershell
node examples/game/measure/run.mjs --adapter 4090 --renderer pipeline --mode check --out out/game-measure/original
node examples/game/measure/run.mjs --adapter 4090 --renderer pipeline --mode check --exposure -0.5 --temperature 0.25 --contrast 1.2 --saturation 1.25 --out out/game-measure/grade
```

Use any subset of the four controls with `--renderer pipeline` in `check`, `time` or `probe`. Omitted values default to 0 EV, temperature 0, contrast 1.13 and saturation 1.07. Supply each control once. In `report.json`, `settings.grade` records the request and `trials[].gradeEnabled` confirms it was active after the last frame. If activation is missing, rebuild both players from this revision before timing. Runs without grade options omit both fields.

## What to read first

Open `report.json`. Check the package hashes, adapter, browser, settings and trial order. Compare each trial's `summary.windows.all` and `misses`, then open the named sections to locate a stall. The raw per-trial JSON preserves samples and browser resource sizes. The runner fingerprints staged content before and after the batch. A dirty checkout's HEAD identifies its base revision only.

The player steps exactly 1/60 s per tick. The first 191 ticks visit the counter, toggle the flashlight and split, stir up dust, clear the shift and visit the clerk. Tick 191 resets the game. The following 720 ticks repeat the [normal smoke route](../README.md#test-without-a-player). Rendering continues through the reset, so one-time creation and repeated target changes remain distinguishable. Sections use measured tick numbers, starting at zero.

| Ticks | What to inspect |
| --- | --- |
| 0–89 | Counter, flashlight, the key |
| 90–125 | Split into two 960 × 1080 views, or 720 × 810 each with `--switch-scale` |
| 126–159 | Return to one view, dust on and off, the lever |
| 160–179 | Win and first movement of the train |
| 180–281 | Portrait and salute |
| 282–342 | Turn toward the platform |
| 343–719 | Train exit and the revealed skyline |

Use `night-shift.exe --pipeline --measure --size 1920x1080` or `?pipeline&measure` to run a player directly. Use `--forward` or `?forward&measure` for the control. Append `--smoke 292` or `&smoke=292` for the same warm split prefix. A prefix can have 1–912 ticks. The win check restarts with the game. Ordinary smoke commands retain their original route and length limits.

## Compare spotlight shadows

Add `--local-shadows`, `--compact-shadows` or `--hard-shadows` to a `--renderer pipeline` run and leave it off for the control. Use a new output folder for each run. The runner fails if the player reports no resident shadow pages and records the count in `trials[].shadowPages`.

## Budget for this route

The provisional GPU allocations below apply to **all views together** at native scale, including the 320 × 240 monitor. They total 16.67 ms. The monitor draws every third tick, so compare averages over whole groups of three. Report sums per tick, then take percentiles across ticks. Adding the p95 values from different passes would mix frames.

| Group | p95 target | Included work |
| --- | ---: | --- |
| Setup | 1.17 ms | Native work before the light interval. WebGPU clear or compute passes outside the other groups |
| Light | 3.00 ms | Directional light and reflective shadow map passes |
| Scene | 9.00 ms | Opaque and transparent shading or the forward draws |
| Resolve | 3.50 ms | Temporal resolve where enabled, display composition and HUD |
| Whole GPU sample | 16.67 ms | Sum of the observed GPU intervals, with p99 below 20 ms |

The CPU submission goal is p95 ≤ 4 ms and p99 ≤ 8 ms. Wall pacing is flagged above 16.67 ms p95 or at least 20 ms p99. Investigate every stall over 33 ms. The summary uses nearest-rank percentiles and records the worst tick and stalls for each section. The 1080p game route is a development check. The [release gate](../../../docs/qualification.md#the-shared-release-gate) has its own size, sample count, hardware, repeat and explicit allocation requirements. This tool cannot check the 1 GiB explicit payload limit.

### Meaning of the numbers

- **Startup** ends at the return of the first frame submission. Native starts on entry to the smoke host, before locating the pack and creating the session. Web starts at navigation time. These exclude process launch and do not wait for the display to scan out. Each web trial uses a new browser and a no-store loopback server without HTTP compression. The staged `game.data` body already uses gzip. `startupBodyBytes` sums [encoded response body sizes](https://www.w3.org/TR/resource-timing/#dom-performanceresourcetiming-encodedbodysize) completed by first submit, including HTML, scripts, Wasm and the scene data. The raw resources include the browser's separate transfer estimates. Measure real hosting, compression and network latency separately.
- **CPU** times the smoke call through command submission, including synchronous waits and driver work. **Wall** is the interval between consecutive submission returns. The first interval begins at the end of the reset tick. Native runs without a window or vertical sync. Browser callbacks follow Chromium's scheduler and can miss the wall goal even with fast GPU passes. Neither reports display latency.
- **Native probe** waits after each target and the final composite. Timestamps on the graphics queue are converted to milliseconds with the queue frequency. Targets use a separate query heap from direct draws. The summary adds their intervals and charges the final clear and HUD to resolve. Inter-submit waits, display pacing and CPU work are outside that GPU sum. `peakLocalVideoBytes` is the maximum sampled DXGI process usage in the local memory segment, including warmup. A zero reading means unavailable.
- **Web probe** requests the optional [timestamp-query feature](https://www.w3.org/TR/webgpu/#timestamp-query) in the review page. It adds beginning and end timestamps to each displayed render or compute pass, resolves the prior tick before the next tick reuses its slots, then copies and maps the results after playback. Each raw pair holds the pass label and elapsed milliseconds. Chrome can [quantize timestamps](https://developer.chrome.com/blog/new-in-webgpu-120#timestamp_queries_quantization), so a short pass can read zero. The sum excludes work outside passes, such as copies, queue gaps and browser composition. Peak GPU payload is unavailable. The two probe totals have different coverage.

### Failure recovery

Missing or ambiguous hardware, missing timestamp support, incomplete ticks, incorrect sizes or a missing win stop the affected run. Preserve the failed folder. For unavailable GPU queries run `--mode time` and report pass times as unavailable. If a browser fails, run its [ordinary player check](../review.md) first. If a pass exceeds its allocation, compare the affected section to the same section on the other renderer. Keep setup, submission, display pacing and instrumentation costs separate when deciding what to change.

Run the parser and observer tests without a GPU.

```sh
node --test examples/game/measure/metrics.test.mjs examples/game/measure/probe.test.mjs
```
