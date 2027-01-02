# Custom pixels and fields

Give the Pipeline a Slang shader to change the camera image before display. If the effect needs memory, add a field of four-component records that your shader updates on the GPU and your game can read back.

## Turn it on

The [field declarations](../raysynapse/device/field.hpp) are available through `raysynapse/device/pipeline.hpp` as before. For a host that only builds a field description, include `raysynapse/device/field.hpp` directly. Use the same device target when linking.

Start with a [photometric Pipeline](game-api.md#which-draw-call-should-i-use) and an opaque object in the camera view. Choose one program per Pipeline. A **resolve** combines the samples of the rendered scene into the final image. A **field** adds persistent data and compute work before that image is shaded.

| What the game supplies | Stage in CMake | Set before construction | Change each draw |
|---|---|---|---|
| Pixels, parameters and optional images | `raysynapse_stage_resolve(game tint.slang)` | `quality.resolve = &program` | `effects.resolve` |
| One new value per field record | `raysynapse_stage_field(game fade.slang)` | `quality.field = {inputs, states}` | `FieldFrame::inputs` and `steps` |
| Several kernels with different inputs and outputs | `raysynapse_stage_field_graph(game transfer.slang)` | `quality.field = {inputs, states, true}` | `FieldFrame::inputs` and `passes` |

### Shade a pixel

For a cool tint on geometry, put this in your own `tint.slang`. Leave uncovered pixels unchanged. The colour is linear with exposure already applied.

```hlsl
bool resolvePixel(float2 pixel, inout float3 colour) {
    if (resolveDepth(int2(pixel), 0) == 0.) return false;
    colour *= resolveParameter(0).xyz;
    return true;
}
```

With the device module enabled and `slangc` available, add these lines to the [game target](build.md#integrate-with-cmake). Keep different programs in separate shader directories. An [installed device SDK](../examples/fields/README.md#use-the-installed-sdk) has the same target and the same staging calls.

```cmake
target_link_libraries(game PRIVATE RaySynapse::device)
raysynapse_stage_pipeline(game)
raysynapse_stage_photometric(game)
raysynapse_stage_resolve(game tint.slang)
```

Supply your scene and device configuration once. Keep the scene and Pipeline alive across frames.

```cpp
#include <raysynapse/device/pipeline.hpp>

namespace gpu = raysynapse::gpu;
const gpu::ResolveProgram program{};
gpu::Quality quality{.photometric = true, .resolve = &program};
gpu::Pipeline pipeline(scene, config, quality);

// Each frame, after updating the scene and camera
gpu::Effects effects;
effects.resolve.enabled = true;
effects.resolve.parameters[0] = {.4f, .75f, 1.f, 0.f};
pipeline.draw(view, light, effects);
```

You should see less red on the object while the background stays the same. Set `enabled` to false to draw the ordinary image. The example uses sample zero. At a mixed edge, inspect all `resolveSamples` with `resolveDepth` and `resolveColor`. Depth is positive along the camera axis, with zero for empty space. Return true for a changed pixel to discard its previous motion history. Leave the colour untouched when returning false.

The program can borrow textures and sampler choices during construction. Each draw accepts nine finite `float4` parameters. The shader can query the camera, time, directional light and screen colours. See [programmable pixels and fields](../raysynapse/device/README.md#programmable-pixels-and-fields) for the binding layout and units.

### Keep a value between draws

For a gradual colour change, replace the last staging line with `raysynapse_stage_field(game fade.slang)`. Put both functions in `fade.slang`. The update reads the previous state. The pixel shader sees the result of the last step and receives linear radiance before exposure.

```hlsl
#ifdef FIELD_STEP
float4 fieldStep(uint i, uint stepIndex, uint steps) {
    return saturate(fieldRead(i) + fieldInput(0));
}
#else
bool fieldShade(FieldRay ray, inout float3 radiance) {
    if (ray.limit >= 1.e8) return false;
    radiance = lerp(radiance, float3(1., .2, .025), fieldRead(0).x);
    return true;
}
#endif
```

Replace the resolve setup and draw above with the following. Both counts are in records. The game chooses their meaning and the time represented by each step.

```cpp
gpu::Quality quality{.photometric = true, .field = {1, 1}};
gpu::Pipeline pipeline(scene, config, quality);

// Each frame
const glm::vec4 inputs[]{{.125f, 0.f, 0.f, 0.f}};
pipeline.drawField(view, {.inputs = inputs}, light);
```

The object reaches the warm colour in eight updates. Pass `.steps = 0` with the inputs to show the retained value. Pass `.reset = true` to clear it before stepping. A camera cut or resize keeps the simulation. An empty `FieldFrame{}` skips both update and shading. Input records, passes, ranges and predecessor lists are borrowed until the draw returns.

### Schedule work and read results

Use the [field examples](../examples/fields/README.md) for a grid, a volume and a transfer between particles and cells. For a graph, leave `steps` at 1. Supply a `FieldNode` per dispatch with a kernel number, lane count, ranges and predecessor indices. The shader's `fieldKernel(lane, kernel)` runs once per lane. Give overlapping ranges a dependency whenever either pass writes. Use one writer per destination for `fieldScatter`. For many writers to one counter use `fieldAdd` on an atomic range. It adds unsigned 32-bit words with wraparound. Read the result in a dependent pass. Empty passes with inputs pause the graph.

To send a result to the game, set `frame.copy = {tag, first, count}` on the submitted `FieldFrame`. Use a unique nonzero 64-bit tag. On the submitting thread, call `pipeline.pollField(tag, destination)` with exactly `count` records. False leaves the destination untouched. Yield to the browser or do other work before trying again. True consumes the snapshot. Apply a returned force once, to the simulation tick it belongs to.

On WebGPU a camera or surface wait can submit lighting work before the picture is ready. Retry the same simulation tick and tag. Field updates and copies run only on the attempt that reaches the resolve. WebGPU can report a rejected submission asynchronously even without a snapshot. If the pipeline reports an unconfirmed update or a missed copy, recreate the pipeline and restore the field from a known state before continuing. A successful map alone cannot prove that the GPU wrote the requested records. Treat all pending tags as unavailable after a submission failure, including earlier snapshots. Keep the last successfully consumed state separately.

For an untagged field that needs an exact tick count, use the [example's draw call](../examples/fields/main.cpp) with `FrameStats::Totals`. It advances only when `views` is one. The shorter `drawField` call does not return this information. A tagged request that misses the surface reports an exception without consuming the tag. If only the presentation fails, the queue already has the copy: poll the tag as usual and do not repeat the step.

## Cost

- The pixel shader runs across the primary view. At 4× sampling the field shader can run four times at an edge. A resolve can upload up to 12 images and use four extra samplers. Budget four bytes per RGBA8 texel or eight per RGBA16F texel, including every layer and mip.
- An active field uploads 16 bytes per input record each draw. Each state record needs 32 bytes across two alternating buffers, or 16 bytes in a graph. Allow extra space for upload buffers and dispatch constants. The GPU executes passes in order.
- A requested copy transfers up to 65,536 records. Three copies may be outstanding. Each used slot holds the largest copy it has carried, up to 1 MiB, plus four bytes. A reset copies zeros from up to 1 MiB that the field keeps. Waiting for every copy before submitting the next draw can stall the game.

## Limits

These experimental programs use one primary perspective view with photometric raster and 1× or 4× samples. Keep ray tracing, the atmosphere atlas, alternate raster, the output pass, temporal scaling and additional render targets off. Disable surface inspection. A custom resolve rejects visible blended geometry and illuminance measurement. Fields require measurement off. See the [compatibility table](game-api.md#raster-option-reference).

Each field count is 1–4,194,240. Use up to 64 steps or graph nodes per draw and up to 12 ranges per node. The interface accepts records and declared images. It cannot bind arbitrary GPU handles, insert graphics passes or write external textures. Recentring and lens or shutter blur skip changed pixels because their new depth is unknown. Bloom gathers neighbouring samples from the original scene. A screen query can miss hidden and off-screen surfaces. Supply an environment or another colour for a miss. Your game owns simulation rules, collision data and stability.

## When it fails

If staging fails, check the selected helper, shader directory and entry point. For an invalid input count, supply the exact reserved count of finite records or pass `{}` to `drawField` to show the scene without the effect. For a graph error, check the reported nodes for overlapping writes, missing edges or a cycle. If a browser loses the records of a snapshot, `pollField` reports it and frees the tag. The field goes on, so request them again. Consume an outstanding copy before requesting a fourth. A wrong destination size leaves the request valid. Discard pending tags when recreating the Pipeline after device loss.

[Compiled example](../examples/fields/main.cpp) · [How this was measured](progress.md#programmable-pixels-and-field-passes)
