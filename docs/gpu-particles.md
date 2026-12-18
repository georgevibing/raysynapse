# GPU particles

**Experimental.** The [host interface](../engine/device/particles.hpp) describes the buffers and dispatches. The [Slang kernels](../engine/device/shaders/particles.slang) update a fixed number of slots. [The Last Coal](../examples/last-coal/README.md) uses stable depth order and indirect drawing. Pass `--dense` on Windows or `?dense` on the web to compare the cost of drawing every slot directly.

## Try a point source

Create one frame, allocate the three buffers using the returned byte counts, and supply their bindings to the compute pipeline. The call to `schedule` invokes a host callback. It does not create resources or submit GPU work.

~~~cpp
#include <engine/device/particles.hpp>
namespace particles = engine::device::particles;

particles::Layout configureSpray(particles::Frame& frame) {
    particles::configure(frame, 1024, 800, 0, particles::wind | particles::floorContact);
    particles::setSource(frame, {.centreRadius = {0, 1, 0, .003f}});
    return particles::layout(1024, true);
}
~~~

Use a fixed 60 Hz simulation. Before the first tick set `frame.control` to `{1.f / 60.f, 1, 0, 42}` and `frame.view` to the normalized forward vector plus its dot product with the camera position. For each tick set `control[0]` to the tick divided by 60, beginning at 1. Call `particles::schedule(1024, true, true, submit)`. The callback receives a `Dispatch` with kernel, X group count and radix digit. Supply the digit as `frame.stage[0]`. Record one dispatch with that many groups and Y and Z equal to one.

The particles should rise from the same point with different initial velocities, fall and bounce. Change `control[2]` from +1 to −1 to reverse the X wind. Set `control[1]` to zero and keep ticking to drain. Restart at tick 1 to discard previous slot state. Nothing is saved to disk. Recreate lost buffers before replaying inputs. If a capability is unavailable, the host must expose the limitation or select an explicit fallback.

| Task | Schedule |
| --- | --- |
| Simple dense simulation | `schedule(count, true, false, submit)` updates slots and keys. Draw one instance per slot and reject negative ages. |
| Sorted simulation | `schedule(count, true, true, submit)` also orders keys, compacts live indices and prepares draw arguments. |
| Reorder for another camera or while paused | Update the view and call `schedule(count, false, true, submit)`. Finish drawing the first view before reusing its keys and arguments. |
| Paused dense view | Skip compute and draw the previous slots. |

### Inputs

The uniform block occupies 320 bytes before API alignment. All vectors are consecutive float4 values. World space is Y-up, in metres and seconds. Use finite inputs and nonnegative near depth.

| Field | Contents |
| --- | --- |
| `grid`, `origin` | Optional [flow grid](pyro.md) with XYZ cell counts and cubic spacing, lower XYZ corner and time step of 1/60 s. Each axis needs at least two cells when coupled. |
| `control` | Simulation time, emission multiplier, X wind in m/s, integer seed in [0, 2²⁴). Time ≤0.01667 s resets the pool. |
| `source[0..5]` | For point emission use `setSource`. The first four vectors hold XYZ centre and radius, XYZ half-spread and life, XYZ launch velocity and drag per second, then XYZ velocity variation and heat in [0, 1]. |
| `options`, `reserved[0..5]` | Spare space for the gas solver and host camera. The particle kernels ignore these vectors. |
| `view` | Unit forward vector and dot product with the eye position. A point in front has positive projected depth. |
| `setup` | Capacity, active slot limit, number of flake slots and flags. `configure` rejects invalid counts or unknown flags. |
| `physics` | Gravity Y in m/s², floor height, wind Z in m/s and flow gain from 0 to 1. |
| `stage` | Radix digit, exclusive near distance, inclusive far distance or zero for unlimited range, unused element. |

The low four flag bits enable **flow** (1), **wood** (2), **floor contact** (4) and **wind** (8). Point emission uses its own source parameters. The wood preset instead reads the three capped cylinders from the flow grid's first ten uniform vectors. It places particles above their surfaces and gives the first flake slots a slower cooling rate, higher drag, lower effective gravity and tumbling motion. Set `setup` to `{256,42,11,15}` for the brazier trial. Calling `setSource` restores point emission and disables wood.

Each idle active slot attempts to emit with probability `clamp(7.5 × dt × emission, 0, 1)` per tick. The slot number, seed and tick determine its random choices. Lowering the active slot limit immediately clears excess slots. Use emission zero for a gradual stop. Changing this limit never resizes the allocation or reduces the dispatched slot count.

Flow mode samples velocity and heat from the projected grid. Submit after projection and before reusing the grid. A particle outside the grid follows ambient wind. The wood preset applies two collision checks per tick and a simple rebound and friction response. Fast particles can cross thin geometry. The cylinder proxies omit split edges, the grate and the bowl. Contacts leave no persistent surface marks.

### Buffers and ordering

| WebGPU group 0 | D3D12 space 0 | Buffer |
| --- | --- | --- |
| 0 | b0 | Frame constants |
| 1, 2 | t1, t2 | Read-only float4 velocity and scalar grids. Bind valid small placeholders when flow is disabled. |
| 3 | u3 | Particle pool, 64 bytes per slot |
| 4 | u4 | Writable uint2 pairs, 8 bytes each |
| 6 | u6 | Optional four uint draw arguments, also usable for indirect drawing |

Each particle has four vectors. `positionAge` stores XYZ centre and age, with negative age for an inactive slot. `velocityLife` stores XYZ velocity and lifetime. `priorSize` stores the previous position and radius. `style` stores heat, rotation in radians, type (0 spark or 1 flake) and a stable variation in [0, 1). The pool remains in slot order.

For N slots, let B = ceil(N / 128). Dense mode needs N key pairs. Sorting needs 2N + 16B pairs. At the maximum 65,536 slots the pool is 4 MiB, the sorted key buffer is 1,114,112 bytes, and the argument buffer is 16 bytes. With zero capacity, skip allocation and draw if possible. To emit zero indirect instances, bind valid placeholder storage as required by the API and run the indirect kernel.

1. `particleStep` integrates slots and writes depth keys, or `particleKeys` computes keys alone. Both use 128 threads per group. Reject inactive slots and centres outside the depth interval. No horizontal or vertical frustum test is performed.
2. Run eight stable four-bit radix passes, least significant digit first. For each digit dispatch `particleHistogram` with B groups, `particlePrefix` with one, then `particleScatter` with B. Each group uses one invocation. A block owns up to 128 consecutive keys. The prefix kernel scans bucket counts in digit and block order. The scatter kernel preserves original order inside the block. Equal positive depths keep increasing slot IDs.
3. `particleIndirect` uses one invocation to locate the first invalid key. The first draw-count pairs at binding 4 now hold far-to-near keys and slot IDs. Read the slot from the second component. The indirect arguments request six vertices per live instance and zero first vertex and first instance.

Keep constants immutable until the GPU has consumed them. Allocate distinct snapshots for each digit. Synchronize dependent writes between dispatches. On D3D12 use UAV barriers between dependent unordered accesses and transition buffers for shader reads and indirect use. On WebGPU use separate dispatch scopes and request both storage and indirect usage on the argument buffer. Declare storage usage on the keys and pool. The prefix is serial and the sorted path costs 26 dispatches including the step. Compare it against the dense path on hardware. No speedup is assumed.

## Verify the kernels

In an x64 Visual Studio developer PowerShell with Slang 2026.24 on PATH, run the following from the repository root. The [test](../examples/last-coal/review/particles-tests.cpp) runs the CPU translation and depends on generated type names. Keep the header local.

~~~powershell
New-Item -ItemType Directory -Force out/coal-solver | Out-Null
$source = 'engine/device/shaders/particles.slang'
$entries = @()
foreach ($pass in 'particleStep','particleKeys','particleHistogram','particlePrefix','particleScatter','particleIndirect') {
    $entries += @('-entry', $pass, '-stage', 'compute')
    slangc $source -entry $pass -stage compute -I . -matrix-layout-column-major -O2 -target dxil -profile sm_6_5 -o "out/coal-solver/$pass.dxil"
    if ($LASTEXITCODE) { throw 'DXIL build failed' }
    slangc $source -entry $pass -stage compute -I . -matrix-layout-column-major -O2 -target wgsl -DWEB=1 -o "out/coal-solver/$pass.wgsl"
    if ($LASTEXITCODE) { throw 'WGSL build failed' }
}
slangc $source @entries -I . -matrix-layout-column-major -O2 -target cpp -o out/coal-solver/particles-cpu.hpp
if ($LASTEXITCODE) { throw 'CPU translation failed' }
cl.exe /nologo /O2 /std:c++20 /EHsc /Iout/coal-solver examples/last-coal/review/particles-tests.cpp /Fo:out/coal-solver/particles-tests.obj /Fe:out/coal-solver/particles-tests.exe
if ($LASTEXITCODE) { throw 'Test build failed' }
& out/coal-solver/particles-tests.exe
~~~

On 18 December 2026 all six entries compiled to DXIL and WGSL. The generated CPU kernels matched a stable C++ reference at 0, 1, 127, 128, 129, 1,024 and 65,536 slots, including ties and reversed cameras. The tests also exercised invalid inputs, ground and log contact, reversed wind, flow drag, restart and cutoff. With a synthetic 0.8 m/s upward field and 0.5 heat inside a 2³ grid, the trial averaged 27.01 live sparks and 10.53 live flakes over ticks 61–240 across two runs. Those are slot counts, independent of visibility.

Test the sorted path on each backend before depending on its timing, draw counts or visual result. Include interrupted emission, paused camera changes, transparent layers crossing smoke, overflow, depth contacts and matched disabled recovery. Compare native and browser motion against the [qualification guide](qualification.md).
