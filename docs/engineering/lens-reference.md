# Check a lens offline

[Qualification checks](../qualification.md) · [Roadmap](../roadmap.md)

The [lens reference](../../examples/model-viewer/lens-reference.hpp) gives a capture tool one view matrix, off-axis projection and shutter time per sample. It also averages scene-linear RGB buffers supplied by that tool. This is a CPU control. It does not render a frame, read device textures or enable blur in the viewer.

## Run the camera checks

From the repository root, use the [viewer build](../../examples/model-viewer/README.md) with `BUILD_TESTING=ON`, then run

```sh
cmake --build out/viewer --config Release --target lens-reference-tests
ctest --test-dir out/viewer -C Release -R "^lens-reference-tests$" --output-on-failure
```

Look for `lens-reference-tests passed` in the verbose test output (`ctest -V`). The [tests](../../examples/model-viewer/lens-reference-tests.cpp) check projected near and far point offsets, focus reversal, camera and subject motion, jitter, shutter timing and HDR averaging. They also trace rays past a 4 mm slat at 1 m and compare visible energy with the uncovered area of a circular pupil at three source distances. These are geometric checks. Image contrast, flicker, edge leakage, device precision and cost still need independent player measurements.

## Export a lens sequence

Use this when a capture tool needs sample positions without linking C++. In a native viewer build with tests enabled, run

```sh
cmake --build out/viewer --config Release --target lens-sequence
out/viewer/tests/lens-sequence 1672 941 64 50 2 2 0 180 0,0,0 0,0,-1
ctest --test-dir out/viewer -C Release -R "^lens-manifest$" --output-on-failure
```

On Windows add `.exe` to the executable name. In PowerShell quote both comma-separated vectors. The [command](../../examples/model-viewer/lens-sequence.cpp) prints JSON to standard output for one fixed pose. It takes width and height in pixels (1–8192), sample count (1–4096), focal length in mm, focus in metres, f-number, jitter (0 or 1), shutter angle (0–360 degrees), eye in metres and unit forward. Append sensor height in mm and manual EV to override 24 mm and 0 EV. Use positive lengths, focus beyond the focal length and a direction away from the vertical axis.

Here the entrance pupil has a 12.5 mm radius. The 180° shutter spans 1/60 s centred at zero at 30 fps. For each sample use its eye, forward and world Y up. Add `ndcShift` after projection and division by clip W. Equivalently, set GLM's `P[2][0]` and `P[2][1]` to the **negatives** of the two shifts on a symmetric RH projection with the reported vertical FOV. The shift already includes any requested jitter. The axial point two metres ahead should remain centred with jitter off.

Set f-number and angle to zero for a pinhole at the same focus and a frozen instant. Average the radiance with the supplied weights before applying the manual gain and display transform. The manifest supplies camera data only. Use the callback below for a camera that moves during exposure. On an error check `--help` and discard the output.

## Set up a capture

```cpp
#include "lens-reference.hpp"

auto reference(const raysynapse::render::Perspective& camera, double time) {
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

1. For a moving camera, pass `generateLensReferenceSequence(cfg, cameraAt)` where `cameraAt(double seconds)` returns a fresh `raysynapse::render::Perspective`. Only pose and clipping distances are used. The output dimensions determine aspect for square pixels. Optics and focus determine vertical field of view.
2. Create `model_viewer::LinearHdrAccumulator hdr(cfg.width, cfg.height)` for the output frame. For every sample, evaluate the scene at `sample.timestampSeconds`. Use `sample.eye`, `sample.view` and `sample.projection` consistently for culling and drawing. The symmetric viewer projection alone loses the lens shift. Disable extra jitter, temporal history and tone mapping.
3. Call `hdr.accumulate(linearRgb, sample.weight)` with a full scene-linear image for each sample. Resolve once with `hdr.resolve()`. Apply the sequence’s manual `linearExposureGain` and display transform once after averaging. Aperture and shutter duration change blur only. EV compensation follows the viewer’s ±10 stop clamp.
4. Repeat with more samples and measure convergence on the same pixels. Compare against a pinhole by setting `fNumber = 0`, `shutter.shutterAngleDeg = 0`, `subpixelJitter = false` and `sampleCount = 1`. This retains focus breathing. Match that field of view in the comparison player.

## Interpret the control

Use metres for focal length `f`, sensor height `h`, focus distance `D` and axial depth `z` in the equations. The settings take focal length and sensor height in millimetres. At focus the sensor distance is `s = D f / (D − f)`. A pupil offset `u` translates the view and shifts the centre of the near window at distance `n` by `−n u / D`. The two shifts cancel at focus.

For output height `H` and positive f-number `N`, signed blur radius is `r = H f² (D − z) / (2 N h z (D − f))` pixels. With jitter off, unit-disc point `(x, y)` shifts the projected pixel by `(−x r, y r)` in top-left coordinates. Near and far shifts have opposite signs. The deterministic aperture sequence uses concentric Halton samples in bases 2 and 3. Optional pixel jitter uses bases 5 and 7. A box shutter samples equal time strata at their midpoints with start, centre or end aligned to the frame time.

Use a unit forward vector, non-collinear up, positive near clip below far clip, focus beyond the focal length, finite inputs and shutter angles from 0 to 360°. Reset the accumulator between frames. If a centred shutter crosses a cut or the start of a clip, choose a shorter or differently aligned interval. This ideal thin lens omits blade shape, vignetting, distortion, chromatic aberration and rolling shutter.
