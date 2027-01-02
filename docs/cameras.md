# Frame a scene with a camera

A [Perspective](../raysynapse/render/camera.hpp) value is the view the renderer culls, sorts and jitters. The same value places HUD labels and casts pick rays, so the overlay, the cursor and the image agree. It has a perspective lens and a parallel (orthographic) lens. [Game cameras](game-cameras.md) follow, blend and cut on top of it.

## Use it

The camera is part of `RaySynapse::render`, a C++23 API that needs only GLM.

### Place a label over a top-down map

Save this as `main.cpp`. A parallel camera looks straight down on a map 20 metres tall in a 1280×720 window. It places a label anchor, casts the centre pick ray and prepares one temporal frame. Expect three lines without opening a window.

```cpp
#include <raysynapse/render/renderer.hpp>
#include <cstdio>

namespace r = raysynapse::render;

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

Build it like the [mesh guide](meshes.md#make-a-two-tone-kite) with `target_link_libraries(app PRIVATE RaySynapse::render)`. Supply your own scene to the renderer. For pixels multiply `uv` by the window size.

### Draw it on hardware

The forward [Device](../raysynapse/device/README.md) draws both lenses on Direct3D 12 and WebGPU. Prepare a direct single-sample frame from the same camera. `Sampling::single` is the default.

```cpp
raysynapse::gpu::Device device(scene, {.width = width, .height = height, .shaderDirectory = shaders, .window = hwnd});
device.render(renderer.prepare({.camera = camera, .width = width, .height = height}), lighting);
```

Expect the scene seen straight down with no foreshortening. A flat glossy floor under the sun shows one even highlight rather than a spot at the screen centre. Fog in the [forward lighting](forward.md) grows with distance from the eye plane. After `device.resize(w, h)` set `camera.aspect = float(w) / h` before the next prepare.

### Choose a lens

`Perspective{eye, forward, fovY, aspect, nearClip, farClip, up, orthoHeight}`. Existing six and seven value initializers still select the perspective lens.

| Field | Meaning | Rule |
|---|---|---|
| `orthoHeight` | 0 for perspective. Above 0, the full vertical extent of a parallel lens in world units. Its width is `orthoHeight * aspect` | Finite, not negative |
| `fovY` | Vertical field of view in radians. Ignored by a parallel lens | Strictly between 0 and π, finite |
| `forward` | View direction | Unit length within 0.001, not parallel to `up` |
| `nearClip`, `farClip` | Clip depths along `forward` from the eye plane | `0 < nearClip < farClip`, finite |
| `aspect` | `width / height` | Set it again after a resize, before the next prepare |

A parallel lens also clips geometry behind its eye: move the eye back to include it. On resize it keeps its vertical extent and shows more or less width. Zoom it by scaling `orthoHeight`.

### Project points and pick

`camera.project(point)` returns `Projection{uv, depth, inside}` from the same matrices as the image, without temporal jitter.

- **`uv`** runs from (0,0) top left to (1,1) bottom right. It is not clamped, so an offscreen label can point toward its target.
- **`depth`** is the distance along `forward` from the eye plane in world units. Use it to fade or sort labels.
- **`inside`** is true when `uv` is in [0,1] on both axes and `depth` is in [nearClip, farClip], edges included.

`camera.ray(u, v)` takes the same coordinates. A perspective ray starts on the near plane and points away from the eye. A parallel ray starts on the near plane under the cursor and travels along `forward`. Both end on the far plane, and `distance` is the length between them. `project` of any point on that ray returns the same `uv`, so hover highlights match the label.

### History and jitter

Temporal and progressive frames jitter the image by less than a pixel. Both lenses report the shift in `frame.view.jitter`. Keep HUD and picking on the unjittered `project` and `ray`.

| Change | Temporal history | Progressive accumulation |
| --- | --- | --- |
| Resize, aspect, clip planes, sampling mode | Reset | Reset |
| Switching between perspective and parallel | Reset | Reset |
| Fast travel, a turn, a roll or a zoom that gathers speed | Kept | Any change resets |
| A sudden jump of the eye, the direction, the roll or the zoom | Reset | Any change resets |
| `fovY` while parallel | Ignored | Ignored |

A jump is movement that the frames before do not explain. `CutPolicy` says how far one frame may go beyond the pace of the last one: 0.25 world units, about 20 degrees and 0.02 radians of zoom, or 2% of a parallel height. A car at any speed keeps its history. A respawn one metre away does not.

Say when you change cameras, teleport or respawn. Give every shot a number in `ViewInput::shot`, and a new number cuts. [Game cameras](game-cameras.md) count for you. Or set `ViewInput::cut` for one frame. Without a number the renderer guesses the jumps you forget, and a guess does not move [automatic exposure](exposure.md) at once.

Draw the camera where the frame shows it. A camera that moves only with a fixed physics step judders on a faster screen. Interpolate it between two steps.

### Light a parallel view

The photometric raster [Pipeline](../raysynapse/device/README.md) draws orthographic views on Direct3D 12 and WebGPU. Stage both `raysynapse_stage_pipeline(my_player)` and `raysynapse_stage_photometric(my_player)`. With a populated scene, the camera above, a window configuration and `<raysynapse/device/pipeline.hpp>`, create the pipeline once and add a warm point lamp over the map.

```cpp
raysynapse::gpu::Pipeline map(scene, config, {.sceneSamples = 4, .photometric = true});
const r::lights::Light lamp{.position = {4, 3, -5}, .range = 9, .intensity = {200, 125, 70}};
map.setLights(std::span(&lamp, 1));

// Each frame. Fit the directional shadow bounds to your casters and receivers.
map.draw({.camera = camera, .width = width, .height = height, .sampling = r::Sampling::temporal},
         {}, {.center = {0, 0, 0}, .extent = 24});
```

Zooming changes the lamp's screen footprint. Its range and falloff still use world metres. Reflections see one viewing direction across the image. Clustered lights, fog and temporal history use depth along the camera axis. The shadow map has its own projection. Set `sceneSamples = 1` for a single raster sample, or use `Sampling::single` to skip temporal accumulation.

## Cost

Reuse a prepared view for picking within the same frame.

## Limits

- **Parallel views in the Pipeline** need photometric raster. They do not work with active ray tracing, reverse depth or an atmosphere atlas.
- **The forward Device** draws parallel views with `Sampling::single`. For `renderTo`, prepare the packet at the [target size](display.md) with a matching aspect.
- **Precision.** `project`, `ray` and the image share one view matrix in single precision. Tens of thousands of units from the origin, positions and the view direction lose precision visibly. Keep coordinates near the camera with [world coordinates](../raysynapse/world/README.md).
- **Screen points lose depth.** Pick with a ray and keep the original viewport.
- **No projection.** A perspective lens returns no value for points on or behind the eye plane. Points between the eye and the near plane project with `inside` false. A parallel lens places every finite point and reports points outside the clip range with `inside` false.

## When it fails

- **`std::invalid_argument("Invalid render view")`.** `renderer.prepare` throws this for an invalid camera and keeps the previous history. `camera.valid()` gives the same answer without throwing. Check for a unit `forward`, a non-parallel `up`, positive finite clip planes and a finite non-negative `orthoHeight`, then retry.
- **A valid-looking camera is rejected.** Its extent or matrices overflow or collapse: a denormal aspect or height, a perspective `nearClip * farClip` beyond the float range, or an eye so far out that `eye + forward` rounds back to `eye`. Bring the values into a normal float range.
- **`draw` throws `std::invalid_argument` for a parallel view.** Active ray tracing, reverse depth or an atmosphere atlas is on. Use the settings above, or switch back to perspective with `orthoHeight = 0`.
- **`project` returns no value.** The camera is invalid, the point is not finite or the result overflows.
- **`ray` returns no value.** Its length overflows, for example with `farClip` near the largest float.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#cameras-and-projection)
