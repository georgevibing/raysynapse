# Choose a viewer preset

Build the [viewer](../examples/model-viewer/README.md) from source. Start with the camera. Press **3**, then **4** and watch the lens rings. Open **Controls** in Chromium or read the Windows title for the applied shadow size, render size and sample count. **2** returns to the default. These settings last for the session.

| Key | Preset | Native `--quality` | Longest edge | Shadow edge | Regular scene |
|---|---|---|---:|---:|---|
| 1 | Performance (Low) | `performance` or `low` | 960 | 512 | 1× raster |
| 2 | Balanced (Standard) | `balanced` or `standard` | 1440 | 1024 | 1× raster |
| 3 | High | `high` | 2048 | 2048 | 1× raster |
| 4 | Cinematic | `cinematic` | 2048 | 2048 | 4× photometric MSAA if available |
| 5 | Reference | Unavailable | — | — | Reports the limitation and keeps the selected preset |

For a still, run `out/viewer/player/model-viewer.exe --quality cinematic --capture out/cinematic.png`. Repeat with `high` and another filename. **Y** toggles the [Studio finish and temporal sampling](optics.md) independently. [Night Line](../examples/night-line/README.md) requires four photometric samples in every preset. Its High and Cinematic images are equivalent. In the source viewer, switching between them updates the label and preserves a settled frame and the ongoing take. [Check both in motion](viewer-review.md#switch-quality-in-motion). Use keys 1 and 3 there to compare resolution and shadow budgets. Reference requires offline scene-linear integration and a convergence check. The command line rejects it.

## When a window resize fails

The interactive browser viewer keeps the last working resolution if the device restores the previous pipeline. It displays the actual size and fits the picture inside the window. Movement continues. Resize again or select another quality preset to retry. If restoration fails, reload the page at a smaller size. Startup, fixed captures and timing tools still require the requested output. [Run the recovery check](viewer-review.md#exercise-a-failed-resize).

## What happens on a limited device

The [C++ planner](../examples/model-viewer/quality-plan.hpp) selects from the full viewport and supplied limits. The browser reads the result directly from Wasm. Missing optional shaders can reduce a Cinematic request to High on a regular model. A stage without its required shaders cannot load. Small device limits can reduce the tier or cap the image. A small viewport by itself does not change tiers. The viewer reports an effective preset and the reason for a fallback. Shader files alone do not prove device support.

On a failed switch the viewer attempts to recover the previous pipeline. Inspect the error and the actual selection. If allocation still fails, close the viewer and reopen a smaller scene on the default preset. Refer to the [quality tests](../examples/model-viewer/quality-plan-tests.cpp) and [test log](progress.md) for what has been exercised. All four live settings are experimental. Quality in motion, full hardware failure recovery and reuse need further [qualification](qualification.md).
