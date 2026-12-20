# Add depth of field and motion blur

Soften surfaces away from a focus distance and streak surfaces that move. Both effects are experimental, off by default and work with an `engine::gpu::Pipeline` on D3D12 and WebGPU.

## Turn it on

Start from a scene that already draws through the pipeline. Pick a subject and measure its depth along the camera's forward axis.

```cpp
const glm::vec3 toSubject = subject - view.camera.eye;
const float depth = glm::dot(toSubject, glm::normalize(view.camera.forward));

engine::gpu::Effects effects{};
effects.finish.focusDistance = std::max(depth, .1f);
effects.finish.defocus = 8;
effects.finish.shutter = .5f;
effects.finish.maxBlurPixels = 12;
pipeline.draw(view, lighting, effects);
```

The subject stays sharp while the distance softens. Move an object across the view to see its streak. A still camera and a still scene show no motion blur. Changing these fields keeps the temporal history.

| Field | Default | Accepted values and effect |
|---|---|---|
| `focusDistance` | 1 | Positive and finite, view depth in metres that stays sharp |
| `defocus` | 0 | 0 to 32, blur radius in pixels at infinite distance |
| `shutter` | 0 | 0 to 1, fraction of the last frame's motion to blur |
| `maxBlurPixels` | 12 | 1 to 32, limit in pixels for the lens radius and for each half of a streak |

- **Focus.** The lens radius in pixels is `defocus × |1 − focusDistance / depth|`, limited by `maxBlurPixels`. At half the focus distance it equals `defocus`, and it keeps growing closer to the camera.
- **Resolution.** Pixel radii do not scale with resolution. Double `defocus` and `maxBlurPixels` when you double the output height.
- **Streaks.** A streak is centred on the current position and covers `shutter` times the displacement since the previous draw. A lower frame rate gives a longer streak.

See also [display finish](finish.md), [studio camera settings](optics.md) and the [offline lens reference](engineering/lens-reference.md).

## Cost

Extra views and filtering cost time proportional to the active pixels. Both effects run inside the existing resolve pass. With both off, the resolve skips the blur behind one uniform branch. A pixel whose blur is under half a pixel passes through unchanged. Others take 16 taps. An atmospheric sky adds at most one sky integration to a pixel that did not already need one.

## Limits

- **Grain and discs.** The 16 taps use a fixed screen pattern. Wide blur shows grain and small highlights do not form clean discs.
- **Shimmer.** Neighbour taps read the current frame before temporal filtering. Thin bright detail can shimmer inside the blur.
- **Thin objects.** The 8 neighbour checks can miss a thin object, which then blurs inside its outline without spreading past it.
- **Hidden surfaces.** What lies behind a blurred foreground is not available. The filter uses visible neighbours instead.
- **Transparency.** Transparent surfaces blur with the depth of the opaque surface behind them and have no streak of their own.
- **Sky.** The sky and clear colour have no motion. Turning the camera does not streak the sun disc.
- **Curved motion.** Streaks are straight and use one frame of motion. Rotating parts and curved paths are approximate.
- **Deforming meshes.** They need previous positions through `Effects::packedMotion`. Otherwise only their rigid movement streaks.
- **Stays sharp.** Local bloom reads the sharp scene. The HUD is drawn later. Inspection views 1 to 5 and photometric measurements always show the sharp image.
- **Forward Device.** The single-pass forward `Device` does not include these effects.
- **Not yet measured.** Image quality in motion and GPU cost still need hardware measurements on both backends.

## When it fails

Disable one lens effect at a time to isolate blur.

| What you see | What to do |
|---|---|
| `std::invalid_argument` before the draw | Replace the nonfinite or out-of-range value and draw again |
| Everything is soft | Compare `focusDistance` with [depth view 3](finish.md#diagnostic-modes) and lower `defocus` |
| No streak on a moving object | Check [motion view 2](finish.md#diagnostic-modes). Black means no usable motion |
| A streak across a camera cut | Set `ViewInput::cut` on the first frame of the new shot |
| Grain in wide blur | Lower `defocus` or `maxBlurPixels` |
| Wrong colours after updating | Rebuild the application and its staged shaders together |

**Turn it off.** Set `defocus` and `shutter` to zero, or reset the whole finish with `effects.finish = {};`.

[Compiled example](../examples/game/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#focus-and-motion-blur)
