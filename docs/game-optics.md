# Add depth of field and motion blur

**Experimental** · [Display finish](finish.md) · [Temporal rendering](optics.md) · [Offline lens reference](engineering/lens-reference.md)

Use these two effects on an `engine::gpu::Pipeline` to soften surfaces away from a focus distance and to streak moving surfaces. Both are off by default and run in the existing resolve pass on D3D12 and WebGPU.

## Try it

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

The subject stays sharp while the distance softens. Move an object across the view to see its streak. A still camera and a still scene show no motion blur.

| Field | Default | Accepted values and effect |
|---|---|---|
| `focusDistance` | 1 | Positive and finite, view depth in metres that stays sharp |
| `defocus` | 0 | 0 to 32, blur radius in pixels at infinite distance |
| `shutter` | 0 | 0 to 1, fraction of the last frame's motion to blur |
| `maxBlurPixels` | 12 | 1 to 32, limit in pixels for the lens radius and for each half of a streak |

The lens radius in pixels is `defocus × |1 − focusDistance / depth|`, limited by `maxBlurPixels`. At half the focus distance the radius equals `defocus`. It keeps growing closer to the camera. Pixel radii do not scale with resolution, so double `defocus` and `maxBlurPixels` when doubling the output height.

The streak is centred on the current position and covers `shutter` times the displacement since the previous draw. A lower frame rate therefore gives a longer streak.

## Turn it off or recover

Set `defocus` and `shutter` to zero, or reset the whole finish with `effects.finish = {};`. The resolve then skips the blur behind one uniform branch. Changing these fields preserves temporal history.

| What you see | What to do |
|---|---|
| `std::invalid_argument` before the draw | Replace the nonfinite or out-of-range value and draw again |
| Everything is soft | Compare `focusDistance` with [depth view 3](finish.md#diagnostic-modes) and lower `defocus` |
| No streak on a moving object | Check [motion view 2](finish.md#diagnostic-modes). Black means no usable motion |
| A streak across a camera cut | Set `ViewInput::cut` on the first frame of the new shot |
| Grain in wide blur | Lower `defocus` or `maxBlurPixels` |
| Wrong colours after updating | Rebuild the application and its staged shaders together |

Inspection views 1 to 5 and photometric measurements always show the sharp image.

## How it works

The [resolve shader](../engine/device/shaders/resolve.slang) writes the sharp linear history first. It then filters the displayed colour before local bloom is added and tone mapping runs, so blur never accumulates from frame to frame.

Each pixel checks its own surface and 8 neighbours for a nearer blurred surface. If the radius and the half streak are both below half a pixel, the colour passes through unchanged. Otherwise 16 taps cover the lens and the shutter together. A nearer tap contributes when its own blur reaches the pixel. A farther tap contributes only as far as the surface at the pixel is blurred. Rejected taps return their weight to the centre. This limits background colour leaking onto a sharp foreground.

Taps follow the stable pixel grid under temporal jitter. With four scene samples, each tap averages the colour and takes depth and motion from its nearest covered sample. An atmospheric sky adds at most one sky integration to a pixel that did not already need one.

## Known limits

- The 16 taps use a fixed screen pattern. Wide blur shows grain and small highlights do not form clean discs.
- Neighbour taps read the current frame before temporal filtering. Thin bright detail can shimmer inside the blur.
- The 8 neighbour checks can miss a thin object, which then blurs inside its outline without spreading past it.
- Surfaces hidden behind a blurred foreground are not available. The filter uses visible neighbours instead.
- Transparent surfaces blur with the depth of the opaque surface behind them. They have no streak of their own.
- The sky and clear colour have no motion. Rotating the camera does not streak the sun disc.
- Streaks are straight and use one frame of motion. Rotating parts and curved paths are approximate.
- Deforming meshes need previous positions through `Effects::packedMotion`. Otherwise only their rigid movement streaks.
- Local bloom still reads the sharp scene.
- The HUD is drawn later and stays sharp.
- The single-pass forward `Device` does not include these effects.

Image quality in motion and GPU cost still need hardware measurements on both backends.

## Cost

Extra views and filtering cost time proportional to the active pixels.

## Limits

Disable one lens effect at a time to isolate blur.

[Compiled example](../examples/game/main.cpp) · [How this was measured](progress.md)
