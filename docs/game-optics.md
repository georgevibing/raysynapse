# Add depth of field and motion blur

Soften surfaces away from a focus distance and streak surfaces that move. Both effects are experimental, off by default and work with an `engine::gpu::Pipeline` on D3D12 and WebGPU.

## Turn it on

Give a [game camera](game-cameras.md) a real lens and hand its blur to the renderer. A new game already has the last line.

```cpp
follow.lens.stop = 2.8f;   // The f-number. 0 keeps everything sharp.
follow.lens.shutter = 180; // Degrees at 24 pictures a second. 0 draws no motion blur.

const engine::camera::Frame shot = cameras.frame(width, height);
effects.finish.blur(shot.blur);
```

The subject of the camera stays sharp while the distance softens. Set `State::focus` for another point. Move an object across the view to see its streak. The blur covers the same part of the picture at 1080p and 4K, and a streak lasts 1/48 s at every frame rate. A longer lens, a smaller stop and a closer subject blur more.

Neither changes the brightness. If you want them to, set `lighting.exposure = lens.photo(400).exposure()` with the ISO value of your choice.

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
| `defocus` | 0 | 0 to 32, blur radius in pixels at infinite distance |
| `shutter` | 0 | 0 to 8, how many frames of motion one streak covers |
| `maxBlurPixels` | 12 | 1 to 32, limit in pixels for the lens radius and for each half of a streak |

- **Focus.** The lens radius in pixels is `defocus × |1 − focusDistance / depth|`, limited by `maxBlurPixels`. At half the focus distance it equals `defocus`, and it keeps growing closer to the camera.
- **Resolution.** Pixel radii do not scale with resolution. Double `defocus` and `maxBlurPixels` when you double the output height.
- **Streaks.** A streak is centred on the current position and covers `shutter` times the displacement since the previous draw. For the same look at every frame rate divide the shutter time by the time of the frame, as the game camera does.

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
| A close-up blurs less than the lens promises | `shot.blur.limited` is true. The lens asked for more than 32 pixels. Raise `stop` or use a shorter lens |
| No streak on a moving object | Check [motion view 2](finish.md#diagnostic-modes). Black means no usable motion |
| A streak across a camera cut | Pass `shot.number` as `ViewInput::shot`, or set `ViewInput::cut` on the first frame of the new shot |
| Grain in wide blur | Lower `defocus` or `maxBlurPixels` |
| Wrong colours after updating | Rebuild the application and its staged shaders together |

**Turn it off.** Set `defocus` and `shutter` to zero, or reset the whole finish with `effects.finish = {};`.

[Compiled example](../examples/game/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#focus-and-motion-blur)
