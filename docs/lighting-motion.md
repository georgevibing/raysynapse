# Steady lighting and motion

Keep fine edges steadier while the camera moves. An optional filter remembers four positions per output pixel when memory allows. You can draw the scene at a smaller size while keeping menus and text at full resolution.

## Turn it on

Omit `Quality::upscale` for this filter. See [upscaling](upscaling.md) for mode selection. [Native scheduling](../examples/sponza-gi/README.md#time-a-native-grid-camera) optimizes contact reads and solid shadows on D3D12. Opt in separately.

**Rebuilt detail is on at Medium and High.** Two values near the end of a row in `raster.hpp` choose it, `Scale::native, History::output` at Medium and `Scale::native, History::automatic` at High. To turn it off, write `Scale::off` in that row. To draw a smaller scene, write `Scale::percent67`. Low keeps the original image filter. The starter uses temporal antialiasing on every tier while you walk.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

[Edge recovery](../examples/sponza-gi/README.md#check-moving-highlights) costs two native frames after cuts.

### Try it in a game

Open the [starter yard](../examples/starter/README.md) and walk past the robot. Look at its outline when you turn and at the ground it uncovers. Repeat it at each setting in [raster.hpp](../examples/starter/template/raster.hpp). Change only the `TemporalScale` of the row and rebuild with `./dev check --all --json` in the game folder.

| `TemporalScale` | Scene at 1920 × 1080 | What draws |
| --- | --- | --- |
| `off` | 1920 × 1080 | Original filter with temporal sampling |
| `native` | 1920 × 1080 | Shared reconstruction with a full-size scene |
| `percent67` | 1287 × 724 | Smaller scene with full-size history and HUD |
| `percent50` | 960 × 540 | Quarter as many scene pixels, greater risk of losing fine lines |

In a capture, check `rendering.temporal` and `rendering.internalSize`. Expect `supersampled` when the larger history fits, or `shared` for output-sized history. With `TemporalHistory::surface` on a stationary, rigid scene `rendering.temporalCoverage` can change from `none` to `estimated` with one scene sample or `samples` with four. Moving views keep `none`. The original filter reports `stock`. A single-sampled camera reports `single`. A size of 0 × 0 on the loading screen means the first scene has yet to draw.

### Keep thin detail in motion

In an existing [photometric Pipeline](../engine/device/README.md#reconstruct-a-temporal-view), set the scale once when you create the camera. Continue to pass the output dimensions to the view.

```cpp
engine::gpu::Quality q{.photometric = true};
q.temporalScale = engine::gpu::TemporalScale::percent67;
engine::gpu::Pipeline pipeline(scene, config, q);
view.sampling = engine::render::Sampling::temporal;
pipeline.draw(view, light, effects);
const auto active = pipeline.temporalState();
```

Read `active.technique`, `active.width` and `active.height` after each draw. With [mesh widths](meshes.md#keep-a-wire-visible), `active.splitCoverage` tells you whether the camera can cover each half of a pixel separately. `radialCoverage` selects one weight for rigid rods. `solidFallback` keeps mixed or posed rods in the ordinary depth test. A monitor and the main camera each keep their own history. Keep each view on the same target. Set `view.cut = true` for one frame when teleporting.

The moving filter follows a surface using its motion and checks the previous depth before reusing colour. At the outline of a person or a post it follows the nearer surface from both sides, so the edge stays smooth while the background slides behind it. A thin ridge can keep its previous sample as the camera moves. To keep it through a missed frame, the filter needs a separate surface behind it. For moving actors, supply [previous poses](skinning.md). For a [moving material](shaders.md), describe the displacement using position, time and parameters. If an edit replaces the surface, restart its history. Keep [indirect light](indirect-light.md) off for normal play. What you see through a blended pane, smoke or steam is smoothed like the rest of the view.

For a still comparison, insert `q.temporalHistory = engine::gpu::TemporalHistory::surface;` just before creating the Pipeline. Stop the camera, freeze the scene and leave jitter at its default. Check `active.coverage` and `active.identity()`. A moving view reports `none`. The default sequence for `surface` spans the whole pixel at one and four samples. Once the view has stayed still for a complete frame, the larger history can collect separate observations of the surfaces in each pixel. This works with opaque and cutout stock materials. A change of pose, draw visibility, colour or lighting ends the hold. A moving actor, [fire or smoke](volumes.md) that moves, blended draw, extra material lobe or custom shader keeps the moving filter active for that view.

For a wire or a small lamp, [supply its width](meshes.md#keep-a-wire-visible) before creating the pipeline. This gives it a minimum footprint even on the first frame. With reconstruction the foreground draws at output resolution at all three scales. It has its own motion and uses the enlarged scene depth. Check crossings with a pane or fence. A single depth can hide the wrong layer.

### Use pyramid bloom for moving lights

Use [pyramid bloom](finish.md#bloom-pyramid) for a moving lamp. In the starter, **4** switches to the older local bloom comparison with coverage-aware extraction and guarded history. Low disables bloom. Combining local coverage bloom with pyramid bloom throws. A glow around a light cannot restore missing geometry.

For a separate coverage comparison, set `switchQuality = true` in the starter and press Enter to alternate between one and four scene samples.

## Cost

The smaller viewport reduces scene shading. Shadow maps, resolve, display and HUD retain their sizes. The `surface` request uses the same storage and capability checks as `automatic`. The ordinary pair of colour histories still takes 33.18 MB at 1080p. Direct3D 12 budgets offscreen pairs up front. Without prepared upscaling it allocates them on first temporal use. Check `active.historyBytes` after each draw.

| History | Extra pair at 1080p | What you get |
| --- | ---: | --- |
| `shared` | 33.18 MB | One lock per output pixel. Less memory. Subpixel detail can vanish when samples miss it. |
| `supersampled` | 165.89 MB | The same locks plus a 3840 × 2160 colour and depth history. Four positions per output pixel cost more bandwidth. Still views reuse this memory for coverage. D3D12 and Vulkan [reuse a 5×5 neighbourhood](progress.md#vulkan-temporal-sampling-and-instance-uploads) across the four positions. WebGPU reads taps directly. |

Leave `q.temporalHistory` at `TemporalHistory::automatic` to let each player choose at creation and resize. Windows checks local video memory. WebGPU exposes storage limits and no free-memory counter. Both apply a 256 MiB window budget for this pair and check each target against the combined target budget. If the larger grid cannot fit, the player selects `shared`. To force the smaller tier, insert `q.temporalHistory = engine::gpu::TemporalHistory::output;` just before creating the Pipeline. Reduce the output size or target count if the smaller pair also exceeds the budget.

Reducing scene size does not always make the whole frame faster. Compare the same camera path with each history setting; the [timing record](progress.md#replay-a-thin-edge) keeps the measured costs and limits.

Create the Pipeline at load. Keep the loading screen up until the first frame completes.

## Limits

Use High, one sample, native or 67% and automatic history. Distant antennae can merge even at native. At 67%, windows soften ([sharpen](finish.md#sharpen-the-picture) them), stripes flicker and curved lights step or pulse. The smaller history loses detail and cannot accumulate separate surfaces. At 50% thin slats can disappear. Four samples can flash at the image border. Try `Sampling::single` with four samples if you can tolerate steps.

[Compare resolutions](../examples/sponza-gi/README.md#measure-reconstruction-cost) on Windows. Inspect resets at native resolution. [Check unchanged pixels](../examples/sponza-gi/README.md#check-a-lossless-change) between builds.

Rails can look thinner. A thin wire that sets off by itself can leave a faint copy for eight frames. Outlines still step in motion in front of the [atmosphere](weather.md) and where they cross smoke or glass. `TemporalScale::off` lets thin lines flicker. At 67% with one sample, if every marked draw needs `solidFallback`, you get `stock` at full size to avoid flashing lamps. You lose the shading savings. Lamps can still glint on other paths. Edges that a see-through object just crossed take about 20 frames to settle. A moving actor keeps the whole view from holding. After a cut `active.recovering` marks a new cycle. Check [known limits](progress.md#watch-the-same-shot-beside-the-reference) on bright edges after stopping.

Use photometric raster on Windows D3D12 or hardware WebGPU. The [starter check](../examples/starter/README.md#check-the-combined-effects) combines occlusion, reflections and fog tiles at reduced resolution. Atmosphere supports scaling too. Check `pipeline.reflectionState()` for [mirrored floors](reflections.md). Native one-sample views using planes without lobes or marked widths select `stock` to sharpen moving reflections. Thin lines then flicker. Drawing 67% of a larger image avoids that. At 67% `supersampled` history can survive a switch from `planar` to `screen`. Tracing lacks scaled depth and motion. [Custom resolves and fields](fields.md) replace the final pixel program. Use `TemporalScale::off` for these paths even at native size. See [compatibility](game-api.md#which-features-work-together).

## When it fails

- **Edges stay stepped or shimmer.** If `temporalState().historyFrames` stays 0 in play, something restarts the history every frame. Set `Effects::continuousLighting` while light changes smoothly.
- **Flashes or faint lines.** Try `native` with one scene sample. Restore `TemporalScale::off` to use the original filter. Choose `Sampling::single` for an unjittered comparison.
- **A trail after a jump.** Signal a cut on the first frame at the new location. Check previous poses, moving materials and target identity if a trail remains.
- **Unexpected `shared` or a history budget error.** Check the output size and number of targets. Reduce either to free history storage. Reducing the scene scale alone leaves that cost unchanged.
- **A shader is missing.** Rebuild the [photometric programs](../engine/device/README.md#reconstruct-a-temporal-view) for each player, including the atmosphere or output variants you use.

[Stationary and moving comparisons](progress.md#hold-a-still-view) · [Earlier quality and cost](progress.md#measure-temporal-detail) · [Compiled example](../examples/kit-check/temporal.hpp) · [How this was measured](engineering/temporal-quality.md) · [Earlier filter measurements](engineering/measurements.md#lighting-motion-51)
