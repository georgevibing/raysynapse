# GPU particles

**Experimental.** The [host interface](../engine/device/particles.hpp) describes buffers and dispatches. The [Slang kernels](../engine/device/shaders/particles.slang) manage a bounded pool, simulation and optional depth sorting. Supply your own geometry, material and draw pass. The pool starts idle.

For a managed WebGPU or D3D12 batch, start with [Draw GPU particles](particle-batch.md). Both adapters can opt into [triangle contacts and child emission](particle-batch.md#mesh-contact-and-child-particles) and [moving surfaces](particle-batch.md#move-a-receiver).

Use [lifetime curves](particle-batch.md#change-size-and-colour-over-life) to vary size and colour in your own shader. The [interactive lab](../examples/particle-lab/README.md) shows a WebGPU draw and an explicit CPU fallback.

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

## Add mesh contact and child emission

Compile [particleInteract](../engine/device/shaders/particle-interactions.slang) as a separate compute entry. Dispatch it in place of `particleStep` only while interactions are active. The sorting and draw schedule stays the same. Custom simulation hooks keep the original six entry points and bindings.

Pack inputs with [InteractionPlan::make](../engine/device/particle-interactions.hpp). Each generation uses five float4 records. The first carries the trigger, count, seed and next generation's first band. The next three hold launch velocity and radius, velocity variation and lifetime, then draw style. The fifth holds the current half-open band range and minimum incoming speed. The final leaf band has no outgoing rule. Triangle vertices start at record 45.

| WebGPU group 0 | D3D12 space 0 | Additional input |
| --- | --- | --- |
| 2 | t2 | Read-only plan. Reserve `InteractionPlan::recordLimit(maxTriangles)` float4 records. Default 6,864 bytes. Maximum 2,097,840 bytes. |
| 5 | u5 | One writable uint4 per slot, containing generation, contact count, death count and dropped births |

Set `frame.reserved[0]` to the plan's shape, in order of root count, family width, child generation count and triangle count. Set `reserved[1]` to friction, floor enabled as 0 or 1, node count from `plan.nodes` and [motion mode](#pose-pairs). Leave motion mode at zero for the static layout. Clear the ordinary floor flag for this entry. The sweep resolves floor and mesh together, using `physics.y` for floor height and `options.w` for restitution. Clear counters when loading initial slots. Starting at tick one also resets counters. Do not upload unvalidated rule offsets to a raw buffer.

One invocation owns every slot in a family. Slot `band × roots + root` can only be written by that root. Visiting leaves first lets a child that expires this tick release its slot before another birth. Newly emitted children enter the same frame's sort at age zero. There is no global append race. A full branch drops the new birth even if another branch is empty.

For 129–32,768 triangles the host appends a preorder bounding volume hierarchy to the plan. Each node uses two float4 records. XYZ bound all descendant vertices. Low W points to the first node beyond this subtree. High W stores zero for an interior node or `8 × first + count` for a leaf of up to four triangles. Test the box swept by the centre expanded by the radius. A disjoint box skips its subtree. Equal contact times prefer the floor and then the original triangle ID stored in the first vertex's W component. The direct path through 128 triangles needs no tree. Both paths allow up to three contacts per tick. Profile large meshes, long chains and wide bursts separately.

### Pose pairs

Use `InteractionPlan::make` once and `plan.updatePoses(before, after)` per moving tick. Keep triangle and vertex order fixed. The CPU writes the end pose in the existing triangle slots and appends the start pose after the tree in the same sorted order. Each pose has three float4 records per triangle. For trees, refit leaf bounds over both poses, then merge internal bounds in reverse order. A fixed tree avoids repeated sorting but large deformations can make the bounds overlap.

Reserve `InteractionPlan::recordLimit(maxTriangles, true)` records at binding 2. That costs 13,008 bytes for a budget of 128 triangles and 3,670,704 bytes for 32,768. Each pose update transfers both endpoints and the refitted boxes, up to 3,669,984 bytes. The managed batch retains a CPU copy. D3D12 also reuses up to three fenced upload buffers. Profile pose generation, refit, upload and GPU traversal together.

For motion use two arrays in the same buffer at binding 5. The first is the existing counter array. The second stores one float4 per slot, bit-cast to uint4. Read it only after a simulation tick. Set `reserved[1].w` as follows.

| Mode | Receiver | Record after a step |
| --- | --- | --- |
| 0 | Static | Only counters are allocated |
| 1 | Hold the installed end pose | First impact fraction and zero surface velocity |
| 2 | Interpolate from start to end | First impact fraction and XYZ surface velocity in m/s |

A negative fraction means no impact (−1) or an unresolved sweep (−2). Ignore the velocity in either case. For multi-step submissions, use 2 on the first step and 1 thereafter. Use a new pair for each animated tick. See the [complete host calls](particle-batch.md#move-a-receiver).

### Design checks · 18 December 2026

Translation uses the static sphere test in the receiver's frame. For unequal vertex motion the kernel finds the closest point on the moving triangle. Divide the gap between the sphere and the triangle by the largest closing speed of any vertex relative to the particle, projected onto the separating normal. Every point on the triangle has a weighted average of those velocities. This bounds how far the solver can advance while that separating plane remains clear, following [Tang, Kim and Manocha, §V](https://gamma-web.iacs.umd.edu/papers/documents/articles/2010/tang10.pdf#page=4). The same weights at impact give the local velocity for friction and restitution. The [C-IPC additive method](https://ipc-sim.github.io/C-IPC/file/paper.pdf#page=11) instead uses a displacement norm bound and thickness. It provides a useful comparison when motion is mostly tangential.

[Bullet](https://github.com/bulletphysics/bullet3/blob/master/src/BulletCollision/NarrowPhaseCollision/btContinuousConvexCollision.cpp#L131-L195) bounds projected velocity for rotating rigid bodies and checks for stalled progress. [Box2D 3.1.1](https://github.com/erincatto/box2d/blob/v3.1.1/src/distance.c#L1061-L1155) limits separating-axis iterations and distinguishes initial overlap. Here each deforming triangle gets at most 48 advances per sweep. A missing normal, exhaustion or loss of progress outside the contact tolerance stops this particle for the remaining tick and reports −2. The shader never generates a child for that unresolved event. The contact tolerance in metres is the greater of 5 × 10⁻⁸ and 0.000005 times the radius. At floating-point stagnation it rises to the greater of 2 × 10⁻⁷ and 0.001 times the radius. Treat grazing, nearly collapsed and initially overlapping poses as experimental. No mesh receives forces.

The tree uses [subtree skip connections](https://arxiv.org/pdf/2402.00665#page=2) and the overlap traversal used in [Bullet](https://github.com/bulletphysics/bullet3/blob/master/src/BulletCollision/BroadphaseCollision/btQuantizedBvh.cpp). The CPU median split bounds the depth, with strict leaf sizes as in [three-mesh-bvh](https://github.com/gkjohnson/three-mesh-bvh/blob/master/src/core/build/buildTree.js). Absolute jumps keep the shader free of traversal stacks. [Multi-BVH traversal](https://afra.dev/publications/Afra2013Stackless.pdf) supports alternative child orders with skip codes. A near-first order may reduce work for elongated sweeps. This implementation keeps input-order ties and checks every overlapping leaf.

The face, bounded edge and vertex tests follow [Fauerby's swept sphere](https://www.peroxide.dk/papers/collision/collision.pdf) and [Eberly's moving sphere and triangle](https://www.geometrictools.com/Documentation/IntersectionMovingSphereTriangle.pdf). The incoming quadratic root uses `c / (sqrt(b² − ac) − b)` for the polynomial `at² + 2bt + c` with negative b. This avoids subtracting two close values at the beginning of a sweep. Compare the finite edge checks in [Babylon.js](https://github.com/BabylonJS/Babylon.js/blob/master/packages/dev/core/src/Collisions/collider.ts) and the [Jolt sphere cast](https://github.com/jrouwe/JoltPhysics/blob/master/Jolt/Physics/Collision/CastSphereVsTriangles.cpp). Jolt can use adjacency to suppress internal edges. This bounded triangle list has no adjacency. Inspect sliding across seams and near-tangent paths. Float rounding can still choose the wrong feature.

[Reeves's particle hierarchies](https://graphics.cs.cmu.edu/courses/15-869-F07/Papers/Reeves-1983-PSA.pdf#page=7) motivate a parent tree. [Unity GPU Events](https://docs.unity3d.com/Packages/com.unity.visualeffectgraph@17.0/manual/Events.html#gpu-events) connect triggers to a child's initialization. [Godot's particle shader](https://github.com/godotengine/godot/blob/master/servers/rendering/renderer_rd/shaders/particles.glsl) claims a destination atomically. Fixed bands here give reproducible ownership under pressure. A dynamic alternative is [Blelloch's segmented allocation](https://www.cs.cmu.edu/~guyb/papers/Ble93.pdf#page=20) using a prefix scan of birth requests. Compare that approach when unused family slots and drops dominate. Preserve the same seeded replay and live-child protection controls.

## Lifetime curves

The [Slang sampler](../engine/device/shaders/particle-curve.slang) takes a `ParticleCurve`, a normalized age and a base radius. It returns a radius and linear RGBA. You can call it in a draw or a custom compute shader. The built-in simulation keeps the original radius for contact. The helper adds no global bindings or dispatches.

Pack each curve as 33 aligned float4 values, 528 bytes. Header X holds the key count as a float, followed by up to 16 pairs of float4 values. The first vector holds time and scale in XY. The second holds straight RGBA. Zero unused fields with the [C++ or JavaScript packer](particle-batch.md#change-size-and-colour-over-life). A standalone D3D12 constant buffer occupies 768 bytes after rounding to 256-byte alignment. In a larger uniform block use a 16-byte aligned member. Keep contents valid until the last draw using them completes.

The shader visits at most 16 keys in order. With a vertex shader the search repeats for every vertex. Compare a texture ramp when operating on many vertices or many curves. [Godot](https://github.com/godotengine/godot/blob/master/scene/resources/particle_process_material.cpp#L639-L647) samples colour and alpha textures over lifetime. [Babylon.js](https://github.com/BabylonJS/Babylon.js/blob/master/packages/dev/core/src/Particles/gpuParticleSystem.pure.ts#L753-L799) updates gradient textures in place for compatible edits. Direct keys avoid resampling narrow transitions into a fixed texture grid. Profile both options on your workload.

[Reeves](https://cgvr.cs.uni-bremen.de/teaching/vr_literatur/Reeves%20-%20Particle%20Systems.pdf#page=5) varies size, colour and transparency over time. [Krajcevski and Reppy](https://people.cs.uchicago.edu/~jhr/papers/2011/padl-particles.pdf#page=2) separate particle creation, evolution and rendering. The [Lab vertex stage](../examples/particle-lab/sprite.slang) keeps these appearance changes in the draw. Test the same keys at the same age before comparing full images. The example's blend and display conversion are separate material choices.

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
