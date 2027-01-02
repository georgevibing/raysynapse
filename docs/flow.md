# Move a field through a grid

Carry four values of your choosing through a 3D grid on the GPU, for example two dye concentrations. You supply the velocities and decide how to draw the result. The [flow solver](../raysynapse/device/flow.hpp) is experimental.

## Use it

### Plan a step

```cpp
#include <raysynapse/device/flow.hpp>
namespace flow = raysynapse::device::flow;

int main() {
    flow::Params params{
        {9, 5, 7, .125f},   // Width, height, depth and cell width in metres
        {0, 0, 0, .5f},     // Lower corner and seconds per tick
        {.25f, 0, 0, 0},    // Inflow in m/s, no speed cap
        {}                  // Cold pressure solve and linear sampling
    };
    auto grid = flow::layout(params);
    unsigned passes = 0;
    flow::step(8, [&](flow::Dispatch pass) { ++passes; });
    return grid.cells == 315 && grid.bytes == 25200 && passes == 11 ? 0 : 1;
}
```

This calculates storage and dispatches on the CPU. To run it, use the [CMake setup for a standalone host](fx-runtime.md). The default [Slang kernels](../raysynapse/device/shaders/flow.slang) transport a passive field.

| Setting | Meaning | Range |
|---|---|---|
| `grid.xyz` | Cells along each axis | Integers from 3 to 2,048, at most 2²⁸ cells in all |
| `grid.w` | Cell width, in metres | Above 0 |
| `origin.xyz`, `origin.w` | Lower corner, and seconds per tick | Tick above 0 |
| `boundary.xyz` | Inflow at the negative faces, in m/s | Finite |
| `boundary.w` | Speed cap. 0 has none | 0 or more |
| `options.x` | Fraction of pressure retained between ticks. 0 is a cold solve | 0 to 1 |
| `options.y` | 1 for bounded quadratic scalar sampling, 0 for linear | 0 or 1 |
| `step(sweeps, ...)` | Pressure sweeps per tick | Even, 2 to 64 |

### Supply buffers

Allocate two sets of the following buffers. Store X first, then Y, then Z.

| Data | Per cell | Read binding | Write binding |
| --- | --- | --- | --- |
| Velocity on positive faces and spare component | float4 | 1 | 3 |
| Four scalar values | float4 | 2 | 4 |
| Pressure and divergence | float2 | 5 | 6 |

Bind the 64-byte `Params` block at 0. Initialize both sets, including pressure, before the first tick. Start with a uniform velocity of (0.25, 0, 0, 0). Set a single cell at (2, 2, 2) to (0.25, 0.5, 0.75, 1). In this example the whole value moves to (3, 2, 2) in one tick.

For each callback, bind velocity and scalars from `pass.field`, pressure from `pass.pressure` and writes to the opposite slots. Dispatch `grid.groups` and finish writes before the next dependent pass. The kernel order is `advectMain`, `divergenceMain`, an even 2–64 sweeps of `pressureMain` and `projectMain`. Draw from slot zero. Reuse it for extra cameras. Pause by skipping the step.

### Add a different source

Define `FLOW_CUSTOM` and supply a compatible `FlowParams` with `grid` and `origin`, your own advection step, inflow, expansion, pressure retention and speed limit. Write velocity W below −1.5 only to mark a solid in the intermediate field. The [example shader](../examples/last-coal/combustion.slang) implements these hooks. Its block, lighting and optical model belong to that example.

## Cost

- **Memory.** 80 bytes per cell across both sets. `grid.bytes` gives the total: 25,200 bytes for the 315 cells above.
- **Dispatches.** Three per tick plus one per pressure sweep: 11 with 8 sweeps. Each dispatches `grid.groups`.
- **Views.** Compute each stage once, however many views draw the volume.

## Limits

- **Passive transport.** The default kernels do not inject material or issue draws. No image, emitter or obstacle is implied. Use `FLOW_CUSTOM` for sources and solids.
- **Fixed boundaries.** The default boundary supplies inflow at the negative faces. The positive faces open to zero pressure.
- **Grid size.** Each dimension is an integer from 3 to 2,048, with at most 2²⁸ cells total.
- **The host owns the buffers.** The solver does not check storage, bindings or device limits.

## When it fails

- **Layout rejected.** Invalid layouts throw `std::invalid_argument` before scheduling: `Non-finite flow parameter`, `Flow dimensions must be integers in [3,2048]`, `Check flow spacing, time step, speed limit and sampling options` or `Flow buffer exceeds 32-bit byte addressing`. Correct the named setting.
- **`Use an even pressure sweep count in [2,64]`.** Pass an even sweep count in that range.
- **An allocation fails.** Check each allocation against your device limits. Validate storage and binding sizes in your host.
- **Old values return after a reset.** Clear both sets on reset.
- **Turn it off.** Skip the step to pause the field. Stop drawing from slot zero to hide it.

<a id="check-the-kernels"></a>
`make check` checks the layout, rejected inputs and dispatch order. The [kernel translation test](engineering/how-it-works.md#fluid-grids) runs the shaders on the CPU.

[How it works](engineering/how-it-works.md#fluid-grids)
