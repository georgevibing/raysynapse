# Fire and smoke in The Last Coal

A small wood fire burns in a 3D grid. Fuel, heat, soot and glowing gas rise and drift in the wind, then light the logs, the smoke and a shallow pool. The example builds on the [grid transport](flow.md) solver with shaders of its own.

## Use it

**Experimental example.** For fire in a game use [live fire and smoke](volumes.md), which burns in the stock pipeline with one call. Start with [grid transport](flow.md) for a content-independent solver of your own. Here [The Last Coal](../examples/last-coal/README.md) supplies its own [combustion shader](../examples/last-coal/combustion.slang), [volume shader](../examples/last-coal/pyro-render.slang) and [uniform block](../examples/last-coal/fire.hpp). The host chooses the three fuel shapes, controls and optical response. [Scattering and refraction](medium.md) take ordinary radiance and index gradients, so another application can provide its own sources, grids and shaders.

### Try it

Open [the live study](https://raysynapse.com/last-coal/?hearth&scatter&refraction&water&shore). Pause and press **P**. Look for the gaps between the reflected iron legs. Zoom in and advance one tick at a time with the period key. Press **B** to compare how the roots meet the wood. Restart to compare the whole simulation.

### Run one step

1. **Allocate** two velocity buffers, two scalar buffers and two pressure buffers. Use the same cell count in all six. Supply the constants below. Start at tick 1.
2. **Step.** Call `raysynapse::device::flow::step(8, submit)`. The callback receives the kernel and the two **read** slots. Bind each write slot to the opposite buffer in its pair. Dispatch each axis with the cell count divided by 8, 4 and 4 respectively, rounding up. Complete the writes before the next dependent dispatch.
3. **Draw** from velocity and scalar slot 0. Render as many views as needed. Advance once per simulation tick. On pause keep reading the finished buffers.

The grid is Y-up with cubic cells. The linear index is `x + nx * (y + ny * z)`. Sample scalar values at `origin.xyz + (cell + 0.5) * grid.w`. At 64 × 128 × 64 with spacing 0.0125 m the domain spans 0.8 × 1.6 × 0.8 m.

| WebGPU group 0 | D3D12 space 0 | Contents |
| --- | --- | --- |
| 0 | b0 | Ten consecutive float4 values, 160 bytes before allocation alignment |
| 1 and 3 | t1 and u3 | Input and output float4 velocity. XYZ stores positive-face flux velocity in m/s. W transports a signed variation in [−1, 1]. Only the intermediate slot uses −2 for wood. |
| 2 and 4 | t2 and u4 | Input and output float4 with fuel [0, 1], heat [0, 1.3], suspended soot [0, 1] and glowing products [0, 1.25]. These are normalized artist controls. |
| 5 and 6 | t5 and u6 | Input and output float2 with scaled pressure and the divergence target residual. The second component is −1000 for wood. |

All field components use 32-bit floats. Use structured buffers with strides of 16 or 8 bytes as appropriate. Some kernels omit unused bindings in the generated shader. Use a common explicit layout, separate read and write buffers, and synchronize between dispatches. On WebGPU keep each pass within the device's binding limits. On D3D12 transition resources between shader reads and unordered writes, ordering any dependent unordered accesses.

| Uniform in storage order | Settings for the control |
| --- | --- |
| `grid` | `(64, 128, 64, .0125)`. The curvature stencil requires at least three cells along each axis. |
| `origin` | `(-.4, .2, -.4, 1/60)` in metres and seconds |
| `control` | `(tick/60, fuel, windX, seed)`. Use a fuel fraction from 0 to 1, wind in m/s and a nonnegative seed below 2²⁴. At time ≤0.01667 s both advection and pressure initialization ignore prior state. |
| `logs[0..5]` | Three pairs of endpoints. Each endpoint stores XYZ in metres and W as the same positive radius. Supply two nearly parallel lower cylinders with a gap and a third crossing above them. Use distinct endpoints. |
| `options` | `(mode, jets, swirl, cooling)`. Start with `(1,1,1,1)`. The last three values are nonnegative multipliers. Keep the cooling multiplier positive for decay. |

### Choose transport and pressure

Choose an even sweep count from 2 through 64. The low two bits of the mode select the following combinations.

| Mode | Scalar transport | Initial pressure |
| --- | --- | --- |
| 0 | Trilinear | Zero |
| 1 | Bounded quadratic | Zero |
| 2 | Trilinear | 35% of the previous penultimate sweep |
| 3 | Bounded quadratic | 35% of the previous penultimate sweep |

Add 4 to any of these modes to try a rolling plume. Two larger rotating flows and a horizontal swirl act on the heated and smoky regions, and lateral motion relaxes more slowly toward the prescribed wind. The example compares mode 4 and mode 5 with jet strength 0.62, swirl 1.65 and cooling 1.58.

Keep both pressure buffers alive between ticks when reusing pressure. For a controlled comparison change only one bit, restart and replay the same inputs. Return to mode 1 and restart for the library default.

### Light the surfaces

Call `coal::fire::lightLayout(nx, ny, nz)`. Bind simulation constants at 0, the latest scalar field at 2 and a writable buffer of at least `layout.records` float4 values at 3. After projection dispatch [`lightMain`](../examples/last-coal/fire-lights.slang) with `(layout.groups, 1, 1)`.

- **The first six groups** integrate light in a 3 × 2 partition of the volume. XYZ gives a world-space centroid. W gives a brightness weight scaled by cell volume. Ignore the position when the weight is zero.
- **The other groups** compute optical depth toward the sky and fuel at half resolution on each axis. These samples start at record 6. The camera and water rays share that result.

Transition that buffer to shader read before the opaque pass. The example borrows the temporary velocity grid after projection and reads the result at binding 10. Finish all reads before the next simulation tick overwrites it. The [surface shader](../examples/last-coal/coal.slang) computes log and rim shadows, plus a separate reflection through the gas for shallow water.

In the example uniform, bits 8 and 16 of `options.x` select the grain burn and its extra lighting cache respectively. The shadow records retain their original two channels. Their last two channels carry indirect sky and fuel coefficients. These bits belong to this example.

## Cost

- **Memory.** The six field buffers use 80 bytes per cell, **40 MiB** in total at 64 × 128 × 64. Budget separately for uniforms, allocation overhead, render targets, light and any additional particle state.
- **Dispatches.** Eight sweeps launch eleven compute dispatches per tick. Compute once per tick, however many views you render.
- **Light.** At the example's resolution the light dispatch uses 518 groups and 65,542 float4s, in the borrowed velocity grid.
- **Rolling plume.** Modes 4 to 7 cost another trilinear velocity sample, extra face reads and additional arithmetic.

## Limits

- **Not a fire model.** This study approximates a small wood fire. It cannot predict temperatures, smoke exposure or fire spread.
- **Approximate physics.** The solver uses approximate combustion and a limited pressure solve. Grazing transport can cross thin features. The velocity limit is 4 m/s, over five cells per tick on the full grid.
- **Simple fuel.** The three closed cylinders omit split edges, grate bars and the bowl. Validate substeps, soot loss, boundary reflections and moving obstacles before expanding the scope.
- **Pressure reuse leaves a residual.** Keep the zero-pressure control and test new wind and obstacle layouts before drawing conclusions about reuse.
- **Relative light.** The light records are a relative signal, without photometric units.
- **Example code.** The host boundary, the grain and the `options.x` bits belong to The Last Coal. The core solver also builds without them.

## When it fails

- **`Lighting extent outside [3,2048]` or `Lighting dispatch exceeds 65535 groups`.** `lightLayout` throws `std::invalid_argument` before any GPU work. Keep each extent from 3 to 2,048 and the dispatch within 65,535 groups.
- **The light buffer is overwritten while you read it.** Transition it before the opaque pass and finish all reads before the next tick.
- **The extra bounce looks stale after you enable it.** Refresh lighting on a paused frame.
- **You change the grid or an obstacle.** Reset.
- **Stop the fire.** Set fuel to zero and keep ticking. Smoke and residual heat will drain. To start over, replay from tick 1 with the same seed. No state persists after releasing the buffers.

[How it works](engineering/how-it-works.md#fire-and-smoke)
