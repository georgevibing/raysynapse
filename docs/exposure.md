# Automatic exposure

A photometric `gpu::Pipeline` can meter each view on the GPU and adapt its exposure like an eye. Walk from a dark room into daylight and the image starts too bright, then settles. The default is manual: `Lighting::exposure` sets the gain, as before.

## Turn it on

```cpp
#include <engine/device/pipeline.hpp>

gpu::Quality quality{.photometric = true};
quality.outputPass = true; // Reserves the output pass. Nothing runs until a frame asks for it.
gpu::Pipeline pipeline(scene, config, quality);

gpu::Effects effects;
effects.exposure = {.mode = gpu::ExposureMode::automatic,
                    .seconds = frameSeconds}; // Time since this view's previous frame.
pipeline.draw(view, light, effects);

if (const auto reading = pipeline.exposure()) // Never waits. Empty until the GPU has finished one.
    std::printf("EV100 %.2f, gain %.4f\n", reading->ev100, reading->gain);
```

Pass your frame time in `seconds` every frame. Zero holds the exposure, so a host that forgets it sees the exposure move only at cuts.

Link `engine::device` and stage the shaders with `engine_stage_pipeline(game)`, `engine_stage_photometric(game)` and `engine_stage_output(game)` in CMake. The [starter](../examples/starter/template/main.cpp) uses this on Medium and High. Press **6** to switch it off and on.

## Controls

Every field is in `gpu::Exposure`. Rejected values throw `std::invalid_argument` naming the field. The previous frame stays drawable.

| Field | Unit | Default | Range | What it does |
|---|---|---|---|---|
| `mode` | | `manual` | `manual`, `automatic` | Manual uses `Lighting::exposure` as the gain |
| `compensation` | EV | 0 | ±16 | +1 doubles the gain. See [high-key scenes](#high-key-scenes) for why the starter uses +1.8 |
| `minimum`, `maximum` | EV100 | −6, 18 | −20 to 30, ordered | Limits on the metered scene before compensation. −6 is a starlit night. Bright snow in sun is about 16 |
| `brighter` | 1/s | 3 | (0, 1000] | Rate when the scene gets brighter. The time constant is 1 / rate, so 0.33 s. A rate, not a speed in EV/s: a bigger change moves faster |
| `darker` | 1/s | 1 | (0, 1000] | Rate when the scene gets darker. 1 s, as eyes adapt to the dark more slowly |
| `low`, `high` | fraction | 0.1, 0.9 | at least 1% apart in [0, 1] | Share of metered pixels kept, from dark to bright. The darkest 10% and brightest 10% do not vote |
| `seconds` | s | 0 | [0, 3600] | Elapsed time since this view's previous frame. Zero holds the exposure |

`Pipeline::exposure()` returns the window's reading and `exposure(target)` a render target's. A reading has `ev100` in use with compensation, `gain` = 1 / (1.2 · 2^ev100), `metered` scene EV100 before limits and compensation, and the `frame` it belongs to. A manual view reports `Lighting::exposure`. Readings arrive one to three frames late.

`frame` counts every frame the view has drawn, in either mode, starting at 1. The window counts from the first frame of the `Pipeline`. A render target counts from the `setTargets` call that made it, and readings of the view it replaced are dropped. The GPU keeps the low 32 bits.

## How it works

1. The scene passes store colour multiplied by a pre-exposure gain, as Frostbite does. The pre-exposure of frame n is the GPU reading of frame n − 3, or `Lighting::exposure` before there is one. Three frames is how far the GPU may run behind on D3D12, so the readings have arrived and the same frames store the same values on every run. If a reading is late the newest earlier one is used. Temporal history is multiplied by the ratio of this frame's pre-exposure to the last one's, so adapting never resets history.
2. The resolve writes the exposed linear image and its luminance into a view-sized RGBA16F image. Only the output pass reads it. While the view adapts, bloom is extracted at the gain the view displayed in the previous frame rather than at the pre-exposure, because the bloom knee is not linear.
3. A compute pass builds a 128-bin histogram of log2 luminance from −14 to 18 (2^−14 to 2^18 cd/m²), one vote per 2×2 pixel block. Black below 2^−14 does not vote. Each bin also sums where its votes fall inside it, so the mean is not limited to the bin width.
4. One 128-thread group forms the mean of log2 luminance between the `low` and `high` percentiles: EV100 = mean + log2(100 / 12.5). It clamps that to `minimum` and `maximum`, subtracts `compensation` and steps the view's state with `ev += (target − ev) · (1 − e^(−seconds · rate))`. The step is exact for any frame time, so 30, 60 and 120 Hz adapt alike. A cut jumps straight to the target.
5. The display pass multiplies by gain / pre-exposure and applies the [display finish](finish.md) or the default curve. A card that fills the view ends at 1 / 9.6 linear, which is code 87 without a finish.

A cut is the first frame, `ViewInput::cut`, `Pipeline::reset()`, a size change or a change of `Exposure::mode`. A change of mode also starts temporal history again, because the manual path cannot rescale history stored at an automatic pre-exposure. A change of lighting resets temporal history but keeps the exposure. The window and each render target keep their own exposure, so a monitor in the scene does not pull the main view.

### Why a trimmed histogram

| Approach | Used by | Result here |
|---|---|---|
| Plain mean of the brightest channel, blended by a fixed factor each frame | [Godot 4 `luminance_reduce.glsl`](https://github.com/godotengine/godot/blob/master/servers/rendering/renderer_rd/shaders/effects/luminance_reduce.glsl) | A lamp in 0.5% of a dark frame drags the mean far brighter. The blend factor ties speed to frame rate |
| Log-average luminance | Reinhard et al. 2002 and many engines | Steadier, but the lamp still moves it. In the CPU test a 14 EV emitter on 0.5% of the pixels shifts the log-average by more than 1 EV |
| Histogram with percentile trim (chosen) | Unreal Engine eye adaptation, [Lagarde & de Rousiers 2014](https://seblagarde.wordpress.com/wp-content/uploads/2015/07/course_notes_moving_frostbite_to_pbr_v32.pdf) §5.1 | The same emitter moves the card by 0.000 EV. Rates in 1/s keep the speed the same at any frame rate |

The 1.2 factor and K = 12.5 follow the saturation-based exposure in Lagarde & de Rousiers, section 5.1. The rates take Unreal Engine's default numbers (speed up 3, speed down 1) but as exponential rates in 1/s, where Unreal's are EV per second. The exponential step is exact at any frame rate and a large change closes faster than a small one. Unreal meters the bright end by default; here the trim is symmetric about the median, so a game that wants highlights to decide can raise `low` and `high`.

### High-key scenes

Mean metering makes every scene average out to mid-grey. A scene lit bright on purpose, like the starter's sunlit pale ground, comes out darker than its author lit it, and a night scene comes out brighter. Positive compensation restores a high-key scene. Measured at compensation 0 on the High preset, against each project's own fixed `Lighting::exposure`:

| Scene | Fixed exposure, EV100 | Mean of 10–90% | Highlights, 50–95% |
|---|---|---|---|
| Starter, opening view | −0.26 | 1.57, 1.8 EV darker | 1.74, 2.0 EV darker |
| District street at frame 540 | −0.26 | 0.43, 0.7 EV darker | 1.01, 1.3 EV darker |
| Night Shift concourse at frame 180 | −0.43 | −2.02, 1.6 EV brighter | −1.22, 0.8 EV brighter |

Weighting the highlights helps the night scene and makes both daylight scenes darker, so the default stays the trimmed mean. The starter's +1.8 is its metered EV100 minus its fixed exposure, 1.57 − (−0.26): automatic exposure then opens at the brightness the starter had before, and still adapts from there. A game should choose its compensation the same way, from the exposure its art was lit for. Run once at compensation 0, read `pipeline.exposure()->metered`, and set compensation = metered − log2(1 / (1.2 · `Lighting::exposure`)). A positive result brightens a high-key scene and a negative one darkens a night scene.

## Cost and limits

- `Quality::outputPass` allocates two small buffers and the output pipelines at construction. A frame with manual exposure and no HDR output takes the original path and draws the same pixels as without it.
- An automatic frame adds one RGBA16F image per view (8 bytes a pixel, created on first use and again on resize), a histogram dispatch over a quarter of the pixels, one 128-thread dispatch, a full-screen pass and a 32-byte readback. Readbacks never stall. On D3D12 a frame whose readback slot is busy skips its copy.
- Photometric raster only: 1× and 4× scene samples, with or without temporal sampling and with or without the atmosphere. A non-photometric `Pipeline` throws `Quality::outputPass requires Quality::photometric`. Ray tracing throws `Quality::outputPass cannot be combined with Tracing::automatic or Tracing::required`. The forward `Device` has no output pass.
- `Effects::measurement` cannot be combined with automatic exposure or HDR output and throws naming both.
- Scripted runs draw the same pixels when the GPU keeps within three frames, which D3D12 guarantees and a browser normally does. A browser that delivers a reading later uses an earlier one, and that frame can differ by a code. Pin `ExposureMode::manual` when pixels must match across machines.
- Bloom while adapting follows the displayed gain one frame late. At the strongest bloom the halo differs from a fixed exposure at the same gain by 0.14 codes RMS and 2 codes at most in kit-check, where extracting at the pre-exposure differed by 0.53 and 8.
- The adapted state lives on the GPU. A device reset or `Pipeline` rebuild starts from `Lighting::exposure`.

## Recovery

Set `effects.exposure.mode = gpu::ExposureMode::manual` to go back to `Lighting::exposure` on the next frame. A rejected `Exposure` throws before anything is recorded and the last frame stays presentable.

## Tests

- `engine-output-tests` checks metering, adaptation at 30, 60 and 120 Hz, the tone curve and encoding against double-precision references. It runs in `make check`.
- `kit-check <new folder> --exposure --debug` then `node examples/kit-check/check.mjs --exposure <folder>` checks the GPU on Windows: metering, adaptation, jittered temporal history while adapting and after manual, automatic and HDR switches against fresh references, bloom while adapting, per-target readings and a target swap, 4× samples, the atmosphere and the refused ray-traced combination. `node examples/kit-check/check.mjs --exposure --web <player> <new folder>` checks Chromium. `--agree <folder> <folder>` compares the two backends' readings, which must be within 0.05 EV.
