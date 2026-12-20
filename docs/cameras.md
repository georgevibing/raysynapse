# Frame a scene with a camera

[Perspective](../engine/render/camera.hpp) describes the view the renderer culls, sorts and jitters. The same value places HUD labels and casts pick rays, so the overlay, the cursor and the image agree. It has a perspective lens and a parallel (orthographic) lens. This C++23 API is part of `engine::render` and needs only GLM.

## Place a label over a top-down map

Save this as `main.cpp`. A parallel camera looks straight down on a map 20 metres tall in a 1280×720 window. It places a label anchor, casts the centre pick ray and prepares one temporal frame. Expect three lines without opening a window.

```cpp
#include <engine/render/renderer.hpp>
#include <cstdio>

namespace r = engine::render;

int main() {
    const unsigned width = 1280, height = 720;
    // Eye 30 m up, looking down, north (-Z) at the top of the screen.
    r::Perspective camera{{0, 30, 0}, {0, -1, 0}, 0, float(width) / height, .1f, 100, {0, 0, -1}, 20};
    if (auto label = camera.project({4, 0, -5}))
        std::printf("label %.0f,%.0f px depth %.0f %s\n", label->uv.x * width, label->uv.y * height,
                    label->depth, label->inside ? "on screen" : "offscreen");
    if (auto ray = camera.ray(.5f, .5f))
        std::printf("pick from y %.1f along y %.0f\n", ray->origin.y, ray->direction.y);
    r::Scene scene;
    r::Renderer<> renderer(scene);
    const auto& frame = renderer.prepare(
        {.camera = camera, .width = width, .height = height, .sampling = r::Sampling::temporal});
    std::printf("history %s\n", frame.view.reset ? "reset" : "kept");
}
```

```text
label 784,180 px depth 30 on screen
pick from y 29.9 along y -1
history reset
```

Build it like the [mesh guide](meshes.md#make-a-two-tone-kite) with `target_link_libraries(app PRIVATE engine::render)`. Supply your own scene to the renderer. For pixels multiply `uv` by the window size.

## Draw it on hardware

The forward [Device](../engine/device/README.md) draws both lenses on Direct3D 12 and WebGPU. Prepare a direct single-sample frame from the same camera. `Sampling::single` is the default.

```cpp
engine::gpu::Device device(scene, {.width = width, .height = height, .shaderDirectory = shaders, .window = hwnd});
device.render(renderer.prepare({.camera = camera, .width = width, .height = height}), lighting);
```

Expect the scene seen straight down with no perspective foreshortening. A flat glossy floor under the sun shows one even highlight rather than a spot at the screen centre. Fog in the [forward lighting](forward.md) grows with distance from the eye plane. After `device.resize(w, h)` set `camera.aspect = float(w) / h` before the next prepare.

## Choose a lens

- `Perspective{eye, forward, fovY, aspect, nearClip, farClip, up, orthoHeight}` keeps its earlier field order. Existing six and seven value initializers still select the perspective lens.
- Leave `orthoHeight` at 0 for perspective. `fovY` is the vertical field of view in radians, strictly between 0 and π.
- Set `orthoHeight` above 0 for a parallel lens. It is the full vertical extent in world units. The width is `orthoHeight * aspect`. `fovY` is then ignored but must be finite.
- `forward` must be unit length within 0.001 and must not be parallel to `up`. Both lenses need `0 < nearClip < farClip`, all finite. Clip depths are measured along `forward` from the eye plane, so a parallel lens also clips geometry behind its eye. Move the eye back to include it.
- On resize set `aspect = width / height` before the next prepare. A parallel lens keeps its vertical extent and shows more or less width. Zoom by scaling `orthoHeight`.

## Project points and pick

`camera.project(point)` returns `Projection{uv, depth, inside}` from the same matrices as the image, without temporal jitter.

- `uv` starts at (0,0) top left and reaches (1,1) bottom right. It is not clamped, so an offscreen label can point toward its target.
- `depth` is the distance along `forward` from the eye plane in world units. Use it to fade or sort labels.
- `inside` is true when `uv` is in [0,1] on both axes and `depth` is in [nearClip, farClip], edges included.
- A perspective lens returns no value for points on or behind the eye plane. Points between the eye and the near plane project with `inside` false. A parallel lens places every finite point and reports points outside the clip range with `inside` false.
- It also returns no value for an invalid camera, a nonfinite point or an overflowing result.

`camera.ray(u, v)` takes the same coordinates. A perspective ray starts on the near plane and points away from the eye. A parallel ray starts on the near plane under the cursor and travels along `forward`. Both end on the far plane and `distance` is the length between them. `project` of any point on that ray returns the same `uv`, so hover highlights match the label.

## History and jitter

Temporal and progressive frames jitter the image by less than a pixel. The parallel lens shifts every depth by the same amount and reports it in `frame.view.jitter` like the perspective lens. Keep HUD and picking on the unjittered `project` and `ray`.

| Change | Temporal history | Progressive accumulation |
| --- | --- | --- |
| Resize, aspect, clip planes, `up`, sampling mode | Reset | Reset |
| Switching between perspective and parallel | Reset | Reset |
| Parallel `orthoHeight` | Reset above `CutPolicy::verticalFov` as a fraction of the previous height | Any change resets |
| Perspective `fovY` | Reset above `CutPolicy::verticalFov` radians | Any change resets |
| `fovY` while parallel | Ignored | Ignored |
| Eye moves more than `CutPolicy::translation` | Reset | Any move resets |

Call `renderer.reset()` or set `ViewInput::cut` for any other discontinuity.

## Light a parallel view

The photometric raster [Pipeline](../engine/device/README.md) draws orthographic views on Direct3D 12 and WebGPU. Stage both `engine_stage_pipeline(my_player)` and `engine_stage_photometric(my_player)`. With a populated scene, the camera above, a window configuration and `<engine/device/pipeline.hpp>`, create the pipeline once and add a warm point lamp over the map.

```cpp
engine::gpu::Pipeline map(scene, config, {.sceneSamples = 4, .photometric = true});
const r::lights::Light lamp{.position = {4, 3, -5}, .range = 9, .intensity = {200, 125, 70}};
map.setLights(std::span(&lamp, 1));

// Each frame. Fit the directional shadow bounds to your casters and receivers.
map.draw({.camera = camera, .width = width, .height = height, .sampling = r::Sampling::temporal},
         {}, {.center = {0, 0, 0}, .extent = 24});
```

Zooming changes the lamp's screen footprint. Its range and falloff still use world metres. Reflections see a constant viewing direction across the image. Clustered lights, fog and temporal history use depth along the camera axis. The shadow map has its own projection. Set `sceneSamples = 1` for a single raster sample, or use `Sampling::single` to skip temporal accumulation independently.

## Limits and recovery

- `renderer.prepare` throws `std::invalid_argument("Invalid render view")` for an invalid camera and keeps the previous history. `camera.valid()` returns the same answer without throwing. Check a unit `forward`, a non-parallel `up`, positive finite clip planes and a finite non-negative `orthoHeight`, then retry. A camera is also rejected when its extent or matrices overflow or collapse. Examples are a denormal aspect or height, a perspective `nearClip * farClip` beyond the float range and an eye so far out that `eye + forward` rounds back to `eye`. Bring the values into a normal float range.
- Parallel views require photometric raster in `Pipeline`. Active ray tracing, reverse depth or an atmosphere atlas cause `draw` to throw `std::invalid_argument`. Use the settings above or switch back to perspective with `orthoHeight = 0`.
- The forward `Device` also draws parallel views with `Sampling::single`. For `renderTo`, prepare the packet at the [target size](display.md) with a matching aspect.
- `project`, `ray` and the image share one view matrix in single precision. The test requires UV agreement within 1e-4 for an axis-aligned eye at the origin, at fields of view of 0.001 and 3.1 radians, parallel heights of 0.001 and 100,000 and a clip ratio of 10⁸. Tens of thousands of units from the origin, positions and the view direction itself lose precision visibly. Keep coordinates near the camera with [world coordinates](../engine/world/README.md).
- `ray` returns no value if its length overflows, for example with `farClip` near the largest float.

Run `ctest --test-dir out/core -R "engine-(camera|lights)-tests" -V`. The [camera tests](../engine/render/camera-tests.cpp) check projection, picking, culling, jitter, history and the parallel receiver calculation. The [light tests](../engine/render/lights-tests.cpp) check tile and depth boundaries, including oblique cameras and subpixel offsets.

## Cost

Reuse a prepared view for picking within the same frame.

## Limits

Screen points lose depth. Pick with a ray and keep the original viewport.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md)
