# GPU particles

**Experimental.** The [host interface](../engine/device/particles.hpp) describes buffers and dispatches. The [Slang kernels](../engine/device/shaders/particles.slang) manage a bounded pool, simulation and optional depth sorting. Supply your own geometry, material and draw pass. The pool starts idle.

For a shorter setup, use the [D3D12 and WebGPU batch helpers](particle-batch.md). The [interactive lab](../examples/particle-lab/README.md) shows a WebGPU draw and an explicit CPU fallback.

## Try a point source

Compile the six entries listed below from `particles.slang`. Create a frame and allocate the three buffers using the returned byte counts. Bind a small valid velocity buffer at binding 1 even when flow is disabled.

~~~cpp
#include <engine/device/particles.hpp>
namespace particles = engine::device::particles;

particles::Layout configureSpray(particles::Frame& frame) {
    particles::configure(frame, 1024, 800, particles::wind | particles::floorContact);
    frame.control = {1.f / 60.f, 7.5f, 0, 42};
    particles::setSource(frame, {
        .centreRadius = {0, 1, 0, .003f},
        .spreadLifetime = {0, 0, 0, 1},
        .launchDrag = {0, 2, 0, .2f},
        .velocityVariation = {.1f, .2f, .1f, 0},
        .style = {.25f, .5f, 1, .8f}
    });
    particles::setMotion(frame, {
        .acceleration = {0, -9.81f, 0},
        .windVelocity = {1, 0, 0},
        .restitution = .4f
    });
    return particles::layout(1024, true);
}
~~~

Set `frame.view` to the normalized forward vector plus its dot product with the camera position. For each tick set `frame.control[0]` to the tick divided by 60, beginning at 1. Call `particles::schedule(1024, true, true, submit)`. The callback receives a `Dispatch` with kernel, X group count and radix digit. Supply the digit as `frame.stage[0]`. Record one dispatch with that many groups and Y and Z equal to one. The host submits the work.

In your vertex shader read `pool[order[instance].y]` for sorted draws or `pool[instance]` for dense draws. Use `positionAge.xyz` for the centre and `priorSize.w` for the radius. The shader can interpret `style` as RGBA, atlas coordinates or any four values. In this example particles rise, drift and bounce. To reverse the wind, call `setMotion` with the same acceleration and restitution and a wind velocity of `{-1, 0, 0}`.

Set `control[1]` to zero and keep ticking to drain. Restart at tick 1 to discard previous slot state. Recreate lost buffers before replaying inputs. If a capability is unavailable, report it or use the [CPU simulation](fx-runtime.md).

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
| `grid`, `origin` | Optional velocity field with XYZ cell counts and cubic spacing, lower XYZ corner and positive time step. Each axis needs at least two cells. |
| `control` | Simulation time, rate per idle active slot per second, X wind, integer seed in [0, 2²⁴). Time at or below one step resets the pool. |
| `source[0..5]` | `setSource` packs centre and radius, XYZ half-spread and life, launch velocity and drag per second, XYZ velocity variation, then user style. Last vector free. |
| `options`, `physics` | `setMotion` packs X and Z acceleration, Y wind and floor restitution in options. Physics contains Y acceleration, floor height, Z wind and flow gain. |
| `reserved[0..5]` | Available to the host. |
| `view` | Unit forward vector and dot product with the eye position. A point in front has positive projected depth. |
| `setup` | Capacity, active slot limit, reserved, flags. Use `configure` to validate counts and flags. |
| `stage` | Radix digit, exclusive near distance, inclusive far distance or zero for unlimited range, vertices per instance or zero for a six-vertex quad. |

Enable flow (1), floor contact (4) and wind (8) independently. Flow samples XYZ velocity after projection. Bind one float4 per cell in X-fastest order. Outside the grid particles follow ambient wind. The point integrator applies linear drag relative to that velocity. Drag zero ignores both wind and flow.

Each idle active slot attempts to emit with probability `clamp(dt × rate, 0, 1)` per tick. The slot number, seed and tick determine random choices. Lowering the active slot limit clears excess slots immediately. This never resizes the allocation or reduces the dispatched slot count.

## Supply your own simulation

Define `PARTICLE_CUSTOM` before including `"engine/device/shaders/particles.slang"` in your Slang file. Implement three functions in that file and compile the six entries from there.

- `float spawnProbability(float dt)` returns a probability in [0, 1] for each idle slot.
- `Particle emitParticle(uint slot, uint seed)` initializes position, age zero, velocity, lifetime, prior position, size and style. You can sample your own mesh or volume here.
- `Particle integrate(Particle s, float dt)` advances position, velocity and age. Preserve the previous position for motion. The pool retires a slot when age reaches lifetime.

To add another field channel, define `PARTICLE_CUSTOM_FLOW` too and supply `float4 flowNode(uint i)`. The shared `flowAt` interpolates cell values. Choose your own available bindings.

[The Last Coal](../examples/last-coal/motes.slang) demonstrates both hooks. The example alone defines its launch strips, wood contact, flakes, sparks and cooling. It reads a scalar grid at binding 2. Its simplified cylinders omit split edges, grate and bowl, so fast particles can cross thin geometry. Use `--dense` or `?dense` for an unsorted comparison.

**Migration from the earlier experiment.** Recompile host and kernels together. Remove the flake argument from `configure`, omit the wood flag and replace `variationHeat` with `velocityVariation` and your own `style`. Multiply the former emission multiplier by 7.5 to get the point rate. Set acceleration, wind, bounce and launch explicitly.

### Buffers and ordering

| WebGPU group 0 | D3D12 space 0 | Buffer |
| --- | --- | --- |
| 0 | b0 | Frame constants |
| 1 | t1 | Read-only float4 velocity grid for the point path |
| 3 | u3 | Particle pool, 64 bytes per slot |
| 4 | u4 | Writable uint2 pairs, 8 bytes each |
| 6 | u6 | Optional four uint draw arguments, also usable for indirect drawing |

Each particle has four vectors. `positionAge` stores XYZ centre and age, with negative age for an inactive slot. `velocityLife` stores XYZ velocity and lifetime. `priorSize` stores the previous position and radius. `style` stores user data. The pool remains in slot order.

For N slots, let B = ceil(N / 128). Dense mode needs N key pairs. Sorting needs 2N + 16B pairs. At the maximum 65,536 slots the pool is 4 MiB, the sorted key buffer is 1,114,112 bytes, and the argument buffer is 16 bytes. With zero capacity, skip allocation and draw if possible. To emit zero indirect instances, bind valid placeholder storage as required by the API and run the indirect kernel.

1. `particleStep` integrates slots and writes depth keys, or `particleKeys` computes keys alone. Both use 128 threads per group. Reject inactive slots and centres outside the depth interval. No horizontal or vertical frustum test is performed.
2. Run eight stable four-bit radix passes, least significant digit first. For each digit dispatch `particleHistogram` with B groups, `particlePrefix` with one, then `particleScatter` with B. Each group uses one invocation. A block owns up to 128 consecutive keys. The prefix kernel scans bucket counts in digit and block order. The scatter kernel preserves original order inside the block. Equal positive depths keep increasing slot IDs.
3. `particleIndirect` uses one invocation to locate the first invalid key. The first draw-count pairs at binding 4 now hold far-to-near keys and slot IDs. Read the slot from the second component. The indirect arguments request the configured vertex count per live instance and zero first vertex and first instance.

Keep constants immutable until the GPU has consumed them. Allocate distinct snapshots for each digit. Synchronize dependent writes between dispatches. On D3D12 use UAV barriers between dependent unordered accesses and transition buffers for shader reads and indirect use. On WebGPU use separate dispatch scopes and request both storage and indirect usage on the argument buffer. Declare storage usage on the keys and pool. The prefix is serial and the sorted path costs 26 dispatches including the step. Compare it against the dense path on hardware. No speedup is assumed.

## Verify the kernels

In an x64 Visual Studio developer PowerShell with Slang 2026.24 on PATH, run the following from the repository root. The [test](../examples/last-coal/review/particles-tests.cpp) runs the CPU translation and depends on generated type names. Keep the header local.

~~~powershell
foreach ($kind in 'pool','motes') {
    $out = "out/particle-check/$kind"
    New-Item -ItemType Directory -Force $out | Out-Null
    $source = 'engine/device/shaders/particles.slang'
    $defines = @()
    if ($kind -eq 'motes') {
        $source = 'examples/last-coal/motes.slang'
        $defines = @('/DTEST_MOTES=1')
    }
    $entries = @()
    foreach ($pass in 'particleStep','particleKeys','particleHistogram','particlePrefix','particleScatter','particleIndirect') {
        $entries += @('-entry', $pass, '-stage', 'compute')
        slangc $source -entry $pass -stage compute -I . -matrix-layout-column-major -O2 -target dxil -profile sm_6_5 -o "$out/$pass.dxil"
        if ($LASTEXITCODE) { throw 'DXIL build failed' }
        slangc $source -entry $pass -stage compute -I . -matrix-layout-column-major -O2 -target wgsl -DWEB=1 -o "$out/$pass.wgsl"
        if ($LASTEXITCODE) { throw 'WGSL build failed' }
    }
    slangc $source @entries -I . -matrix-layout-column-major -O2 -target cpp -o "$out/particles-cpu.hpp"
    if ($LASTEXITCODE) { throw 'CPU translation failed' }
    cl.exe /nologo /O2 /std:c++20 /EHsc @defines "/I$out" examples/last-coal/review/particles-tests.cpp "/Fo:$out/particles-tests.obj" "/Fe:$out/particles-tests.exe"
    if ($LASTEXITCODE) { throw 'Test build failed' }
    & "$out/particles-tests.exe"
    if ($LASTEXITCODE) { throw 'Particle tests failed' }
}
~~~

On 18 December 2026 both variants compiled to DXIL and WGSL. The generated CPU kernels matched a stable C++ reference at 0, 1, 127, 128, 129, 1,024 and 65,536 slots, including ties and reversed cameras. The point tests check an idle pool, arbitrary acceleration, custom vertex counts, unchanged style data and drain. Both variants test floor contact, reversed wind and flow drag. The example also checks wood contact, restart and cutoff. Its synthetic 2³ grid with 0.8 m/s upward velocity and 0.5 heat averaged 27.01 live sparks and 10.53 live flakes over ticks 61–240 across two runs.

Test the sorted path on each backend before depending on its timing, draw counts or visual result. Include interrupted emission, paused camera changes, transparent layers crossing smoke, overflow, depth contacts and matched disabled recovery. Compare native and browser motion against the [qualification guide](qualification.md).
