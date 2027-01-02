# Automatic exposure

The renderer meters each view on the GPU and adapts its exposure like an eye. Walk from a dark room into daylight and the image starts too bright, then settles. Without it, `Lighting::exposure` sets a fixed gain.

## Turn it on

The [starter](../examples/starter/template/main.cpp) uses it on Medium and High. Press **6** to switch it off and on. In your own loop, link `RaySynapse::device` and stage the shaders with `raysynapse_stage_pipeline(game)`, `raysynapse_stage_photometric(game)` and `raysynapse_stage_output(game)` in CMake.

```cpp
#include <raysynapse/device/pipeline.hpp>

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

| `gpu::Exposure` | Unit | Default | Range | What it does |
|---|---|---|---|---|
| `mode` | | `manual` | `manual`, `automatic` | Manual uses `Lighting::exposure` as the gain |
| `compensation` | EV | 0 | ±16 | +1 doubles the gain. See [high-key scenes](#high-key-scenes) for why the starter uses +1.8 |
| `minimum`, `maximum` | EV100 | −6, 18 | −20 to 30, ordered | Limits on the metered scene before compensation. −6 is a starlit night. Bright snow in sun is about 16 |
| `brighter` | 1/s | 3 | (0, 1000] | Rate when the scene gets brighter. The time constant is 1 / rate, so 0.33 s. A bigger change moves faster |
| `darker` | 1/s | 1 | (0, 1000] | Rate when the scene gets darker. 1 s, as eyes adapt to the dark more slowly |
| `low`, `high` | fraction | 0.1, 0.9 | at least 1% apart in [0, 1] | Share of metered pixels kept, from dark to bright. The darkest 10% and brightest 10% do not vote |
| `seconds` | s | 0 | [0, 3600] | Elapsed time since this view's previous frame. Zero holds the exposure |

The rates adapt alike at 30, 60 and 120 Hz.

### Read the exposure

`Pipeline::exposure()` returns the window's reading and `exposure(target)` a render target's. A reading has `ev100` in use with compensation, `gain` = 1 / (1.2 · 2^ev100), `metered` scene EV100 before limits and compensation, and the `frame` it belongs to. A manual view reports `Lighting::exposure`. Readings arrive one to three frames late.

`frame` counts every frame the view has drawn, in either mode, starting at 1. The window counts from the first frame of the `Pipeline`. A render target counts from the `setTargets` call that made it, and readings of the view it replaced are dropped. The GPU keeps the low 32 bits.

### Cuts and several views

A cut jumps straight to the target. A cut is the first frame, `ViewInput::cut`, `Pipeline::reset()`, a size change or a change of `Exposure::mode`. A change of mode also starts temporal history again. A change of lighting resets temporal history but keeps the exposure. Adapting never resets history. The window and each render target keep their own exposure, so a monitor in the scene does not pull the main view.

### High-key scenes

Metering makes every scene average out to mid-grey. A scene lit bright on purpose, like the starter's sunlit pale ground, comes out darker than its author lit it, and a night scene comes out brighter. Choose compensation from the exposure your art was lit for: run once at compensation 0, read `pipeline.exposure()->metered`, and set compensation = metered − log2(1 / (1.2 · `Lighting::exposure`)). A positive result brightens a high-key scene and a negative one darkens a night scene. The starter's +1.8 comes from this rule, so it opens at the brightness it had with a fixed exposure.

## Cost

- **At construction.** `Quality::outputPass` allocates two small buffers and the output pipelines. A frame with manual exposure and no HDR output takes the original path and draws the same pixels as without it.
- **Each automatic frame.** One RGBA16F image per view (8 bytes a pixel, created on first use and again on resize; the browser needs it only with lens or shutter blur, local bloom or a computed sky), a histogram dispatch over a quarter of the pixels, one 128-thread dispatch, a full-screen pass and a 32-byte readback.
- **No stalls.** Readbacks never wait. On D3D12 a frame whose readback slot is busy skips its copy.
- **Per view.** A histogram and reduction run for every metered view. Keep the same view ID across frames.

## Limits

- **Photometric raster only.** 1× and 4× scene samples, with or without temporal sampling and with or without the atmosphere. Ray tracing is refused, and the forward `Device` has no output pass.
- **Not with `Effects::measurement`.** It cannot be combined with automatic exposure or HDR output.
- **Pixels can differ in a browser.** Scripted runs draw the same pixels when the GPU keeps within three frames, which D3D12 guarantees and a browser normally does. A browser that delivers a reading later uses an earlier one, and that frame can differ by a code. Pin `ExposureMode::manual` when pixels must match across machines.
- **Bloom lags while adapting.** It follows the displayed gain one frame late.
- **The adapted state lives on the GPU.** A device reset or `Pipeline` rebuild starts from `Lighting::exposure`.

## When it fails

- **A value is rejected.** Every field of `gpu::Exposure` is checked. A rejected value throws `std::invalid_argument` naming the field before anything is recorded, and the last frame stays presentable.
- **`Quality::outputPass requires Quality::photometric`.** Create the pipeline with `photometric = true`.
- **`Quality::outputPass cannot be combined with Tracing::automatic or Tracing::required`.** Use raster, or leave `outputPass` off.
- **Measurement is refused.** `Effects::measurement` with automatic exposure or HDR output throws naming both. Switch to manual exposure for the measurement.
- **The exposure never moves.** Pass the frame time in `seconds`.
- **The image eases in after a teleport.** Set `ViewInput::cut` on that frame.
- **The scene looks too dark or too bright.** Set `compensation` as in [high-key scenes](#high-key-scenes).
- **Turn it off.** Set `effects.exposure.mode = gpu::ExposureMode::manual` to go back to `Lighting::exposure` on the next frame.

<a id="tests"></a>
[The exposure tests](engineering/measurements.md#exposure-91) check metering, adaptation and both backends.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](engineering/measurements.md#exposure-55) · [How it works](engineering/how-it-works.md#automatic-exposure)
