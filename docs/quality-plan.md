# Plan quality settings offline

The [planner](../examples/model-viewer/quality-plan.hpp) proposes settings against limits supplied by a host. It cannot probe a GPU or change the [viewer controls](../examples/model-viewer/README.md#quality-profiles-and-cmake). All presets await player, image, timing and reuse [qualification](qualification.md).

| Request | Viewer profile | Longest edge cap | Shadow edge | Regular scene |
|---|---|---:|---:|---|
| Performance | low | 960 | 512 | 1× raster |
| Balanced | standard, default | 1440 | 1024 | 1× raster |
| High | high | 2048 | 2048 | 1× raster |
| Cinematic | high | 2048 | 2048 | 4× photometric MSAA if available |
| Reference | Offline only | — | — | Blocked until scene-linear capture and convergence are integrated |

From a configured viewer build, run `cmake --build out/viewer --config Release --target quality-plan-tests` and `ctest --test-dir out/viewer -C Release -R "^quality-plan-tests$" --output-on-failure`. These [CPU checks](../examples/model-viewer/quality-plan-tests.cpp) exercise selection and recovery.

Try `model_viewer::QualitySession session({.viewport = {1920, 1080}})`. Balanced proposes 1440 × 810. Calling `session.select(model_viewer::QualityPreset::performance)` proposes 960 × 540. Both report `viewportClamped()` without a device fallback. Keep passing the full viewport to `resize` so raising the budget restores detail.

Only enable `photometric4x` after checking the adapter and shader package. Otherwise Cinematic requests fall back to High. Lower device limits can reduce the tier further or clamp Performance. A stage always requires 4×, regardless of tier. Studio remains independent. Reference, a stage without 4× or shadow limits below 32 produce no effective preset. Zero dimensions, zero limits or invalid presets throw without changing session state.

Display the request, proposed `effective` preset, actual `extent`, `shadowResolution`, `sceneSamples` and `qualityFallbackReason(plan.reason)`. A true `runnable()` permits a pipeline attempt only. Apply transitions on a copy of the session. Rebuild on stage or pipeline changes, resize when indicated and reset history as directed. Use the same shadow size for allocation and bias. Commit the copy only after successful setup. Keep the last working player on failure.
