# Skip what the camera cannot see

A town or a building holds far more than a player sees at once. The renderer leaves out objects outside the view and objects behind others, so a frame costs about what shows. The picture stays the same in every pixel. The stock path does this by default, and the forward device can test the view on the graphics card.

## Turn it on

**Hidden objects are skipped on every tier with shadow pages, Medium and High in the starter.** A game does nothing for it. To compare, add `q.occlusionCulling = false;` before `return q;` at the end of the first `quality` in `raster.hpp`. In your own loop set `q.shadowPages = 4;` for the Pipeline and leave `q.occlusionCulling` alone.

`raysynapse_stage_photometric` already stages the shaders. A player without it calls `raysynapse_stage_occlusion_culling`.

### Isolate a preview or a map

When a view owns a known subset of the scene, its drawing policy can skip other draws before preparing their materials and transforms.

```cpp
struct Preview : raysynapse::render::ScenePolicy {
    unsigned plate = 0;
    bool excludeDraw(unsigned id) const { return id != plate; }
};
```

Only exclude a draw if **no pass in that view needs it**. Keep an offscreen object that can cast a shadow, appear in a reflection or affect indirect light. Ordinary camera movement should use the built-in culling. Excluded draws skip the policy's other callbacks and lose their motion history. On return the first frame uses the current transform for both poses. The renderer still walks the draw IDs and disables stationary surface reuse for this view.

### See what it leaves out

```cpp
const auto state = pipeline.occlusionCulling();
if (state.technique != raysynapse::gpu::CullingTechnique::occlusion)
    std::cerr << "Only the view is tested. " << state.reason << '\n';
```

| Field | What it says |
|---|---|
| `technique` | `occlusion`, or `view` when only objects outside the view are left out |
| `reason` | The setting or the limit of the device in the way |
| `tested` | Objects that a frame a moment ago looked at |
| `hidden`, `triangles` | Of those, the ones it left out, and the triangles they have |
| `bytes` | Memory of all buffers of the test, also those that the processor writes or reads in each frame in flight |

Pass the number of a [render target](display.md) for its view. The starter writes `technique` and `reason` to its [state](agents.md) as `rendering.culling` and `rendering.cullingReason`. The [TypeScript package](typescript.md) has the option `occlusionCulling` and reports `renderer.stats.culling`.

### Cull forward draws on the GPU

A game with its own passes on `raysynapse::gpu::Device` can test the view in a compute pass. Stage both shader sets.

```cmake
raysynapse_stage_forward(my_player)
raysynapse_stage_culling(my_player)
```

Turn on the device option, then ask for a GPU-driven packet in each frame that should use it.

```cpp
#include <raysynapse/device/device.hpp>
#include <raysynapse/render/renderer.hpp>

void draw(raysynapse::render::Scene& scene, const std::filesystem::path& shaders) {
    raysynapse::render::Renderer<> renderer(scene);
    raysynapse::gpu::Device device(scene, {.width = 960, .height = 540, .shaderDirectory = shaders,
                                       .gpuCulling = true});
    const raysynapse::render::ViewInput input{
        .camera = {{0, 1, 5}, {0, 0, -1}, 1.f, 960.f / 540, .1f, 100.f},
        .width = 960, .height = 540, .gpuDriven = true};
    device.render(renderer.prepare(input));
}
```

`input.gpuDriven = false` goes back to the CPU for a frame. Where the graphics card cannot test the view, the CPU does the same for every frame and `device.cullingReason()` says why. It is empty while the card does it. In a browser this path needs the `indirect-first-instance` feature, which the page asks for when it creates the device.

```js
const name = 'indirect-first-instance';
const requiredFeatures = adapter.features.has(name) ? [name] : [];
const device = await adapter.requestDevice({ requiredFeatures });
```

### Check it

[Kit check](../examples/kit-check/README.md) walks between rows of walls with and without hidden objects and compares every picture of the stock path. [Cull probe](../examples/cull-probe/probe.hpp) does the same for the forward device and names the path of each capture as `gpu` or `host`.

```powershell
cmake -S examples/cull-probe -B out/cull-probe
cmake --build out/cull-probe --config Release
out/cull-probe/player/cull-probe.exe out/cull-probe/captures --debug
```

| Exit code | Meaning |
|---|---|
| 0 | Every pair is identical and every tested view used GPU culling |
| 1 | A view differs |
| 2 | The probe could not run |
| 3 | The views match but at least one fell back to the host |

```sh
emcmake cmake -S examples/cull-probe -B out/cull-probe-web -DCMAKE_BUILD_TYPE=Release
cmake --build out/cull-probe-web
node examples/cull-probe/check.mjs out/cull-probe-web/player out/cull-probe-web/captures
```

The browser check needs Playwright with Chromium. Set `CULL_PLAYWRIGHT` to its module path if it is installed elsewhere. It runs with the feature and again with `?fallback`.

## Cost

For contributors, [visibility recording](../raysynapse/device/passes/visibility.hpp) checks the order of the predicted and recovery draws, and the [test for hidden objects](../raysynapse/device/passes/hidden-objects.hpp) refuses missing storage and a wrong order. In a test build, run `ctest -R raysynapse-visibility-schedule-tests --output-on-failure`. For visible results, use the moving camera and occluders in this guide.

- **It saves the most where much is hidden.** On an RTX 4090 a town of 81 million triangles takes about half as long in a street and along a wall, and a third less over the roofs. In a browser it saves as much. All times [on Windows](progress.md#skip-objects-behind-others) and [in a browser](progress.md#time-a-browser-without-its-waits).
- **Where nothing is hidden** it costs almost nothing. Such a view tests in every eighth frame only, which then takes 0.1 to 0.2 ms longer.
- **Processor.** With 5,000 objects in view it takes up to 0.4 ms more of the processor on Windows and 0.6 ms in a browser.
- **Memory.** About 3 MB of graphics memory for each view at 1920 × 1080, shared with virtual geometry. The shaders add 3 KB to a compressed browser download.
- **The forward device** adds one compute pass for each view and one indirect call for each draw in a browser. Its opaque draws keep their order, which can add overdraw. Its speed has not been measured.

## Limits

**Hidden objects on the stock path**

- **The test uses the box of an object.** It takes `Draw::minimum` and `Draw::maximum`, moved by the node and grown by `DrawStyle::padding`. A body that moves outside its box can vanish. A [stage](stage.md) keeps the boxes of animated models right.
- **Whole objects only.** One wall mesh around a whole city is never hidden. Cut large models into parts, or let [virtual geometry](virtual-geometry.md) test their pieces.
- **Small objects draw without a test.** Below 128 triangles the test costs more than the object.
- **The camera only.** Shadow pages and mirrors draw every object in their view.
- **Some settings turn it off for the whole pipeline.** `reason` names the one: no photometric raster, no shadow pages, ray tracing, `directionalRefinement`, `sampleCutouts`, `Scene::thin` or more than 65,536 draws. `jointFiltering` and `differentialMotion` cannot be combined with shadow pages, so they rule it out too.
- **Glass and other blended surfaces** hide nothing and always draw.

**Forward draws**

- **The view only.** Objects hidden by others still draw. The box comes from `Draw` alone, without padding.
- **Never culled.** Skinned draws in the `scene.deform` tail, inverted bounds and projective or non-finite matrices.
- **A run of copies is kept whole** when any of them is in view. Blended draws stay on the CPU.
- **Coplanar surfaces** of different draws can come out differently, because the draws are not sorted.
- **`Device` only.** `renderTo` and `Pipeline` take direct packets.
- **An empty scene, or more draws than the card tests in one pass** (4,194,240, or fewer on a smaller card), stays on the CPU with the same picture. So does a card or a browser without indirect draws that start at any object. All but the empty scene print one message.

## When it fails

- **`technique` is `view`.** Read `reason`. Change the setting it names, or leave it: the picture is complete either way.
- **`reason` says that its shaders are not staged.** Add `raysynapse_stage_photometric` or `raysynapse_stage_occlusion_culling` to CMakeLists.txt and build again.
- **`reason` says that the browser is still compiling, or that it has not allocated the memory yet.** Wait a moment. It starts by itself.
- **`reason` says that the GPU has too little free memory.** Every object in that view draws, and the other views go on. The view tries again after 300 of its frames or a scene edit.
- **An object vanishes behind a wall that it reaches past, or near the edge of the screen.** Its box is smaller than what it draws. Enlarge the `Draw` bounds, or raise `Material::displacement` for a shader that moves vertices.
- **`Only Device::render with Config::gpuCulling accepts gpuDriven frames`.** Set `gpuCulling`, or prepare a direct packet.
- **`cullingReason()` says that the scene has no draws.** The device was made before the first content. Create it again when that is there. The number of draws of a device never changes.
- **Missing `cull.dxil` or `cull.wgsl` at startup.** Call `raysynapse_stage_culling` for the target.
- **`Rebuild the device after scene topology changes`.** Reserve [mesh pages](streaming.md) before construction, or create the renderer and device again when the number of draws changes.
- **`GPU culling capacity exceeded` on stderr.** The packet repeats draw IDs. The CPU culls that frame.

[Compiled example](../examples/stage-check/main.cpp) · [How this was measured](progress.md#skip-objects-behind-others) · [How it works](engineering/how-it-works.md#culling)
