# Steady lighting and motion

Keep fine edges steadier while the camera moves. An optional filter remembers four positions per output pixel when memory allows. You can draw the scene at a smaller size while keeping menus and text at full resolution.

## Turn it on

The starter uses temporal antialiasing while you walk. Each level in `raster.hpp` also names its `detail` and `history`, the last two values of its row. End High with `false, {}, engine::gpu::TemporalScale::native, engine::gpu::TemporalHistory::automatic}` to rebuild detail on both players, or use `percent67` to draw a smaller scene. Rebuild and select High. Leave the two values out, or write `TemporalScale::off`, to return to the original image filter.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

### Try it in a game

Open the [starter yard](../examples/starter/README.md) and walk past the robot. Look at its outline when you turn and at the ground it uncovers. Try the same movement at each setting in [raster.hpp](../examples/starter/template/raster.hpp). Change only the `TemporalScale` of the row and rebuild with `./dev check --all --json` in the game folder.

| `TemporalScale` | Scene at 1920 × 1080 | What draws |
| --- | --- | --- |
| `off` | 1920 × 1080 | Original filter with temporal sampling |
| `native` | 1920 × 1080 | Shared reconstruction with a full-size scene |
| `percent67` | 1287 × 724 | Smaller scene with full-size history and HUD |
| `percent50` | 960 × 540 | Quarter as many scene pixels, greater risk of losing fine lines |

In a capture, check `rendering.temporal` and `rendering.internalSize`. Expect `supersampled` when the larger history fits, or `shared` for output-sized history. With `TemporalHistory::surface` on a stationary, rigid scene `rendering.temporalCoverage` can change from `none` to `estimated` with one scene sample or `samples` with four. Moving views keep `none`. The original filter reports `stock`. A single-sampled camera reports `single`. A size of 0 × 0 on the loading screen means the first scene has yet to draw. `rendering.receiverHistory` remains false. The [indirect-light receiver cache](indirect-light.md#follow-a-moving-receiver) was withdrawn after still holds got worse.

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

Read `active.technique`, `active.width` and `active.height` after each draw. With [mesh widths](meshes.md#keep-a-wire-visible), `active.splitCoverage` tells you whether the camera can cover each half of a pixel separately. `radialCoverage` selects one weight for rigid rods. `solidFallback` keeps mixed or posed rods in the ordinary depth test. A monitor and the main camera each keep their own history. Keep each view on the same target. Set `view.cut = true` for one frame when teleporting. Use the same exposure and camera when comparing the settings.

The moving filter follows a surface using its motion and checks the previous depth before reusing colour. A thin ridge can keep its previous sample as the camera moves. To keep it through a missed frame, the filter needs a separate surface behind it. This keeps a moving shadow from leaving dots on flat ground. A new mesh at the same depth starts fresh. For moving actors, supply [previous poses](skinning.md). For a [moving material](shaders.md), describe the displacement using position, time and parameters. If an edit replaces the surface, restart its history. Keep [indirect light](indirect-light.md) off for normal play.

For a still comparison, insert `q.temporalHistory = engine::gpu::TemporalHistory::surface;` just before creating the Pipeline. Stop the camera, freeze the scene and leave jitter at its default. Check `active.coverage` and `active.identity()`. A `packed` key can collide. A moving view reports `none`. The default sequence for `surface` spans the whole pixel at one and four samples. Once the view has stayed still for a complete frame, the larger history can collect separate observations of the surfaces in each pixel. This works with opaque and cutout stock materials. A change of pose, draw visibility, colour or lighting ends the hold. A moving actor, blended draw, extra material lobe or custom shader keeps the moving filter active for that view. Even an off-screen draw can affect a shadow.

For a wire or a small lamp, [supply its width](meshes.md#keep-a-wire-visible) before creating the pipeline. This gives it a minimum footprint even on the first frame. With reconstruction the foreground draws at output resolution at all three scales. It has its own motion and uses the enlarged scene depth. Check crossings with a pane or fence. A single depth can hide the wrong layer.

### Use pyramid bloom for moving lights

Use [pyramid bloom](finish.md#bloom-pyramid) for a moving lamp. In the starter, **4** switches to the older local bloom comparison with coverage-aware extraction and guarded history. Press **4** again to restore the pyramid. Low disables bloom. Combining local coverage bloom with pyramid bloom throws. A glow around a light cannot restore missing geometry.

For a separate coverage comparison, set `switchQuality = true` in the starter and press Enter to alternate between one and four scene samples. Keep one for ordinary play. When comparing only coverage in your own loop, use `q.sceneSamples = 4;` and hold the shadow map size fixed.

## Cost

The smaller viewport reduces scene shading. Shadow maps, resolve, display and HUD retain their sizes. The `surface` request uses the same storage and capability checks as `automatic`. The ordinary pair of colour histories still takes 33.18 MB at 1080p. Each opted-in camera or monitor reserves an extra pair, regardless of scene scale. Check `active.historyBytes` after each draw.

| History | Extra pair at 1080p | What you get |
| --- | ---: | --- |
| `shared` | 33.18 MB | One lock per output pixel. Less memory. Subpixel detail can vanish when samples miss it. |
| `supersampled` | 165.89 MB | The same locks plus a 3840 × 2160 colour and depth history. Four positions per output pixel cost more bandwidth. Still views reuse this memory for coverage. |

Leave `q.temporalHistory` at `TemporalHistory::automatic` to let each player choose at creation and resize. Windows checks local video memory. WebGPU exposes storage limits and no free-memory counter. Both apply a 256 MiB window budget for this pair and check each target against the combined target budget. If the larger grid cannot fit, the player selects `shared`. To force the smaller tier, insert `q.temporalHistory = engine::gpu::TemporalHistory::output;` just before creating the Pipeline. Reduce the output size or target count if the smaller pair also exceeds the budget.

In the [last timed build](progress.md#replay-a-thin-edge) on an RTX 4090 at 1080p with widths and one sample, the larger history at native added 0.21–0.30 ms GPU on Windows and 0.11–0.26 ms in Chromium. Across three games and both sample counts, the smaller tier added up to 0.55 ms, the larger up to 0.42 ms. At four samples in District, 67% could cost more GPU time than native on WebGPU. CPU time rose by up to 0.31 ms over stock. Check the busiest view on both players.

Create the Pipeline at load. Keep the loading screen up until the first frame completes.

## Limits

Use High, one sample, native or 67% and automatic history. Distant antennae can merge even at native. At 67%, windows soften, stripes flicker and curved lights step or pulse. The smaller history loses detail and cannot accumulate separate surfaces. At 50% thin slats can disappear. Four samples can flash at the image border. Try `Sampling::single` with four samples if you can tolerate steps.

Poles can step and rails can look thinner. At 67% with one sample, if every marked draw needs `solidFallback`, you get `stock` at full size to avoid flashing lamps. Check the reported technique and dimensions. You lose the shading savings. Lamps can still glint on other paths. A single moving actor prevents the whole view from holding. Freeze the scene to test the surface hold. After a cut `active.recovering` marks a new sampling cycle. Check [known limits](progress.md#watch-the-same-shot-beside-the-reference) on bright edges after stopping.

Use photometric raster on Windows D3D12 or hardware WebGPU. The [starter check](../examples/starter/README.md#check-the-combined-effects) combines occlusion, reflections and fog tiles at reduced resolution. Atmosphere supports scaling too. Check `pipeline.reflectionState()` for [mirrored floors](reflections.md). Native one-sample views using planes without lobes or marked widths select `stock` to sharpen moving reflections. You lose finer history across the view. At 67% `supersampled` history can survive a switch from `planar` to `screen`. Tracing lacks scaled depth and motion. [Custom resolves and fields](fields.md) replace the final pixel program. Use `TemporalScale::off` for these paths even at native size. See [compatibility](game-api.md#which-features-work-together). Neither player needs a vendor runtime.

## When it fails

- **Flashes or faint lines.** Try `native` with one scene sample. Restore `TemporalScale::off` to use the original filter. Choose `Sampling::single` for an unjittered comparison.
- **A trail after a jump.** Signal a cut on the first frame at the new location. Check previous poses, moving materials and target identity if a trail remains.
- **Unexpected `shared` or a history budget error.** Check the output size and number of targets. Reduce either to free history storage. Reducing the scene scale alone leaves that cost unchanged.
- **A shader is missing.** Rebuild the [photometric programs](../engine/device/README.md#reconstruct-a-temporal-view) for each player, including the atmosphere or output variants you use.

[Stationary and moving comparisons](progress.md#hold-a-still-view) · [Earlier quality and cost](progress.md#measure-temporal-detail) · [Compiled example](../examples/kit-check/temporal.hpp) · [How this was measured](engineering/temporal-quality.md) · [Earlier filter measurements](engineering/measurements.md#lighting-motion-51)
