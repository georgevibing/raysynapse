# Studio optics and temporal rendering

Opt-in studio optics and temporal anti-aliasing for [`model_viewer::Viewer`](../examples/model-viewer/viewer.hpp) on the stock `engine::gpu::Pipeline`. Studio mode starts off for the regular camera. The Night Line launcher requests Studio with four-sample photometric rendering.

## Usage

```cpp
viewer.setStudio(true);
viewer.setOptics(/*focalMm=*/50.0f, /*sensorHeightMm=*/24.0f, /*exposureEV=*/0.0f);
viewer.setFinish(/*filmic=*/true, /*temperature=*/0.0f, /*contrast=*/1.0f,
                 /*saturation=*/1.0f, /*bloom=*/0.0f, /*debug=*/0);
```

- **Physical FOV and auto-frame:** `verticalFovRad` computes `2 * atan(sensorHeightMm / (2 * focalMm))`. Default optics (`sensorHeightMm = 24`, `focalMm = 24 / (2 * tan(21°)) ≈ 31.26 mm`) match the `42°` default vertical FOV. The viewer evaluates the ratio and arctangent in double precision and rounds the result once. This keeps the recorded 31.26 mm lens matched across the tested Windows and browser players. Orbit distance scales with FOV and aspect so the model bounds stay framed (`kFramePadding = 1.22`).
- **Exposure:** `exposureEV` scales linear lighting exposure by `2^exposureEV`.
- **Temporal AA:** When studio mode is on, `Viewer` uses `Sampling::temporal`, 32-sample Halton jitter (`period = 32`), and `effects.feedback = 0.9f`.
- **Finish:** `setFinish(...)` updates display/inspector grading only and does **not** reset temporal history in `Viewer`. When studio mode is on, `applyStudioFinish` writes sanitized values to `Effects::finish`; when off, `Effects::finish` is left untouched.
- **Stats:** `viewer.frameStats()` reports scene totals before culling and frame metadata including `frameIndex`, `totalDraws`, `opaqueDraws`, `transparentDraws`, `totalTriangles`, `width`, `height`, `temporalSample`, `historyReset`, and `studio`.
- **Capture paths:** [`CapturePath`](../examples/model-viewer/optics.hpp) samples normalized paths (`u` in `[0, 1]`) or discrete frames (`sampleFrame(frameIndex, frameCount)`). Presets: `makeTurntablePath`, `makeLightSweepPath`, and `makeCutReelPath` (snaps without blending at `cutBefore` boundaries). Call `viewer.resetHistory()` before a new take or when `pose.cut == true`.

## Expected behavior

- **Studio off:** `Sampling::single`, no jitter, `feedback = 0`, `42°` vertical FOV, and unmodified `exposure` and `Effects::finish`.
- **Studio on:** Stationary and smooth fixed-zoom orbiting views with a fixed light accumulate samples (`temporalSample` increments `1, 2, 3, ...`, `historyReset == false`).
- **History invalidation:** `setStudio`, `setOptics`, `setShadows`, `setQuality`, scene loads, viewport resizes, flight toggles, camera cuts, moving lights (`continuousLighting = false` and azimuth change detection), and `resetHistory()` invalidate history. `setFinish` does not. Since 20 December 2026 a `Pipeline` also keeps history when only the sun map's footprint moves (`Effects::center` and `extent`, which follow a player or camera every frame): any other change to `Effects` except `finish`, `exposure` and `fog` still restarts it. Thin wires still flash in a pan: see [keep thin detail in motion](lighting-motion.md#keep-thin-detail-in-motion).

## Stage camera takes

Play [Night Line](../examples/night-line/README.md#play-the-ten-second-take) with **T**. A [ShotTrack](../examples/model-viewer/shot-track.hpp) describes absolute eye and target positions. The [player](../examples/model-viewer/shot-player.hpp) advances a separate 30 fps timeline at fractional display times. The clock hand, motes and camera share this time. The orbit and its animation clock wait while the take is active. Free flight holds the take. The key light remains independently controllable.

Each `move` eases from the preceding key with smoothstep. A `cut` holds the previous key until its frame and changes shot index immediately. The viewer resets history on a shot change even if playback skips the boundary. Stepping and explicit seeks also discard history. For a matched still, lock the light, exposure and lens. A paused capture starts with fresh history and will differ from an image accumulated in motion.

```cpp
model_viewer::ShotTrack track;
track.add({0, {0, 1, 4}, {0, 1, 0}, true});
track.add({60, {1, 1, 3}, {0, 1, 0}, false});
const auto pose = track.sample(15.5); // eye, unit forward and shot index
```

The example accepts at most 256 keys through frame 108000 in increasing order, starting with a cut at zero. Positions must be finite within ±10000 m. Fixed +Y up requires at least 1 cm horizontal separation and a vertical displacement at most 20 times the horizontal distance throughout a move. An invalid addition throws before changing the track. The sampler clamps finite times at the ends. Interactive frame requests outside the track fail. Remove `--shot-frame` or the `shot` query parameter to recover.

The distinction between cuts and continuous motion follows [Sequencer camera cuts](https://dev.epicgames.com/documentation/en-us/unreal-engine/cinematic-camera-cut-track-in-unreal-engine). The [pbrt camera interface](https://www.pbr-book.org/4ed/Cameras_and_Film/Camera_Interface) separates pose at sample time from lens and shutter integration. This example samples one time per draw. It has no roll, camera recording, lens blur or integrated shutter. The [lens control](engineering/lens-reference.md) remains separate.

## Jitter compensation

The staged viewer enables the experimental `engine::gpu::Effects::recenter` when Studio uses temporal sampling. The default is off. This path requires jittered photometric raster colour without atmosphere or measurement modes. Reset history when switching. The [resolve shader](../engine/device/shaders/resolve.slang) evaluates the current HDR colour at output pixel centres using a 16-tap separable Catmull–Rom filter clamped to the four enclosing samples. Depth stays unfiltered. Motion already compensates for jitter changes. Bloom samples the original grid, so test its energy separately.

The [comparison](progress.md) keeps the uncorrected and bilinear controls. Background reading includes [Yang, Liu and Salvi](https://www.leiy.cc/publications/TAA/TemporalAA.pdf), [Playdead’s implementation](https://github.com/playdeadgames/temporal/blob/master/Assets/Shaders/TemporalReprojection.shader) and [FidelityFX reconstruction](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/super-resolution-temporal/).

## Recovery

- Call `viewer.resetHistory()` after external camera or scene edits.
- Call `viewer.setStudio(false)` to return to single-frame rendering (`42°` FOV, zero feedback) without rebuilding the pipeline.
- Restore neutral settings with `viewer.setOptics(kDefaultFocalMm, kDefaultSensorHeightMm, kDefaultExposureEV)` and `viewer.setFinish(true, 0.0f, 1.0f, 1.0f, 0.0f, 0)`.

## Verification

Build and run [`examples/model-viewer/optics-tests.cpp`](../examples/model-viewer/optics-tests.cpp) against `engine::render` (C++23 + GLM, CPU-only). Use the [capture guide](engineering/viewer-review.md) for device checks and consult the [test log](progress.md) for open comparisons.

## Cost

Depth and lens filters add work for each active pixel.

## Limits

Start from a sharp frame before changing the lens.

- **Required `Effects::finish` contract:** `applyStudioFinish` requires `Effects::finish` with assignable `{filmic, temperature, contrast, saturation, bloom, debug}` members. Missing members fail to compile rather than silently falling back to a no-op.
- **Sampling:** The first three [presets](engineering/quality-plan.md) on ordinary models use one raster sample with photometric mode off. Cinematic requests four samples and photometric rendering. A stage requests four samples with photometric mode on, even with Studio off. Studio adds temporal sampling over those spatial samples. A rig that cannot preserve vertex alpha with packed motion falls back to single-frame rendering.
- **Parameter clamping:** These are C++ limits. The interactive controls restrict focal length to 14–200 mm and exposure to ±4 EV. The browser contrast slider stops at 1.8. Non-finite inputs fall back to defaults; finite out-of-range inputs clamp to:
  - `focalMm`: `[8, 400]` mm (default `24 / (2 * tan(21°)) ≈ 31.26 mm`)
  - `sensorHeightMm`: `[2, 120]` mm (default `24 mm`)
  - `exposureEV`: `[-10, 10]` EV (default `0 EV`)
  - Vertical FOV: `[2°, 150°]`
  - `temperature`: `[-1, 1]` (default `0`), `contrast`: `[0.5, 2]` (default `1`), `saturation`: `[0, 2]` (default `1`), `bloom`: `[0, 1]` (default `0`), `debug`: `[0, 5]` (default `0`)
- **Moving lights:** Light-azimuth changes reset temporal history to avoid shadow/specular smearing; accumulation resumes once the light stops.
- **`Renderer` motion and clip-plane resets:** `engine::render::Renderer` (constructed by `Pipeline` with default `CutPolicy`) resets history when eye movement exceeds `0.25` world units/frame (fixed world-space threshold, so large-radius models can reset during fast orbit), direction dot `< 0.94`, `|ΔfovY| > 0.02`, or `nearClip`/`farClip` changes. `makePerspective` keeps clip planes bitwise constant during fixed-zoom orbit and close free flight; zoom changes or distant free flight update clip planes and reset history.
- **Packet aliasing and multi-instance use:** `Renderer::prepare` returns a borrowed reference to its internal `FramePacket` overwritten by the next `prepare` on the same instance; copy needed fields before calling `prepare` again. Distinct `Renderer` / `Viewer` instances hold independent state and do not share mutable history.

[Compiled example](../examples/model-viewer/main.cpp) · [How this was measured](progress.md)
