# Cull forward draws on the GPU

`Config::gpuCulling` lets the forward `engine::gpu::Device` test opaque draws against the view in a compute pass. Each surviving draw keeps its instance count and each culled draw gets zero. It is off by default, and the existing shaders and CPU path are unchanged when it is off.

The speed has not been measured. Compare it with the CPU path in your own scene before keeping it on.

## Turn it on

Stage both shader sets in CMake.

```cmake
engine_stage_forward(my_player)
engine_stage_culling(my_player)
```

Enable the device option, then request a GPU-driven packet for each frame that should use it.

```cpp
#include <engine/device/device.hpp>
#include <engine/render/renderer.hpp>

void draw(engine::render::Scene& scene, const std::filesystem::path& shaders) {
    engine::render::Renderer<> renderer(scene);
    engine::gpu::Device device(scene, {.width = 960, .height = 540, .shaderDirectory = shaders,
                                       .gpuCulling = true});
    const engine::render::ViewInput input{
        .camera = {{0, 1, 5}, {0, 0, -1}, 1.f, 960.f / 540, .1f, 100.f},
        .width = 960, .height = 540, .gpuDriven = true};
    device.render(renderer.prepare(input));
}
```

Set `input.gpuDriven = false` on any frame to return to CPU culling with the same device. A wireframe material makes the renderer do this by itself.

## Enable the browser feature

The WebGPU path needs the `indirect-first-instance` feature. Request it when the page creates the device.

```js
const name = 'indirect-first-instance';
const requiredFeatures = adapter.features.has(name) ? [name] : [];
const device = await adapter.requestDevice({ requiredFeatures });
```

Without the feature the device prints one message to stderr, runs the same test on the CPU and issues direct draws. The frame still renders and the host needs no extra code.

## What is never culled

- Draws in the `scene.deform` tail, because skinned vertices can leave their bounds.
- Draws with inverted or non-finite bounds.
- Instances with a projective or non-finite world matrix.

Shears, mirrors, moving nodes and orthographic cameras use the exact box corners. The device rereads `Draw::minimum` and `Draw::maximum` each frame, so a host can move or enlarge them.

## Recover from errors

| Symptom | Action |
|---|---|
| `Only Device::render with Config::gpuCulling accepts gpuDriven frames` | Set `gpuCulling`, or prepare a direct packet. `renderTo` and `Pipeline` always need direct packets |
| Missing `cull.dxil` or `cull.wgsl` at startup | Call `engine_stage_culling` for the target |
| `Rebuild the device after scene topology changes` | Reserve [mesh pages](streaming.md) before construction for live changes. Recreate the renderer and device if the actual draw count changes |
| `GPU culling capacity exceeded` on stderr | The packet repeats draw IDs. That frame is culled on the CPU |
| A displaced object disappears near the screen edge | Enlarge its `Draw` bounds |

## Known limits

- `DrawStyle::padding` does not reach the device. Every opaque ID in a GPU-driven packet is tested against its `Draw` bounds, including draws with `DrawStyle::indirect = false`. Enlarge the bounds instead.
- Opaque draws keep submission order instead of sorting front to back. This can add overdraw, and coplanar surfaces from different draws can resolve differently.
- The test covers the view frustum only. Hidden objects inside the view are still drawn.
- A merged instance run is kept whole when any of its copies is visible.
- Transparent draws stay sorted and culled on the CPU.
- WebGPU records one indirect call per command, including culled ones. D3D12 uses one call per material run.
- The test uses the zero-to-one clip depth of D3D12 and WebGPU. It culls a box that lies wholly between the camera and the near plane, for perspective and orthographic views.
- A box within a small rounding margin of any clip plane is kept.
- Survivor counts are not read back.

## Check it

[Cull probe](../examples/cull-probe/probe.hpp) draws the same views with CPU and GPU culling and compares the pixels. It alternates a dense view with a nearly empty one and covers moving, sheared, merged and transparent draws.

```powershell
cmake -S examples/cull-probe -B out/cull-probe
cmake --build out/cull-probe --config Release
out/cull-probe/player/cull-probe.exe out/cull-probe/captures --debug
```

Each line names the path as `gpu` or `host`, and so does the capture file. Exit code 0 means every pair is identical and every tested view used GPU culling. Code 1 means a view differs, code 2 means the probe could not run and code 3 means the views match but at least one fell back to the host. `--debug` enables the D3D12 debug layer.

```sh
emcmake cmake -S examples/cull-probe -B out/cull-probe-web -DCMAKE_BUILD_TYPE=Release
cmake --build out/cull-probe-web
node examples/cull-probe/check.mjs out/cull-probe-web/player out/cull-probe-web/captures
```

The browser check needs Playwright with Chromium. Set `CULL_PLAYWRIGHT` to its module path if it is installed elsewhere. It runs the page with the feature and again with `?fallback`, then prints the requested and used path for each. Exit code 3 means the views match but the requested path did not run, for example when the adapter lacks `indirect-first-instance`.

The probe works out the path from the same capability check and planner as the device. The browser page also compares it with the fallback message from the device. The kept counts are calculated on the CPU, not read from the GPU. To open the page yourself, run `node examples/cull-probe/serve.mjs out/cull-probe-web/player`.

The [CPU tests](../engine/device/cull-tests.cpp) cover the shared test, command layout and fallback without a GPU.

## Cost

Budget visibility work per view, including shadow views.

## Limits

Expand bounds for deformation or disable culling for that object.

[Compiled example](../examples/stage-check/main.cpp) · [How this was measured](progress.md)
