# Steady lighting and motion

The starter uses temporal antialiasing while you walk. In `raster.hpp`, change `q.temporalScale = engine::gpu::TemporalScale::off;` to `q.temporalScale = engine::gpu::TemporalScale::percent67;` to try the experimental resolve on both players. Rebuild and select High. Restore `off` to return to the original image filter.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

## Try it in a game

Open the [starter yard](../examples/starter/README.md) and walk past the robot. Look at its outline when you turn and at the ground it uncovers. Try the same movement at each setting in [raster.hpp](../examples/starter/template/raster.hpp). Change only the last word of the assignment and rebuild with `./dev check --all --json` in the game folder.

| `TemporalScale` | Scene at 1920 × 1080 | What draws |
| --- | --- | --- |
| `off` | 1920 × 1080 | Original filter with temporal sampling |
| `native` | 1920 × 1080 | Shared reconstruction with a full-size scene |
| `percent67` | 1287 × 724 | Smaller scene with full-size history and HUD |
| `percent50` | 960 × 540 | Quarter as many scene pixels, greater risk of losing fine lines |

In a capture, check `rendering.temporal` and `rendering.internalSize`. Expect `supersampled` when the larger history fits, or `shared` for output-sized history. The original filter reports `stock`. A single-sampled camera reports `single`. A size of 0 × 0 on the loading screen means the first scene has yet to draw. `rendering.receiverHistory` remains false. The [indirect-light receiver cache](indirect-light.md#follow-a-moving-receiver) was withdrawn after still holds got worse.

## Keep thin detail in motion

In an existing [photometric Pipeline](../engine/device/README.md#reconstruct-a-temporal-view), set the scale once when you create the camera. Continue to pass the output dimensions to the view.

```cpp
engine::gpu::Quality q{.photometric = true};
q.temporalScale = engine::gpu::TemporalScale::percent67;
engine::gpu::Pipeline pipeline(scene, config, q);
view.sampling = engine::render::Sampling::temporal;
pipeline.draw(view, light, effects);
const auto active = pipeline.temporalState();
```

Read `active.technique`, `active.width` and `active.height` after each draw. A monitor and the main camera each keep their own history. Keep each view on the same target. Set `view.cut = true` for one frame when teleporting. Use the same exposure and camera when comparing the settings.

The new filter follows a surface using its motion and checks the previous depth before reusing colour. A thin ridge can keep its previous sample as the camera moves. A new mesh at the same depth starts fresh. For moving actors, supply [previous poses](skinning.md). For a [moving material](shaders.md), describe the displacement using position, time and parameters. If an edit replaces the surface, restart its history. Keep [indirect light](indirect-light.md) off for normal play.

## Use pyramid bloom for moving lights

Use [pyramid bloom](finish.md#bloom-pyramid) for a moving lamp. In the starter, **4** switches to the older local bloom comparison with coverage-aware extraction and guarded history. Press **4** again to restore the pyramid. Low disables bloom. Combining local coverage bloom with pyramid bloom throws. A glow around a light cannot restore missing geometry.

For a separate coverage comparison, set `switchQuality = true` in the starter and press Enter to alternate between one and four scene samples. Keep one for ordinary play. When comparing only coverage in your own loop, use `q.sceneSamples = 4;` and hold the shadow map size fixed.

## Cost

The smaller viewport reduces scene shading. Shadow maps, resolve, display and HUD retain their sizes. The ordinary pair of colour histories still takes 33.18 MB at 1080p. Each opted-in camera or monitor reserves an extra pair, regardless of scene scale. Check `active.historyBytes` after each draw.

| History | Extra pair at 1080p | What you get |
| --- | ---: | --- |
| `shared` | 33.18 MB | One lock per output pixel. Less memory. Subpixel detail can vanish when samples miss it. |
| `supersampled` | 165.89 MB | The same locks plus a 3840 × 2160 colour and depth history. Four positions per output pixel cost more bandwidth. |

Leave `q.temporalHistory` at `TemporalHistory::automatic` to let each player choose at creation and resize. Windows checks local video memory. WebGPU exposes storage limits and no free-memory counter. Both apply a 256 MiB window budget for this pair and check each target against the combined target budget. If the larger grid cannot fit, the player selects `shared`. To force the smaller tier, insert `q.temporalHistory = engine::gpu::TemporalHistory::output;` just before creating the Pipeline. Reduce the output size or target count if the smaller pair also exceeds the budget.

At 1080p High on an RTX 4090, the largest increase in median GPU time for native was 0.047 ms on Windows and 0.196 ms in Chromium. At 67% all 15 Windows comparisons and 11 of 15 browser comparisons were faster than native. In the browser the yard sometimes took longer at 67%. District exceeded the CPU budget on Windows. The new filter added no measured C++ allocations per tick, though the renderer still allocates while drawing.

Create the Pipeline at load. Keep the loading screen up until the first frame completes. In the browser trials that took about three to seven seconds from game startup, including program preparation.

## Limits

The new filter is experimental. It steadied the test pan but faded narrow wires. At 67%, the diagonal stripes on a moving jacket softened and the yard robot's wheel showed steps. At 50%, tiny lights can vanish entirely. Even a stationary view differed from native after 120 frames. If those details matter, restore `off` and use one scene sample. Stock four-sample temporal edges have flashed by 78 codes. To stop reusing colour altogether, choose `Sampling::single`.

Use photometric raster on Windows D3D12 or hardware WebGPU. The [starter check](../examples/starter/README.md#check-the-combined-effects) combines ambient occlusion, screen reflections and fog tiles with a scaled view. The atmosphere also accepts a scaled camera. Their usual mutual exclusions still apply. Keep tracing off. The tracing path lacks the scaled raster depth and motion inputs this filter needs. [Custom resolves and fields](fields.md) supply their own final pixel program. Use `TemporalScale::off` with any of these paths, even at native size. See [which features work together](game-api.md#which-features-work-together). Neither player needs a vendor runtime.

[Measured quality and cost](progress.md#measure-temporal-detail) · [Compiled example](../examples/kit-check/temporal.hpp) · [How this was measured](engineering/temporal-quality.md) · [Earlier filter measurements](engineering/measurements.md#lighting-motion-51)
