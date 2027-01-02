# Studio camera settings

Studio mode gives the [model viewer](../examples/model-viewer/viewer.hpp) camera a lens you set in millimetres, exposure in EV and a colour finish. Still and smoothly orbiting views gain clean edges from temporal anti-aliasing. It runs on the stock `raysynapse::gpu::Pipeline`.

## Use it

Studio starts off. The [Night Line](../examples/night-line/README.md#play-the-ten-second-take) launcher turns it on with four-sample photometric rendering. Start from a sharp frame, then set the lens and finish:

```cpp
viewer.setStudio(true);
viewer.setOptics(/*focalMm=*/50.0f, /*sensorHeightMm=*/24.0f, /*exposureEV=*/0.0f);
viewer.setFinish(/*filmic=*/true, /*temperature=*/0.0f, /*contrast=*/1.0f,
                 /*saturation=*/1.0f, /*bloom=*/0.0f, /*debug=*/0);
```

| Setting | Unit | Range | Default |
|---|---|---|---|
| `focalMm` | mm | 8 to 400 | `24 / (2 * tan(21°))`, about 31.26 |
| `sensorHeightMm` | mm | 2 to 120 | 24 |
| `exposureEV` | EV | -10 to 10 | 0 |
| `temperature` | | -1 to 1 | 0 |
| `contrast` | | 0.5 to 2 | 1 |
| `saturation` | | 0 to 2 | 1 |
| `bloom` | | 0 to 1 | 0 |
| `debug` | | 0 to 5 | 0 |

Values outside the range clamp. Non-finite values fall back to the default. The interactive controls allow 14 to 200 mm and ±4 EV, and the browser contrast slider stops at 1.8.

- **Field of view.** `verticalFovRad` computes `2 * atan(sensorHeightMm / (2 * focalMm))`, clamped to 2° to 150°. The default lens gives the default 42°. The orbit distance keeps the model framed (`kFramePadding = 1.22`).
- **Exposure.** `exposureEV` scales linear lighting by `2^exposureEV`.
- **Temporal anti-aliasing.** Studio uses `Sampling::temporal`, 32-sample Halton jitter (`period = 32`) and `effects.feedback = 0.9f`. Still views and smooth fixed-zoom orbits under a fixed light accumulate: `temporalSample` counts `1, 2, 3, ...` while `historyReset` stays false. Studio off uses `Sampling::single` with no jitter.
- **Finish.** `setFinish(...)` changes display grading only and keeps the temporal history. With Studio on, `applyStudioFinish` writes sanitised values to `Effects::finish`. With Studio off, `exposure` and `Effects::finish` are left untouched.
- **Stats.** `viewer.frameStats()` reports scene totals before culling plus `frameIndex`, `totalDraws`, `opaqueDraws`, `transparentDraws`, `totalTriangles`, `width`, `height`, `temporalSample`, `historyReset` and `studio`.

### Capture paths

[`CapturePath`](../examples/model-viewer/optics.hpp) samples normalised paths (`u` from 0 to 1) or discrete frames (`sampleFrame(frameIndex, frameCount)`). The presets are `makeTurntablePath`, `makeLightSweepPath` and `makeCutReelPath`, which snaps without blending at `cutBefore` boundaries. Call `viewer.resetHistory()` before a new take or when `pose.cut == true`.

### Stage camera takes

Press **T** in [Night Line](../examples/night-line/README.md#play-the-ten-second-take) to play a take. A [ShotTrack](../examples/model-viewer/shot-track.hpp) holds absolute eye and target positions on a 30 fps timeline that its [player](../examples/model-viewer/shot-player.hpp) shares with the clock hand and motes. The orbit waits while the take plays, free flight holds it, and the key light stays yours.

```cpp
model_viewer::ShotTrack track;
track.add({0, {0, 1, 4}, {0, 1, 0}, true});
track.add({60, {1, 1, 3}, {0, 1, 0}, false});
const auto pose = track.sample(15.5); // eye, unit forward and shot index
```

A **move** eases from the previous key with smoothstep. A **cut** holds the previous key until its frame, then changes shot at once. A shot change resets history even if playback skips the boundary, and so do stepping and seeking. For a matched still, lock the light, exposure and lens: a paused capture starts with fresh history, so it differs from an image accumulated in motion.

| Track rule | Limit |
|---|---|
| Keys | At most 256, through frame 108000, in increasing order, starting with a cut at zero |
| Positions | Finite, within ±10000 m |
| A move, with fixed +Y up | At least 1 cm of horizontal separation, and a vertical displacement at most 20 times the horizontal distance throughout |
| Sample times | Finite times clamp at the ends |

### Jitter compensation

The staged viewer turns on the experimental `raysynapse::gpu::Effects::recenter`, off by default, when Studio uses temporal sampling. It resamples the current colour at output pixel centres. It needs jittered photometric raster colour without atmosphere or measurement modes. Reset history when you switch it. Bloom samples the original grid, so check its energy separately.

## Cost

Depth and lens filters add work for each active pixel. The first three [presets](engineering/quality-plan.md) on ordinary models use one raster sample with photometric mode off. Cinematic requests four samples and photometric rendering. A stage requests four samples with photometric mode on, even with Studio off. Studio adds temporal sampling over those spatial samples.

## Limits

- **What resets history.** `setStudio`, `setOptics`, `setShadows`, `setQuality`, scene loads, viewport resizes, flight toggles, camera cuts, moving lights and `resetHistory()`. In a `Pipeline`, so does any change to `Effects` except `finish`, `exposure`, `fog` and the sun map's footprint (`center`, `extent`). `setFinish` keeps it. Thin wires still flash in a pan: see [keep thin detail in motion](lighting-motion.md#keep-thin-detail-in-motion).
- **Moving lights.** A change of light azimuth resets history to avoid smeared shadows and highlights (`continuousLighting = false`). Accumulation resumes once the light stops.
- **Fast camera moves reset history.** The `raysynapse::render::Renderer` inside `Pipeline` resets on a large jump in eye position, direction or field of view, and on any clip-plane change. Its eye threshold is in world units, so a large model can reset during a fast orbit. Zoom and distant free flight change the clip planes. The thresholds are in [how it works](engineering/how-it-works.md#camera-settings).
- **Single-frame fallback.** A rig that cannot keep vertex alpha with packed motion falls back to single-frame rendering.
- **Borrowed packet.** `Renderer::prepare` returns a reference to its own `FramePacket`, which the next `prepare` on the same instance overwrites. Copy the fields you need first. Separate `Renderer` and `Viewer` instances share no history.
- **Takes.** The example samples one time per draw. It has no roll, camera recording, lens blur or integrated shutter. The [lens control](engineering/lens-reference.md) is separate.

## When it fails

- **Smearing after your own edits.** Call `viewer.resetHistory()` after camera or scene edits made outside the viewer.
- **The build fails in `applyStudioFinish`.** It needs `Effects::finish` with assignable `{filmic, temperature, contrast, saturation, bloom, debug}` members. A missing member is a compile error, never a silent no-op.
- **A key is rejected.** An invalid `track.add` throws before it changes the track.
- **A frame request fails.** Interactive frame requests outside the track fail. Remove `--shot-frame` or the `shot` query parameter.
- **Restore neutral settings.** Call `viewer.setOptics(kDefaultFocalMm, kDefaultSensorHeightMm, kDefaultExposureEV)` and `viewer.setFinish(true, 0.0f, 1.0f, 1.0f, 0.0f, 0)`.
- **Turn it off.** `viewer.setStudio(false)` returns to single-frame rendering with a 42° field of view and zero feedback, without rebuilding the pipeline.

[Compiled example](../examples/model-viewer/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#camera-settings)
