# Check a lens offline

[Qualification checks](qualification.md) · [Roadmap](roadmap.md)

The [lens reference](../examples/model-viewer/lens-reference.hpp) gives a capture tool one view matrix, off-axis projection and shutter time per sample. It also averages scene-linear RGB buffers supplied by that tool. This is a CPU control. It does not render a frame, read device textures or enable blur in the viewer.

## Run the camera checks

From the repository root, use the [viewer build](../examples/model-viewer/README.md) with `BUILD_TESTING=ON`, then run

```sh
cmake --build out/viewer --config Release --target lens-reference-tests
ctest --test-dir out/viewer -C Release -R "^lens-reference-tests$" --output-on-failure
```

Look for `lens-reference-tests passed` in the verbose test output (`ctest -V`). The [tests](../examples/model-viewer/lens-reference-tests.cpp) check projected near and far point offsets, focus reversal, camera and subject motion, jitter, shutter timing and HDR averaging. They also trace rays past a 4 mm slat at 1 m and compare visible energy with the uncovered area of a circular pupil at three source distances. These are geometric checks. Image contrast, flicker, edge leakage, device precision and cost still need independent player measurements.

## Set up a capture

```cpp
#include "lens-reference.hpp"

auto reference(const engine::render::Perspective& camera, double time) {
    model_viewer::LensReferenceConfig cfg;
    cfg.baseCamera = camera;
    cfg.optics = {.focalMm = 50, .sensorHeightMm = 24, .exposureEV = 0};
    cfg.focusDistanceMeters = 2.5f;
    cfg.fNumber = 2;
    cfg.width = 1672;
    cfg.height = 941;
    cfg.sampleCount = 256;
    cfg.shutter = {time, 1.0 / 24, 180, model_viewer::ShutterAlignment::center};
    return model_viewer::generateLensReferenceSequence(cfg);
}
```

1. For a moving camera, pass `generateLensReferenceSequence(cfg, cameraAt)` where `cameraAt(double seconds)` returns a fresh `engine::render::Perspective`. Only pose and clipping distances are used. The output dimensions determine aspect for square pixels. Optics and focus determine vertical field of view.
2. Create `model_viewer::LinearHdrAccumulator hdr(cfg.width, cfg.height)` for the output frame. For every sample, evaluate the scene at `sample.timestampSeconds`. Use `sample.eye`, `sample.view` and `sample.projection` consistently for culling and drawing. The symmetric viewer projection alone loses the lens shift. Disable extra jitter, temporal history and tone mapping.
3. Call `hdr.accumulate(linearRgb, sample.weight)` with a full scene-linear image for each sample. Resolve once with `hdr.resolve()`. Apply the sequence’s manual `linearExposureGain` and display transform once after averaging. Aperture and shutter duration change blur only. EV compensation follows the viewer’s ±10 stop clamp.
4. Repeat with more samples and measure convergence on the same pixels. Compare against a pinhole by setting `fNumber = 0`, `shutter.shutterAngleDeg = 0`, `subpixelJitter = false` and `sampleCount = 1`. This retains focus breathing. Match that field of view in the comparison player.

## Interpret the control

Use metres for focal length `f`, sensor height `h`, focus distance `D` and axial depth `z` in the equations. The settings take focal length and sensor height in millimetres. At focus the sensor distance is `s = D f / (D − f)`. A pupil offset `u` translates the view and shifts the centre of the near window at distance `n` by `−n u / D`. The two shifts cancel at focus.

For output height `H` and positive f-number `N`, signed blur radius is `r = H f² (D − z) / (2 N h z (D − f))` pixels. With jitter off, unit-disc point `(x, y)` shifts the projected pixel by `(−x r, y r)` in top-left coordinates. Near and far shifts have opposite signs. The deterministic aperture sequence uses concentric Halton samples in bases 2 and 3. Optional pixel jitter uses bases 5 and 7. A box shutter samples equal time strata at their midpoints with start, centre or end aligned to the frame time.

Use a unit forward vector, non-collinear up, positive near clip below far clip, focus beyond the focal length, finite inputs and shutter angles from 0 to 360°. Reset the accumulator between frames. If a centred shutter crosses a cut or the start of a clip, choose a shorter or differently aligned interval. This ideal thin lens omits blade shape, vignetting, distortion, chromatic aberration and rolling shutter.
