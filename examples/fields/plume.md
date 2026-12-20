# A 3D smoke chamber

The [plume program](plume.slang) reuses the same [driver](main.cpp) as the water and depth tests. A moving vent releases hot smoke in a two-metre cube. Look for an asymmetric rising trail, a darker core, a lit edge and clear background beyond the volume. There is no prescribed wave, beach, surface intersection or mesh deformation.

Build the `plume` target with the [field examples](CMakeLists.txt). On Windows run these from its `plume` output directory with fresh filenames.

```powershell
.\fields.exe early.png 1 1 run
.\fields.exe rising.png 120 1 run
.\fields.exe frozen.png 120 1 pause
.\fields.exe restarted.png 120 1 reset
.\fields.exe empty.png 120 1 clear
```

Compare decoded pixels on one adapter. The frozen frame should match the rising frame. The restart clears the previous plume and repeats the first tick. A clear without a step leaves the background. A streak, repeat of the old plume or disappearing smoke after resize indicates a state or ordering error. Keep `field-step` and both `field-resolve` variants from the same target together if rebuilding.

## Solver contract

Each frame supplies one float4 whose first component is source time in seconds. Each tick advances exactly 1/60 s. Drive the model with ten dispatches per tick. The step count selects solver phases, so changing it does not change elapsed time. Zero dispatches display the last complete tick. To test more pressure iterations, increase the positive count for this workload in [main.cpp](main.cpp).

The model uses a staggered 48 × 48 × 48 grid with cell width 1/24 m. X varies fastest. The positive X, Y and Z face velocities in m/s share a record with cell-centred smoke density. A second layer at offset 110592 stores pressure potential, temporary divergence, key-light transmission and heat. The renderer owns two copies of these 221184 float4 records, totalling 6.75 MiB of simulation state. There are 3456 workgroups of 64 threads per dispatch.

| Dispatch index | Work |
|---|---|
| 0 | Backtrace each velocity component on its corresponding face lattice. Advect heat and density at cell centres. Apply decay, moving jet and buoyancy. |
| 1 | Take positive minus negative face velocities and sum the differences to get divergence times cell width. |
| 2–8 | Solve the discrete Poisson equation approximately with weighted Jacobi iterations, using the previous pressure as a starting guess. |
| 9 | Subtract the forward pressure difference at each positive face. Reuse the divergence channel for density and integrate attenuation toward a diagonal light. |

With potential `q = pressure × dt / (air density × cell width)`, one Jacobi target is `(sum of six adjacent q values − scaled divergence) / 6`. Each iteration moves 84% toward that target. The five solid walls use zero normal velocity and zero normal pressure gradient. The top has zero exterior pressure and a tracer dissipation band.

The resolve clips the volume interval to the first opaque sample. It uses midpoint integration at up to 111 points, trilinear density and key transmittance, extinction per segment and a constant sky fill. Extinction, light and source strength are illustrative. No temporal jitter is required for a stationary view.

## Limits and references

This is a low-resolution, approximate projection for smoke. Seven iterations leave residual divergence. Linear advection diffuses the tracer, and the light model omits multiple scattering. Do not rely on this example for liquid volume conservation. A different solver can change the record layout, update rules and integration method together.

The update follows [Stam, Stable Fluids, 1999](https://www.dgp.toronto.edu/public_user/stam/reality/Research/pdf/ns.pdf) and the [3D advection, projection and ray integration discussion by Crane, Llamas and Tariq, GPU Gems 3, chapter 30](https://developer.nvidia.com/gpugems/gpugems3/part-v-physics-simulation/chapter-30-real-time-simulation-and-rendering-3d-fluids). The local program uses first-order backtracing to keep the state compact. Chapter 30 discusses higher-order correction and the effects of pressure iteration count. All shader code here is original.
