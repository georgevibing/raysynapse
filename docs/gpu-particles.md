# GPU particles

Run up to 65,536 particles in compute shaders and draw them with your own geometry, material and pass. This is the low-level layer. For a batch on WebGPU or Direct3D 12 that sorts and draws for you, use [Managed particles](particle-batch.md). For particles on the CPU, use [Emitters](fx-runtime.md) and [Contacts and events](fx-events.md).

## Use it

The [interactive lab](../examples/particle-lab/README.md) shows a WebGPU draw and an explicit CPU fallback.

### Try a point source

Compile the six entries `particleStep`, `particleKeys`, `particleHistogram`, `particlePrefix`, `particleScatter` and `particleIndirect` from the [Slang kernels](../raysynapse/device/shaders/particles.slang). With the [host interface](../raysynapse/device/particles.hpp), create a frame and allocate the three buffers using the returned byte counts. Bind a small valid velocity buffer at binding 1 even when flow is disabled.

```cpp
#include <raysynapse/device/particles.hpp>
namespace particles = raysynapse::device::particles;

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
```

For each tick:

1. Set `frame.view` to the normalized forward vector plus its dot product with the camera position.
2. Set `frame.control[0]` to the tick divided by 60, beginning at 1.
3. Call `particles::schedule(1024, true, true, submit)`. For each `Dispatch` it passes, set `frame.stage[0]` to its radix digit and record one dispatch of its kernel with that many X groups and Y and Z equal to one. You submit the work.

In your vertex shader read `pool[order[instance].y]` for sorted draws or `pool[instance]` for dense draws. Use `positionAge.xyz` for the centre and `priorSize.w` for the radius. `style` is yours: RGBA, atlas coordinates or any four values. Expect particles to rise, drift and bounce.

| Task | Schedule |
| --- | --- |
| Simple dense simulation | `schedule(count, true, false, submit)` updates slots and keys. Draw one instance per slot and reject negative ages. |
| Sorted simulation | `schedule(count, true, true, submit)` also orders keys, compacts live indices and prepares draw arguments. |
| Reorder for another camera or while paused | Update the view and call `schedule(count, false, true, submit)`. Finish drawing the first view before reusing its keys and arguments. |
| Paused dense view | Skip compute and draw the previous slots. |

### Inputs

The uniform block is 320 bytes of consecutive float4 values before API alignment. World space is Y-up, in metres and seconds. Use finite inputs and nonnegative near depth.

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

- **Flags.** Enable flow (1), floor contact (4) and wind (8) independently.
- **Flow.** Bind one float4 of XYZ velocity per cell in X-fastest order. Outside the grid particles follow the wind. Drag zero ignores both wind and flow.
- **Emission.** Each idle active slot emits with probability `clamp(dt × rate, 0, 1)` per tick. Lowering the active slot limit clears excess slots at once but never resizes the allocation.

### Add mesh contact and child emission

Compile [particleInteract](../raysynapse/device/shaders/particle-interactions.slang) as a separate compute entry. Dispatch it in place of `particleStep` only while interactions are active. The sorting and draw schedule stays the same. Pack the triangles and child rules with [InteractionPlan::make](../raysynapse/device/particle-interactions.hpp).

| WebGPU group 0 | D3D12 space 0 | Additional input |
| --- | --- | --- |
| 2 | t2 | Read-only plan. Reserve `InteractionPlan::recordLimit(maxTriangles)` float4 records. Default 6,864 bytes. Maximum 2,097,840 bytes. |
| 5 | u5 | One writable uint4 per slot, containing generation, contact count, death count and dropped births |

Set `frame.reserved[0]` to the plan's shape, in order of root count, family width, child generation count and triangle count. Set `reserved[1]` to friction, floor enabled as 0 or 1, node count from `plan.nodes` and [motion mode](#pose-pairs). Leave motion mode at zero for the static layout. Clear the ordinary floor flag for this entry: the sweep resolves floor and mesh together, using `physics.y` for floor height and `options.w` for restitution. Clear counters when loading initial slots or start at tick one. Do not upload unvalidated rule offsets to a raw buffer.

Meshes of up to 128 triangles are scanned directly. Above that the host appends a bounding volume hierarchy to the plan.

### Pose pairs

Call `InteractionPlan::make` once and `plan.updatePoses(before, after)` per moving tick. Keep triangle and vertex order fixed. Reserve `InteractionPlan::recordLimit(maxTriangles, true)` records at binding 2.

Binding 5 then holds the counter array followed by one float4 per slot, bit-cast to uint4. Read it only after a simulation tick. Set `reserved[1].w` as follows.

| Mode | Receiver | Record after a step |
| --- | --- | --- |
| 0 | Static | Only counters are allocated |
| 1 | Hold the installed end pose | First impact fraction and zero surface velocity |
| 2 | Interpolate from start to end | First impact fraction and XYZ surface velocity in m/s |

A negative fraction means no impact (−1) or an unresolved sweep (−2). Ignore the velocity in either case. For multi-step submissions, use 2 on the first step and 1 thereafter. Use a new pair for each animated tick. See the [complete host calls](particle-batch.md#move-a-receiver).

### Lifetime curves

The [Slang sampler](../raysynapse/device/shaders/particle-curve.slang) takes a `ParticleCurve`, a normalized age and a base radius. It returns a radius and linear RGBA. Call it in a draw or a custom compute shader. The built-in simulation keeps the original radius for contact. The helper adds no global bindings or dispatches.

Pack each curve with the [C++ or JavaScript packer](particle-batch.md#change-size-and-colour-over-life). In a larger uniform block use a 16-byte aligned member. Keep contents valid until the last draw using them completes.

### Supply your own simulation

Define `PARTICLE_CUSTOM` before including `"raysynapse/device/shaders/particles.slang"` in your Slang file. Implement three functions in that file and compile the six entries from there.

- `float spawnProbability(float dt)` returns a probability in [0, 1] for each idle slot.
- `Particle emitParticle(uint slot, uint seed)` initializes position, age zero, velocity, lifetime, prior position, size and style. You can sample your own mesh or volume here.
- `Particle integrate(Particle s, float dt)` advances position, velocity and age. Preserve the previous position for motion. The pool retires a slot when age reaches lifetime.

To add another field channel, define `PARTICLE_CUSTOM_FLOW` too and supply `float4 flowNode(uint i)`. The shared `flowAt` interpolates cell values. Choose your own available bindings. Custom simulation hooks keep the original six entry points and bindings.

[The Last Coal](../examples/last-coal/motes.slang) demonstrates both hooks. Use `--dense` or `?dense` for an unsorted comparison.

### Buffers and ordering

| WebGPU group 0 | D3D12 space 0 | Buffer |
| --- | --- | --- |
| 0 | b0 | Frame constants |
| 1 | t1 | Read-only float4 velocity grid for the point path |
| 3 | u3 | Particle pool, 64 bytes per slot |
| 4 | u4 | Writable uint2 pairs, 8 bytes each |
| 6 | u6 | Optional four uint draw arguments, also usable for indirect drawing |

A particle is four vectors: `positionAge` (centre and age, negative when inactive), `velocityLife`, `priorSize` (previous centre and radius) and `style`. The pool stays in slot order. After a sorted schedule the first draw-count pairs at binding 4 hold far-to-near keys and slot IDs. Equal positive depths keep increasing slot IDs. The indirect arguments draw the configured vertex count per live instance.

- **Synchronize.** Keep constants immutable until the GPU has consumed them, with a distinct snapshot for each digit. On D3D12 put UAV barriers between dependent dispatches and transition buffers for shader reads and indirect use. On WebGPU use separate dispatch scopes, request storage and indirect usage on the argument buffer and storage usage on the keys and pool.
- **Zero capacity.** Skip allocation and draw if possible. To emit zero indirect instances, bind valid placeholder storage and run the indirect kernel.

## Cost

- **Pool.** 64 bytes per slot: 4 MiB at 65,536 slots.
- **Keys.** For N slots, dense mode needs N key pairs of 8 bytes and sorting needs 2N + 16 × ceil(N / 128): 1,114,112 bytes at 65,536 slots. The argument buffer is 16 bytes.
- **Dispatches.** A sorted tick costs 26 dispatches including the step, with a serial prefix scan. Compare it with the dense path on your hardware. No speedup is assumed.
- **Contact.** The plan takes 6,864 bytes by default and at most 2,097,840 bytes. With pose pairs it takes 13,008 bytes for 128 triangles and 3,670,704 bytes for 32,768. Each pose update uploads up to 3,669,984 bytes. Profile pose generation, refit, upload and traversal together.
- **Curves.** 528 bytes each, 768 as a standalone D3D12 constant buffer. A vertex shader searches up to 16 keys per vertex. Compare a texture ramp for many vertices or curves.

## Limits

- **Experimental.** Test the sorted path on each backend before you depend on its timing, draw counts or look.
- **65,536 slots** per pool.
- **Depth range only.** Sorting rejects inactive slots and centres outside the near and far distances. No horizontal or vertical frustum test is performed.
- **Contact.** Up to 32,768 triangles and three contacts per tick. A full branch of a family drops the new birth even if another branch is empty. Grazing, nearly collapsed and initially overlapping poses are experimental. No mesh receives forces. Large deformations can make the tree bounds overlap.
- **No compute on the device.** Report it or use the [CPU simulation](fx-runtime.md).

## When it fails

- **A setup call throws `std::invalid_argument`.** `configure`, `layout`, `setSource` and `setMotion` name the input, for example `Particle capacity exceeds 65536` or `Particle restitution and flow gain must be in [0,1]`. Fix that value and call again.
- **The interaction plan is rejected.** `InteractionPlan` throws for the mesh or rule at fault, for example `Degenerate particle triangle`, `At most 32768 receiver triangles` or `Particle family exceeds 64 slots or batch capacity`. Fix it and pack again.
- **A contact reports −2.** The sweep did not resolve. The particle stops for the rest of the tick and spawns no child. Shorten the step or use a simpler shape.
- **Buffers are lost.** Recreate them before replaying inputs. Restart at tick 1 to discard previous slot state.
- **Turn it off.** Set `control[1]` to zero and keep ticking to drain. Dispatch `particleStep` again in place of `particleInteract` to drop contact. A default `Frame` describes an idle pool.

[How it works](engineering/how-it-works.md#gpu-particles)
