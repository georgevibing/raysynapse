# Example walkthrough — The Last Coal

**Experimental example.** Start with [grid transport](flow.md) for a content-independent solver. Here [The Last Coal](../examples/last-coal/README.md) supplies its own [combustion shader](../examples/last-coal/combustion.slang), [volume shader](../examples/last-coal/pyro-render.slang) and [uniform block](../examples/last-coal/fire.hpp). The host chooses the three fuel shapes, controls and optical response. This study approximates a small wood fire. It cannot predict temperatures, smoke exposure or fire spread.

## Connect the fuel and the visible grain

Open [the live study](https://georgevibing.github.io/raysynapse/last-coal/?hearth&scatter&refraction&water&shore). Pause and press **P**. Look for the gaps between the reflected iron legs. Zoom in and advance one tick at a time with the period key. Press **B** to compare how the roots meet the wood. Restart to compare the whole simulation.

[Water](../examples/last-coal/water.slang) is a separate example pass. The host mirrors the geometry about a level plane, clips submerged fragments and integrates the current flame and smoke up to the nearest reflected surface. The ripple normal steers the lookup. A second ray samples the bed through the water. Where a stone sticks out, its own depth keeps it dry. The [dielectric helpers](../engine/device/shaders/dielectric.slang) only need vectors, distances and an index ratio. Your scene supplies the meshes, targets, materials and lighting.

The host projects each sample onto the nearest log in [billet.slang](../examples/last-coal/billet.slang). A broad field controls where the gas escapes. A finer pattern breaks up the glowing seams on the surface. Both use stationary coordinates, so a moving camera cannot drag the grain through the wood. The volume uses the current gas, heat, soot and reaction fields. [Scattering and refraction](medium.md) take ordinary radiance and index gradients. Another application can provide its own sources, grids and shaders.

In the example uniform, bits 8 and 16 of `options.x` select the grain burn and its extra lighting cache respectively. The shadow records retain their original two channels. Their last two channels carry indirect sky and fuel coefficients. Refresh lighting on a paused frame when enabling the extra bounce. These bits belong to this example.

## Light the surfaces

In [The Last Coal](../examples/last-coal/README.md), the [host boundary](../examples/last-coal/bed.slang) closes the iron wall and models a few last pockets of gas in the wood. It reads residual heat from the host frame immediately after the standard simulation block. The core solver also builds without this extension.

Call `coal::fire::lightLayout(nx, ny, nz)`. Bind simulation constants at 0, the latest scalar field at 2 and a writable buffer of at least `layout.records` float4 values at 3. After projection dispatch [`lightMain`](../examples/last-coal/fire-lights.slang) with `(layout.groups, 1, 1)`. The first six groups integrate light in a 3 × 2 partition of the volume. XYZ gives a world-space centroid. W gives a brightness weight scaled by cell volume. Ignore the position when the weight is zero. This is a relative signal, without photometric units.

The other groups compute optical depth toward the sky and fuel at half resolution on each axis. These samples start at record 6. The camera and water rays share that result. At the example's resolution the dispatch uses 518 groups and 65,542 float4s. Invalid grid dimensions or a dispatch over 65,535 groups throw before any GPU work.

Transition that buffer to shader read before the opaque pass. The example borrows the temporary velocity grid after projection and reads the result at binding 10. Finish all reads before the next simulation tick overwrites it. The [surface shader](../examples/last-coal/coal.slang) computes log and rim shadows, plus a separate reflection through the gas for shallow water.

## Run one step

1. Allocate two velocity buffers, two scalar buffers and two pressure buffers. Use the same cell count in all six. Supply the constants below. Start at tick 1.
2. Call `engine::device::flow::step(8, submit)`. The callback receives the kernel and the two **read** slots. Bind each write slot to the opposite buffer in its pair. Dispatch each axis with the cell count divided by 8, 4 and 4 respectively, rounding up. Complete the writes before the next dependent dispatch.
3. Draw from velocity and scalar slot 0. Render as many views as needed. Advance once per simulation tick. On pause keep reading the finished buffers. To stop the source set fuel to zero and keep ticking. Smoke and residual heat will drain. To start over, replay from tick 1 with the same seed. No state persists after releasing the buffers.

The grid is Y-up with cubic cells. The linear index is `x + nx * (y + ny * z)`. Sample scalar values at `origin.xyz + (cell + 0.5) * grid.w`. At 64 × 128 × 64 with spacing 0.0125 m the domain spans 0.8 × 1.6 × 0.8 m. The buffers use 80 bytes per cell, **40 MiB** in total. Budget separately for uniforms, allocation overhead, render targets, light and any additional particle state.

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

## Compare transport and pressure

The first pass traces upstream through the previous velocity, advects the fields, mixes fuel into hot seams and exposed surfaces, and adds buoyancy and stirring. The higher-order option subtracts a local estimate of the interpolation error from the scalar sample. It uses centered second differences and clamps each component to the eight departure-cell donors. The velocity uses trilinear transport in all modes. Fine motion comes from several transverse waves with a phase perturbed by the transported tracer.

The second pass computes the flux imbalance minus the intended expansion in hot fuel. Pressure sweeps solve a six-neighbor Poisson stencil. The final pass subtracts the forward pressure gradient and closes faces at the cylinder obstacles. Negative exterior faces prescribe inflow. Positive exterior faces have zero exterior pressure. A four-cell absorbing layer reduces recirculation of clamped samples near the grid edge.

Choose an even sweep count from 2 through 64. Eight sweeps launch eleven compute dispatches per tick. The low two bits of the mode select the following combinations.

| Mode | Scalar transport | Initial pressure |
| --- | --- | --- |
| 0 | Trilinear | Zero |
| 1 | Bounded quadratic | Zero |
| 2 | Trilinear | 35% of the previous penultimate sweep |
| 3 | Bounded quadratic | 35% of the previous penultimate sweep |

Add 4 to any of these modes to try a rolling plume. The first velocity estimate averages the opposing faces. A second sample midway along that trace guides the departure point. Two larger rotating flows and a horizontal swirl act on the heated and smoky regions. Lateral motion in this plume relaxes more slowly toward the prescribed wind. This costs another trilinear velocity sample, extra face reads and additional arithmetic. The example compares mode 4 and mode 5 with jet strength 0.62, swirl 1.65 and cooling 1.58.

Keep both pressure buffers alive between ticks when reusing pressure. Reset after a grid or obstacle change. For a controlled comparison change only one bit, restart and replay the same inputs. Return to mode 1 and restart for the library default.

## Reproduce the numerical check

Use an x64 Visual Studio developer PowerShell with Slang 2026.24 on PATH. The [test](../examples/last-coal/review/pyro-tests.cpp) runs the CPU translation of the four kernels. Its generated type names depend on the Slang version. Keep the generated header with the local toolchain. The GPU builds use the [device compiler flags](../engine/device/compile.cmake).

~~~powershell
New-Item -ItemType Directory -Force out/coal-solver | Out-Null
$source = 'examples/last-coal/combustion.slang'
$entries = @()
foreach ($pass in 'advectMain','divergenceMain','pressureMain','projectMain') {
    $entries += @('-entry', $pass, '-stage', 'compute')
    slangc $source -entry $pass -stage compute -I . -matrix-layout-column-major -O2 -target dxil -profile sm_6_5 -o "out/coal-solver/$pass.dxil"
    if ($LASTEXITCODE) { throw 'DXIL build failed' }
    slangc $source -entry $pass -stage compute -I . -matrix-layout-column-major -O2 -target wgsl -DWEB=1 -o "out/coal-solver/$pass.wgsl"
    if ($LASTEXITCODE) { throw 'WGSL build failed' }
}
slangc $source @entries -I . -matrix-layout-column-major -O2 -target cpp -o out/coal-solver/pyro-cpu.hpp
if ($LASTEXITCODE) { throw 'CPU translation failed' }
cl.exe /nologo /O2 /openmp /std:c++20 /EHsc /Iout/coal-solver examples/last-coal/review/pyro-tests.cpp /Fo:out/coal-solver/check.obj /Fe:out/coal-solver/check.exe
if ($LASTEXITCODE) { throw 'Test build failed' }
& out/coal-solver/check.exe
if ($LASTEXITCODE) { throw 'Compact test failed' }
& out/coal-solver/check.exe --full
~~~

The compact run uses 32 × 64 × 32 and the full run uses 64 × 128 × 64. Both include an odd-width padding case, NaN-initialized buffers, deterministic restart through mode changes, seed sensitivity, a cold restart and a quadratic interpolation control. Each mode burns for 60 ticks in still air, 30 ticks at +0.8 m/s and 30 ticks at −0.8 m/s. Fuel and wind then stop for 60 ticks. The check rejects nonfinite fields, out-of-range scalars, flux through marked solid faces and a pressure solve that increases the sum of squared divergence errors by more than 0.1% plus a 10⁻⁷ numerical floor.

The reported RMS ratio is the square root of the total squared divergence error after projection divided by the total before projection, accounting for expansion. A smaller value means closer agreement with the expansion target. Tip height is the highest cell centre in world metres with heat above 0.38 and glowing products above 0.05. Drift is soot-weighted X velocity. Review actual rendered brightness and motion separately.

### Results on 18 December 2026

The CPU translation passed 180 ticks in each of eight modes on each grid, 2,880 ticks in all. These controls use the library multipliers of 1, seed 42 and eight pressure sweeps. The figures below use the full grid.

| Mode | RMS ratio | Drift at tick 90 (m/s) | Drift at tick 120 (m/s) | Peak heat one second after cutoff | Peak soot one second after cutoff |
| --- | ---: | ---: | ---: | ---: | ---: |
| 0 | 0.625 | 0.639 | −0.606 | 0.075 | 0.462 |
| 1 | 0.607 | 0.637 | −0.603 | 0.075 | 0.462 |
| 2 | 0.593 | 0.643 | −0.613 | 0.075 | 0.462 |
| 3 | 0.575 | 0.640 | −0.611 | 0.075 | 0.462 |
| 4 | 0.649 | 0.556 | −0.560 | 0.039 | 0.181 |
| 5 | 0.626 | 0.547 | −0.566 | 0.056 | 0.275 |
| 6 | 0.616 | 0.565 | −0.570 | 0.037 | 0.166 |
| 7 | 0.594 | 0.554 | −0.577 | 0.055 | 0.269 |

A trial reusing 75% of the penultimate pressure passed the compact run and failed at full resolution. At tick 80 the squared divergence error grew from 798.226 to 979.257. The reduced 35% factor passed that check. This leaves an appreciable residual. Keep the zero-pressure control and test new wind and obstacle layouts before drawing conclusions about reuse.

In a separate still-air CPU comparison with the example multipliers, full grid and seed 42, mode 1 produced a mean tip of 0.764 m over ticks 80 through 144. Mode 5 gave 0.771 m. For cells above 0.76 m the soot-weighted RMS horizontal speed rose from 0.171 to 0.285 m/s, while the mean vertical speed fell from 0.662 to 0.638 m/s. The sum of the soot field in those upper cells rose by 59%. Check both the movement and the additional optical thickness in motion.

The solver uses approximate combustion and a limited pressure solve. Grazing transport can cross thin features. The three closed cylinders omit split edges, grate bars and the bowl. The velocity limit is 4 m/s, over five cells per tick on the full grid. Validate substeps, soot loss, boundary reflections and moving obstacles before expanding the scope. The CPU check cannot establish visual quality, GPU execution, cross-device agreement or frame cost.
