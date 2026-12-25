# Review The Last Coal

Use the [review runner](run.mjs) to compare the native and WebGPU players at 1672 × 941 with 4× MSAA. The runner checks one example against the [shared qualification limits](../../../docs/qualification.md). It does not certify reuse, memory use or visual quality.

## Check the live mix

Build with `make coal-web`. Run `node examples/last-coal/review/audio.mjs` with Google Chrome installed and the Playwright setup below. Set `VIEWER_CHANNEL=chromium` to use Playwright's own browser. It runs the live player with browser output muted. It checks startup without MP3 requests, two failed downloads, retry, all four tracks, signal level, wind response, pause, restart, the three sound modes and the switch to video. It blocks the video download. The separate [recording check](../audio/README.md#rebuild-the-soundtrack) uses FFmpeg.

## Run a matched check

From the checkout root, install the pinned Node dependencies with `pnpm install --frozen-lockfile`. Rebuild both players from the same revision. The default player directories are `out/coal-native/player` and `out/coal-web/player`. Pass `--native DIR` or `--web DIR` to select other builds.

For browser runs, make Playwright and its Chromium installation available locally. Set `VIEWER_PLAYWRIGHT` to an absolute path to the Playwright module if `@playwright/test` is unavailable. The runner launches a separate Chromium instance, serves only its recorded player files on a temporary loopback port and closes both when the batch finishes. Use `--headed` to see the browser. Windows and Chromium must both select the RTX 4090.

```sh
node --test examples/last-coal/review/checks.test.mjs
node examples/last-coal/review/run.mjs --mode capture --out out/coal-check
node examples/last-coal/review/run.mjs --mode timing --out out/coal-timing
```

The first command needs no GPU. Each player run requires a fresh output directory with an existing parent. Use `--api native` or `--api web` to isolate one backend. The default runs both in sequence. Use `--mode all` for captures followed by timing on each backend, or `--mode preflight` for only the timing controls.

Inspect `summary.json` and the lossless images in each backend directory. A missing player, unsupported timestamp query, changed build, failed image control or missed timing limit yields a nonzero exit. Earlier evidence stays in place. Correct the problem, rebuild when necessary and use a new destination. The tool changes no player preferences.

## Compare the water

Build both players and set up Playwright as above. Pick a fresh directory per command. Use these commands for the low angle, timing at both distances and a complete motion comparison.

~~~sh
node examples/last-coal/review/water.mjs --out out/review-water --mode capture --shore --held-orbit=-.927
node examples/last-coal/review/water.mjs --out out/perf5 --mode timing
node examples/last-coal/review/water.mjs --out out/perf-shore --mode timing --shore
out/coal-native/player/last-coal.exe --sequence out/film-native --film
node examples/last-coal/review/motion.mjs --native out/film-native --out out/film-web --film
~~~

Both variants use the grain burn, scattering and heat distortion. [The runner](water.mjs) changes only the water setting, including the shallow basin. It checks active pixels at tick 420 on the timing path before collecting three pairs of 360 frames per backend after 60 warm ticks. Inspect the hidden and repeat comparisons, the held orbit and the three consecutive gust frames. The 540-frame comparison uses 120 extra warm ticks and records both camera cuts and continuous motion. Keep the 1672 × 941 sequence separate from the [UHD export](../README.md#record-the-film).

## Compare the wood and flame

Start from the same directory and browser setup as the matched check above.

~~~sh
node examples/last-coal/review/hearth.mjs --out out/hearth --mode all --held-orbit 2.71828
out/coal-native/player/last-coal.exe --sequence out/fire-sequence --hearth --scatter --refraction
node examples/last-coal/review/motion.mjs --native out/fire-sequence --out out/web-sequence
~~~

Use fresh output directories. The first command compares the original burn with both optics, the new burn alone and all three controls together. The stills include each optical switch off, the original fully disabled path, a repeat, the hidden volume, gust, fuel cutoff, cooling, linear advection, a close-up and a second angle. A switch must change pixels in the ordinary view, while repeat and hidden pairs must be exact. A changed pixel proves the control ran. Inspect the result separately.

The second and third commands render 360 frames each at 30 Hz, with two simulation steps per frame. Keep the unaltered images for motion review. The browser check records adapter and player fingerprints, verifies tick and fuel, and saves per-frame SHA-256 and SDR differences in `frames.json`. Check the gust reversal at frames 192–193, the last flame around 332–335 and the faint remaining smoke. Screenshots cannot measure frame pacing.

For a denser numerical reference copy the Windows player into a new directory. Recompile both `meshPS` and `compositePS` from `examples/last-coal/coal.slang` with the original build flags and `-DCOAL_STEP=0.072`. The override sets a fixed ray step in cells in the new burn. The standard path takes 0.144-cell steps around the reaction zone and blends up to 0.48 cells farther out. Render the same views using `--api native --mode capture --native PATH_TO_COPY`. A denser ray tests integration of the same simulated fields. It cannot validate the chemistry or a different exposure.

## Compare optics

Build both players and use the same Playwright setup as above. Pick a fresh output directory.

```sh
node --test examples/last-coal/review/optics.test.mjs
node examples/last-coal/review/optics.mjs --mode capture --out out/coal-optics
node examples/last-coal/review/optics.mjs --mode timing --out out/coal-optics-timing
```

The [runner](optics.mjs) compares the original lighting and shimmer, scattering alone, refraction alone and both at tick 100. It then disables both on a paused redraw. Recovery and the hidden mode 1 pair must match exactly. Inspect the elevated view and the gust at ticks 123–125 for foreground bleed, flicker and lost detail. These are consecutive simulation ticks replayed from the start. Review longer live motion separately.

Use `--reference out/coal-check` with capture or all mode to require exact RGB agreement with the previous runner's `high.png` on each API. Use the same camera and build assets. The comparison reads `high.json` and records the image hash. Use `--held-orbit RADIANS` to add a fresh angle.

Timing mode first captures tick 420 through the actual timed path for all four settings. Each switch must produce a change above one code both alone and with the other switch active. Three trials per setting then alternate forward and reverse order, using the limits below. Inspect `summary.json` for paired differences against the baseline. Use `--mode preflight` for just the timing controls or `--mode all` for the full check.

For manual browser captures add `?manual`, call `window.coal.set({scatter:true,refraction:true})`, then `window.coal.draw(false)` on a populated frame. For native recovery use `--capture recovered.png --ticks 100 --scatter --refraction --recover-optics`.

## Restart in place

Run `node examples/last-coal/review/restart.mjs` after building the web player. It compares tick 100 on first entry and after a wind, fuel and camera change followed by Restart. It requires exact RGB agreement with 0, 1, 1,024 and 65,536 ordered slots and 256 dense slots. Where timing queries are available it also checks that pre-restart rows are gone.

The final two pages interrupt the first shader and texture requests, then hold one shader unavailable. Expect one retry per failed download. If the second attempt fails, the recording button replaces the live controls.

## Check mesh agreement without a GPU

Run this separately from image comparisons. Use an x64 Visual Studio Developer PowerShell at the checkout root and rebuild the web player from the same source. The commands reuse the native CMake build’s GLM include path.

```powershell
New-Item -ItemType Directory -Force out/coal-mesh | Out-Null
$glm = (Select-String '^glm_SOURCE_DIR:STATIC=(.+)' out/coal-native/CMakeCache.txt).Matches[0].Groups[1].Value
cl /nologo /std:c++latest /permissive- /Zc:__cplusplus /EHsc /O2 /DNDEBUG "/I$glm" /Foout\coal-mesh\review.obj /Feout\coal-mesh\mesh-dump.exe examples\last-coal\review\mesh-dump.cpp
if ($LASTEXITCODE -ne 0) { throw 'Mesh build failed' }
node examples/last-coal/review/mesh.mjs --native out/coal-mesh/mesh-dump.exe --web out/coal-web/player
```

The [native helper](mesh-dump.cpp) generates the brazier from the same header as the native player. The [comparison](mesh.mjs) reads the web player’s Wasm mesh directly in Node. It requires identical vertex and triangle counts, indices and material IDs, and reports the first vertex displaced by more than 0.1 mm. The check borrows the model limits of 0.1 mm and 0.5° from the qualification guide and allows 0.0001 absolute error per UV and linear colour component for this example. A mismatch exits nonzero. Check that the builds match and that each random draw in the generator is sequenced explicitly. A shared seed alone cannot control argument evaluation order across compilers.

## What to inspect

| Pair or control | Check |
| --- | --- |
| Slab at tick 1 | At each pixel, compare decoded RGB to the double-precision emitting segment plus 0.2 background. The zero-extinction half should be (153, 102, 64) and the absorbing half (83, 51, 27), within one UNORM code. |
| Filter and opaque blocker at tick 1 | The stack places an absorbing foreground in front of a clear emitter. A blocker covers the emitter on the right. Expect (93, 62, 39) and (6, 14, 25) within one code. |
| High, linear, hidden and off at tick 100 | Confirm a visible response to scalar interpolation and to the effect. Compare Hidden to Off exactly. |
| High and off repeats | Rebuild each state in a fresh process or page. Every RGB code must repeat exactly on its own backend. This checks fresh replay. Test in-place reset separately. |
| Still and gust at tick 124 | A gust begins at tick 100 and peaks at 124. Check plume direction, light on the rim and contact with the logs. |
| Lit and cut at tick 160 | Cut the fuel at tick 120. Check that the flames recede while smoke continues to move. |

For a held-out view, add `--held-orbit RADIANS` to a capture or all run only after tuning. This records a further gust frame from the specified azimuth. The operator supplies the angle so the unseen view need not appear in the source. It is a single frame. Review continuous motion independently.

For each active comparison the runner rejects a control that changes no pixel by more than one code. This is a sensitivity check. Inspect the magnitude and location of changes manually. Cross-API comparisons use decoded RGB, reporting mean absolute error, RMS error, p99 and peak channel error, the first worst pixel, and changed pixel counts. Investigate every visible mismatch. Build file hashes in `inputs.json` identify the programs and shaders used.

For a closer look at heat distortion use `node examples/last-coal/review/optics.mjs --plume --out out/plume`. This captures 24 adjacent ticks per variant on each backend. Compare `baseline-116.png` against `refraction-116.png`, then follow each pair through tick 139. The raised camera looks across the log edge and cobbles. Keep scattering off. Check for foreground colour pulled across the edge, a sharp shift at a cell boundary and flashes on the paving. This sequence tests sensitivity and does not establish physical accuracy.

## Timing scope

Each backend starts its timing batch with three separate 420-frame endpoint probes through the timing entry points. Those runs include a capture and their CSV files are excluded from trial statistics. A missing high/linear or high/off response stops that backend before measurement.

Detailed uses mode 5 and Linear uses mode 4. Both keep the same midpoint trace, rolling flow and boundary conditions. Only the scalar interpolation changes. Off skips simulation, light reduction, particle sorting, particle draw and volume integration. It retains the static mesh, material shaders and allocations. Hidden runs the simulation but suppresses its visible contribution. The two images must match exactly.

The runner rotates the order of high, linear and off across three trials per variant. Increase repetitions with `--trials N` up to 30. Each trial starts in a fresh process or page, displays all 420 frames and measures ticks 61–420. No frame capture runs in a measured trial.

- Native submission starts after the host tick and frame-slot wait. Web submission includes the Wasm tick. Neither measures display latency.
- Native CSV contains simulation, opaque, volume and CPU submission milliseconds for the 360 measured frames. The runner sums GPU passes per frame before computing percentiles.
- Browser JSON preserves all 420 rows as simulation, combined draw, total GPU and CPU submission milliseconds. A queue completion wait every six frames bounds outstanding work. Timestamp mapping occurs once after the final draw.
- Trial files give nearest-rank p50, p95, p99 and maximum, plus every measured GPU or CPU submission stall over 33 ms. The summary includes paired p95 and p99 differences against both alternatives. Wall time includes setup and is separate from GPU time.

Each trial must meet GPU p95 ≤ 16.67 ms and p99 < 20 ms, CPU submission p95 ≤ 4 ms and p99 ≤ 8 ms. Keep unsupported timing, stalls, clock and memory checks, display pacing, prolonged replay and independent review open until separately investigated.
