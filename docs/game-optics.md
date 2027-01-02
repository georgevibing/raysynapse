# Add depth of field and motion blur

Soften surfaces away from a focus distance and streak surfaces that move. Both effects are experimental, off by default and work with an `raysynapse::gpu::Pipeline` on D3D12 and WebGPU.

## Turn it on

Give a [game camera](game-cameras.md) a real lens and hand its blur to the renderer. A new game already has the last line.

```cpp
follow.lens.stop = 2.8f;   // The f-number. 0 keeps everything sharp.
follow.lens.shutter = 180; // Degrees at 24 pictures a second. 0 draws no motion blur.

const raysynapse::camera::Frame shot = cameras.frame(width, height);
effects.finish.blur(shot.blur);
```

The subject of the camera stays sharp while the distance softens. Set `State::focus` for another point. Move an object across the view to see its streak. The blur covers the same part of the picture at 1080p and 4K, and a streak lasts 1/48 s at every frame rate. A longer lens, a smaller stop and a closer subject blur more.

Neither changes the brightness. If you want them to, set `lighting.exposure = lens.photo(400).exposure()` with the ISO value of your choice.

### Reserve the layers in your own pipeline

New games have this already. Without it a simpler filter draws the same request.

```cpp
quality.outputPass = true;
quality.focusBlur = true; // With raysynapse_stage_output(game) and raysynapse_stage_focus(game) in CMake.
```

What is far and what is near blur apart, after temporal filtering. So a sharp face keeps a clean edge, a blurred object in front spreads over what stands behind it, and a small lamp becomes an even disc with the light it had. `pipeline.focusBlur()` says what drew the last view: `layered`, `compact` or `none`.

### Set the blur yourself

Without a game camera fill in the four fields. Changing them keeps the temporal history.

```cpp
const float depth = glm::dot(subject - view.camera.eye, glm::normalize(view.camera.forward));
effects.finish.focusDistance = std::max(depth, .1f);
effects.finish.defocus = 8;
effects.finish.shutter = .5f;
effects.finish.maxBlurPixels = 12;
pipeline.draw(view, lighting, effects);
```

| Field | Default | Accepted values and effect |
|---|---|---|
| `focusDistance` | 1 | Positive and finite, view depth in metres that stays sharp |
| `defocus` | 0 | 0 or more, blur radius in pixels at infinite distance |
| `shutter` | 0 | 0 or more, how many frames of motion one streak covers |
| `maxBlurPixels` | 12 | 1 to 128, limit in pixels for the lens radius and for each half of a streak. Streaks and the compact filter stop at 32 |

- **Focus.** The lens radius in pixels is `defocus × |1 − focusDistance / depth|`, limited by `maxBlurPixels`. At half the focus distance it equals `defocus`, and it keeps growing closer to the camera.
- **Resolution.** Pixel radii do not scale with resolution. Double `defocus` and `maxBlurPixels` when you double the output height.
- **Streaks.** A streak is centred on the current position and covers `shutter` times the displacement since the previous draw. For the same look at every frame rate divide the shutter time by the time of the frame, as the game camera does.

See also [display finish](finish.md), [studio camera settings](optics.md) and the [offline lens reference](engineering/lens-reference.md).

## Cost

Nothing while the lens is closed. The layers take time with the blurred part of the picture and about 9 bytes a pixel, allocated by the first blurred frame of a view. In [the test scene](progress.md#blur-what-is-out-of-focus-in-layers) they take about 70% of the time of the compact filter. That one and the streaks run inside the resolve pass, where each blurred pixel takes 16 samples.

## Limits

- **The compact filter.** It draws without `Quality::focusBlur`. Wide blur shows grain, small lamps do not form clean discs, thin bright detail can shimmer, and no blur is wider than 32 pixels.
- **Small lamps far away.** A lamp a few pixels wide is a slightly uneven disc before a sky that blurs more. The lens is round: discs have no blades and no cat's eye shape.
- **Hidden surfaces.** What lies behind a blurred foreground is not available. The filter uses visible neighbours instead.
- **Transparency.** Transparent surfaces blur with the depth of the opaque surface behind them and have no streak of their own.
- **Sky.** The sky and clear colour have no motion. Turning the camera does not streak the sun disc.
- **Curved motion.** Streaks are straight and use one frame of motion. Rotating parts and curved paths are approximate.
- **Deforming meshes.** They need previous positions through `Effects::packedMotion`. Otherwise only their rigid movement streaks.
- **Stays sharp.** Local bloom reads the sharp scene. The HUD is drawn later. Inspection views 1 to 5 and photometric measurements always show the sharp image.
- **Forward Device.** The single-pass forward `Device` does not include these effects.
- **Not yet seen on Windows.** The layers were checked and timed in the browser. Direct3D 12 builds the same shaders, and nobody has looked at its picture yet.

## When it fails

Disable one lens effect at a time to isolate blur.

| What you see | What to do |
|---|---|
| `Finish::maxBlurPixels is 200. Use 1 to 128 pixels` and messages like it | Correct the field that it names and draw again |
| Everything is soft | Compare `focusDistance` with [depth view 3](finish.md#diagnostic-modes) and lower `defocus` |
| A close-up blurs less than the lens promises | `shot.blur.limited` is true. The lens asked for a radius of more than 9% of the picture's height, or 128 pixels. Raise `stop` or use a shorter lens |
| A streak is shorter than the shutter promises | Each half stops at `maxBlurPixels`, and at 32 pixels. Lower `shutter` |
| No streak on a moving object | Check [motion view 2](finish.md#diagnostic-modes). Black means no usable motion |
| A streak across a camera cut | Pass `shot.number` as `ViewInput::shot`, or set `ViewInput::cut` on the first frame of the new shot |
| Grain in wide blur | `pipeline.focusBlur()` says `compact`. [Reserve the layers](#reserve-the-layers-in-your-own-pipeline), or lower `defocus` |
| `Quality::focusBlur requires Quality::outputPass` | Set `outputPass` and stage `raysynapse_stage_output` |
| A missing `focus-` shader | Add `raysynapse_stage_focus(game)` to CMake and build again |
| Wrong colours after updating | Rebuild the application and its staged shaders together |

**Turn it off.** Set `defocus` and `shutter` to zero, or reset the whole finish with `effects.finish = {};`.

[Compiled example](../examples/game/main.cpp) · [How this was measured](progress.md#blur-what-is-out-of-focus-in-layers) · [How it works](engineering/how-it-works.md#focus-and-motion-blur)
