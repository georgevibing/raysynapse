# Draw GPU particles

**Experimental · P2.2.** The batch owns simulation, depth ordering and indirect draw arguments. You provide particles or a point source, a camera and a render pipeline. It emits nothing by default. Opt into [mesh contact and child particles](#mesh-contact-and-child-particles) or [a moving surface](#move-a-receiver) on either GPU backend. For a machine without compute use the [CPU simulation](fx-runtime.md).

## WebGPU

Run `make particle-lab-web`. Serve `particles.mjs` and the six `particle*.wgsl` files together over HTTPS or localhost. See the [module](../engine/device/webgpu/particles.mjs) and [host example](../examples/particle-lab/gpu.mjs).

```js
import {createParticleBatch} from './particles.mjs';

const batch = await createParticleBatch(device, {capacity: 1024, dt: 1 / 60});
batch.load(myFloat32Records);
batch.run({steps: 0, eye, forward});
```

Supply up to 1,024 records of 16 floats in this example. Each holds centre XYZ and age, velocity XYZ and lifetime, previous centre XYZ and radius, then four values for your shader. Negative age makes a slot inactive. Missing slots start inactive. Live age must be below lifetime. Loading replaces the first tick. Skip `load` to start empty.

Bind `batch.pool` and `batch.order` as read-only storage in your vertex shader. For instance index `i`, use the slot `order[i].y`. Build the vertices around that particle's centre. The batch issues six vertices per live particle unless you set `vertices` in `run`.

```wgsl
struct Particle {
    positionAge: vec4f,
    velocityLife: vec4f,
    priorSize: vec4f,
    style: vec4f,
}
@group(0) @binding(0) var<storage, read> pool: array<Particle>;
@group(0) @binding(1) var<storage, read> order: array<vec2u>;
```

To emit on the GPU, start from an empty batch and pass a source each frame. Keep the simulation step fixed and use elapsed time to choose the number of steps. A zero step count only changes the camera order.

```js
batch.run({
  steps: 1, eye, forward, seed: 42, rate: 3,
  center: [0, 0, 0], spread: [0.2, 0, 0.2], radius: 0.015,
  velocity: [0, 2, 0], variation: [0.4, 0.3, 0.4], lifetime: 1,
  acceleration: [0, -9.81, 0], floor: 0, restitution: 0.4,
  style: [1, 0.7, 0.2, 1]
});
// In the next render pass, set your pipeline and bind groups first.
batch.draw(pass);
```

Expect particles to rise and bounce. Set `rate` to zero and keep ticking to drain. `run` submits to the device queue. Submit your draw before calling `run` again, including when rendering a second view. Queue order protects the shared state. Each call uses fresh parameter defaults.

| Input | Meaning |
| --- | --- |
| `capacity`, `active` | Allocate 0–65,536 slots. A simulation tick clears slots at or above the active count, which defaults to capacity. |
| `dt`, `steps`, `seed` | Fixed seconds per tick in (0, 1], 0–8 ticks per call, seed from 0 to 16,777,215. Reset before exceeding 4,194,304 ticks. |
| `rate`, `lifetime` | Each eligible empty slot attempts emission with probability min(1, rate × dt). Lifetime is in seconds. |
| `center`, `spread`, `radius`, `floor` | World metres, Y up. Spread gives nonnegative half-widths. Omit floor to disable contact. |
| `velocity`, `variation`, `wind`, `drag` | Metres per second, velocity half-widths, air velocity and drag per second. Zero drag ignores wind and flow. |
| `acceleration`, `restitution`, `style` | Metres per second squared, bounce in [0, 1] and four caller values. |
| `eye`, `forward`, `near`, `far` | Centre depth along normalized forward must exceed near and be at most far. Zero far disables the far cutoff. |

At creation, optionally supply `flow: {buffer, grid: [nx, ny, nz], origin, spacing}` with an X-fastest read-only storage buffer of one float4 per cell, at least two cells per axis and positive cell spacing. Keep the borrowed buffer valid until the last submission finishes. Set `flowGain` from zero to one in `run` to mix it with wind. To bundle WGSL yourself, supply `loadShader(name)` returning source text or a promise for the entry point named by `name`.

Use `batch.reset()` to clear the draw and restart at tick zero. The first step overwrites stale slots. `batch.bytes` reports owned buffer bytes. Call `batch.dispose()` when finished. On device loss the batch disposes automatically. Stop the loop, obtain a new device and recreate your draw pipeline and batch. On load or validation errors, check the shader names and input ranges before retrying.

## Direct3D 12

On Windows include the [batch header](../engine/device/d3d12/particles.hpp) and link the [device](../engine/device/d3d12/README.md). Compile the six [particle kernels](gpu-particles.md) as DXIL. Supply them as byte spans in `ParticleBatch::entries` order. The constructor consumes them immediately.

```cpp
#include <engine/device/d3d12/particles.hpp>
using namespace engine::gpu::d3d12;

ParticleBatch batch(context, shaders, 1024, 1.f / 60.f);
batch.load(myParticles);
batch.run({.steps = 0, .eye = eye, .forward = forward});
// Set your graphics pipeline and two vertex shader root SRVs first.
batch.bind(list, 0, 1);
batch.draw(list);
const auto fence = context.submit(list);
```

Use a span of `engine::device::particles::Particle` for `myParticles`. The two root indices hold the pool and sorted keys. See the [probe shader](../tools/particle-batch/probe.slang) and [complete host](../tools/particle-batch/main.cpp). Set `ParticleInput::source` and `motion` to the [point and motion values](gpu-particles.md#try-a-point-source) for emission. Set `floorContact` explicitly to activate the floor. For a velocity field, provide `ParticleFlow` with a separate readable buffer on the same device, dimensions, origin and spacing.

Use a single thread and the context's direct queue. `run` submits simulation and sorting and returns a fence value or zero for no work. Submit the draw before the next update. `ready()` is false after load or reset and `draw` skips until a new sort. The explicit upload waits for completion. Steady playback rotates three command allocators and uniform buffers, waiting for each slot's previous submission before reuse. Destroy the batch before the context. Destruction drains the queue. On device loss recreate both.

## Change size and colour over life

Give your draw shader a curve. Edit the keys to restyle live particles while paused. The collision radius, particle records, sort order and clock stay unchanged.

On WebGPU import `packParticleCurve` from [particles.mjs](../engine/device/webgpu/particles.mjs). Upload its result to a uniform buffer owned by your draw pass.

```js
import {packParticleCurve} from './particles.mjs';

const curve = packParticleCurve([
  {time: 0.25, scale: 0.25, color: [0, 0.25, 1, 0.25]},
  {time: 0.75, scale: 0.5, color: [0.5, 1, 1, 1]}
]);
const material = device.createBuffer({
  size: curve.byteLength, usage: GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST
});
device.queue.writeBuffer(material, 0, curve);
```

In C++ use the same [LifetimeKey](../engine/render/fx-curves.hpp) values you supply to the CPU pool. Upload the [packed result](../engine/device/particle-curve.hpp) to your own constant buffer. The [D3D12 test](../tools/particle-batch/main.cpp) shows the upload and root binding.

```cpp
#include <engine/device/particle-curve.hpp>
const auto curve = engine::device::particles::packParticleCurve(myLifetimeKeys);
```

Include [particle-curve.slang](../engine/device/shaders/particle-curve.slang) in your shader. Use a free binding on your draw pipeline. Here the pool and sorted indices use bindings 0 and 1.

```hlsl
#include "engine/device/shaders/particle-curve.slang"
[[vk::binding(2,0)]] ConstantBuffer<ParticleCurve> material : register(b2);

ParticleAppearance appearance(float age, float lifetime, float radius) {
    return sampleParticleCurve(material, saturate(age / lifetime), radius);
}
```

Use the returned `radius` for the sprite and `color` for linear RGB with straight alpha. At half life the example gives 0.375 times the original radius and RGBA (0.25, 0.625, 1, 0.625). [Particle Lab](../examples/particle-lab/sprite.slang) puts the curve after its camera constants in the same binding.

Supply up to 16 keys with strictly increasing times from 0 to 1 after float32 conversion. Scale must be in [0, 1024], RGB in [0, 65504] and alpha in [0, 1]. Keep base radius in [0, 100] metres for the same input range as the CPU. Values interpolate linearly and hold beyond the first and last key. Empty keys give white, opaque particles at the original radius. Pass `[]` in JavaScript or `{}` in C++ and upload again to restore that state. If packing throws, keep the previous buffer and fix the reported key before retrying.

See [storage and cost](gpu-particles.md#lifetime-curves). This is an optional shader function. Existing simulation and material bindings stay unchanged unless you opt in.

## Mesh contact and child particles

Compile the extra `particleInteract` entry in [particle-interactions.slang](../engine/device/shaders/particle-interactions.slang). The [Particle Lab](../examples/particle-lab/gpu.mjs) already includes it. Pass a flat list of three XYZ positions per triangle, in world metres. Use an empty list to remove the mesh.

```js
const batch = await createParticleBatch(device, {capacity: 4096, interactions: true});
batch.setInteractions({
  triangles: myTrianglePositions, friction: 0.1,
  chain: [
    {trigger: 'impact', count: 2, velocity: [0, 2, 0], variation: [1, 0, 1],
     radius: 0.01, lifetime: 0.4, style: [1, 0.6, 0, 1], seed: 11, minImpactSpeed: 0.35},
    {trigger: 'death', count: 1, radius: 0.015, lifetime: 0.2, style: [1, 1, 1, 1]}
  ]
});
batch.load(myFloat32Records);
batch.run({eye, forward, restitution: 0.5});
```

Send a particle towards the mesh. Its first inward hit at 0.35 m/s or faster spawns two children. Each child emits one more particle on expiry. New children draw immediately and advance on the next tick. A death trigger works without a mesh. A floor supplied in `run` can also trigger children.

On D3D12 pass the seventh DXIL blob separately. Use the same triangle and rule values in the [C++ records](../engine/device/particle-interactions.hpp).

```cpp
using namespace engine::gpu::d3d12;
ParticleBatch batch(context, shaders, 4096, 1.f / 60.f, interactionDxil);
std::array chain{
    particle::Child{.trigger = particle::Trigger::impact, .count = 2, .seed = 11,
        .velocity = {0, 2, 0}, .variation = {1, 0, 1}, .radius = .01f, .lifetime = .4f,
        .style = {1, .6f, 0, 1}, .minImpactSpeed = .35f},
    particle::Child{.trigger = particle::Trigger::death, .radius = .015f,
        .lifetime = .2f, .style = {1, 1, 1, 1}}
};
batch.setInteractions(myTriangles, chain, .1f);
batch.load(myParticles);
ParticleInput frame{.eye = eye, .forward = forward};
frame.motion.restitution = .5f;
batch.run(frame);
```

### Use a larger receiver

The default batch reserves room for 128 triangles. Increase the budget at creation for larger meshes. Keep the same `setInteractions` call. Both hosts build a bounding volume hierarchy on the CPU for meshes above 128 triangles. Smaller meshes go through a direct scan, even in a larger batch.

```js
const batch = await createParticleBatch(device, {
  capacity: 4096, interactions: true, maxTriangles: 32768
});
batch.setInteractions({triangles: myTrianglePositions});
```

```cpp
ParticleBatch batch(context, shaders, 4096, 1.f / 60.f, interactionDxil, 32768);
batch.setInteractions(myTriangles);
```

Budget for the [receiver storage](gpu-particles.md#add-mesh-contact-and-child-emission). The largest static GPU rule buffer takes 2,097,840 bytes. Build the tree once during loading. Large overlapping triangles and very wide sweeps can still visit every leaf. Choose a smaller collision mesh or split the workload if the host misses its frame budget. WebGPU requires six storage bindings at the compute stage when interactions are enabled.

### Move a receiver

In [Particle Lab](../examples/particle-lab/README.md#add-a-second-burst), choose **WebGPU**, open **Graph → Mesh** and raise **Travel**. Watch particles bounce when the surface rises. Return Travel to zero to compare.

In your own player, enable motion when creating the batch. Install the initial triangles once. For each fixed tick, supply the positions at its start and end. Keep every triangle and corner in the same order. For a skinned mesh, evaluate the vertices at both times and transform them into world metres. Use a simple collision mesh when possible. The batch takes positions only. It has no dependency on a particular rig or clip.

```js
const batch = await createParticleBatch(device, {
  capacity: 4096, interactions: true, moving: true, maxTriangles: 256
});
batch.setInteractions({triangles: before, friction: 0.1});
batch.load(myFloat32Records);
batch.setMovingCollider(before, after);
batch.run({steps: 1, eye, forward, restitution: 0.5});
```

Use a flat `Float32Array` of nine numbers per triangle in JavaScript. For D3D12 supply spans of `particle::Triangle`. The final constructor argument enables motion.

```cpp
ParticleBatch batch(context, shaders, 4096, 1.f / 60.f, interactionDxil, 256, true);
batch.setInteractions(before, {}, .1f);
batch.load(myParticles);
batch.setMovingCollider(before, after);
ParticleInput frame{.eye = eye, .forward = forward};
frame.motion.restitution = .5f;
batch.run(frame);
```

- **Playback.** A new pair replaces any pending pair and preserves live particles, child rules and counters. A paused view keeps the pair pending. The next simulation tick consumes it. Extra ticks in the same call hold the final pose. To animate every catch-up tick, submit one pair and one step at a time. For a teleport, pass the destination twice. Reset discards pending motion and holds the last submitted end pose. Replay the pairs in order after reset.
- **Response.** Bounce, friction and impact thresholds use speed relative to the surface. The impact child follows the contact point to its end pose, offset by one child radius along the impact normal. The child's launch velocity stays in world space.
- **Diagnostics.** With motion enabled, the [event buffer](gpu-particles.md#pose-pairs) also stores four floats per slot after the counters. After a step, read byte offset `16 * (capacity + slot)`. The first float is the first impact time as a fraction of the latest tick, −1 for no contact or −2 for an unresolved sweep. The other three give the receiver velocity in m/s for a resolved hit. Only the latest tick survives a multi-step call.
- **Limits.** Vertices follow straight lines between samples. For large rotations create the batch at a shorter fixed step and submit a fresh pose pair per step. See [the rotating tip](fx-events.md#catch-a-rotating-tip) for a case where sampling only at the two ends of the original tick misses an impact. Start particles outside the mesh. Collapsing faces, grazing paths and a second hit after separating from the same deforming face can give unreliable contacts. On −2 the particle stops advancing for this tick. Shorten the step or use a simpler shape. For a separate CPU implementation see [moving collision meshes](fx-events.md#move-a-collision-mesh).

### Limits and recovery

- **Contact.** The swept sphere tests both sides of up to 32,768 triangles, including edges and corners. Supply finite coordinates within ±1,000,000 m and a triangle area of at least 0.0000005 m² in both poses. Work near the origin. Float precision can lose tiny features or grazing hits far away. The solver handles up to three contacts per tick, then stops at the last contact. Reduce the step if fast particles get stuck in tight corners.
- **Child rules.** Supply up to eight generations, each with a single impact or death rule. `minImpactSpeed` uses incoming speed along the first contact normal in that tick. An impact child starts one child radius from the contact. A death child starts at the parent's last centre. With a floor, the centre of a new or loaded particle starts at least one radius above it. Correcting a low starting position by itself does not trigger an impact. Velocity and variation are world-space. Children share the batch acceleration, drag, wind, flow, floor and contact response. Friction removes a fraction of tangential velocity at each contact. Restitution reverses a fraction of inward velocity.
- **Storage.** Each root reserves a family. Two children followed by one per child require 1 + 2 + 2 = 5 slots. A 4,096-slot batch then supports 819 roots. Families must fit the batch and use at most 64 slots each. Read `batch.roots` in JavaScript or `batch.roots()` in C++ before loading records or computing a per-root emission rate. Leave `active` at capacity to keep all child slots available. A request for an occupied or disabled slot is dropped. Existing children keep running.
- **Counters.** After a simulation tick, read `batch.events` or `batch.eventCounters()` as one unsigned four-component vector per slot. The fields give depth, impacts, deaths and dropped child births since restart. Counters stay unchanged when the camera moves during pause. When interactions are disabled, the counter accessor returns null.
- **Replacement.** `setInteractions` validates before upload and starts a fresh simulation. Call it when changing the mesh or rules, outside the hot loop. Calling it with no arguments restores the original step kernel. An invalid change leaves the previous simulation intact. If the optional shader fails, construct a plain six-kernel batch or switch to CPU and report the change to the user.

## Check both paths

Run `node --test tools/particle-batch.test.mjs` for the CPU command checks. To run the optional WebGPU readback test, start `make particle-lab`, install a Playwright Chromium browser and set `PARTICLE_LAB_URL` to the served directory URL ending in a slash. Run the same command. Set `PARTICLE_REQUIRE_4090=1` for the production adapter checks in Chromium. If Playwright lives outside the checkout set `VIEWER_PLAYWRIGHT` to its module path.

For the native probe use a Visual Studio x64 developer shell with Slang, CMake, Ninja and Windows Graphics Tools installed. The probe now uses the renderer's pinned GLM for CPU curve keys. For an offline build add `-DFETCHCONTENT_SOURCE_DIR_GLM=path/to/glm` to the configure command.

```sh
cmake -S tools/particle-batch -B out/particle-batch -G Ninja -DCMAKE_BUILD_TYPE=Release -DTEST_SLANG_CPU=ON
cmake --build out/particle-batch
ctest --test-dir out/particle-batch -V
```

Both hardware probes check an indirect pixel, velocity sampling, floor contact and active cutoff. Expect 130,383 sorted slot comparisons across 0, 1, 129, 1,024 and 65,536 slots at 30, 60 and 120 Hz. The tests include depth ties, camera reversal, paused state, repeat and drain. A separate 11-slot probe checks mesh hits, misses, edge and corner contact at radii down to 0.0001, floor recovery, impact and death generations, bounded drops, paused counters, replay and disabled recovery. Readbacks make these correctness checks unsuitable for timing.

To check the lifetime shader without a GPU, run `ctest --test-dir out/particle-batch -R particle-curve-cpu -V`. It compares 4,369 samples to the CPU curve. The D3D12 pixel test checks an empty curve and an interpolated radius and tint. The WebGPU test uses the real Lab vertex shader to compare coverage and colour at fixed age. It changes keys without advancing the clock, then verifies empty-curve recovery and the original particle record.

The moving tests check a lifting surface against a stationary particle, the child's launch point, a bending face, a fast edge and corner, a close miss and two bounces in a moving corridor. A shuffled 257-triangle mesh catches incorrect pairing or bounds that cover only the end pose. The CPU translation also constructs 128 known impacts on a shearing face and checks time and velocity independently. A particle centred exactly on the deforming face must report −2 without adding a contact.

The [dense receiver](../tools/particle-batch/receiver.hpp) checks 257 drops against 32,768 triangles, replacement with two triangles and the winner of an equal-time corner contact. Both hardware probes use analytical expected heights. For just the CPU translation use `ctest --test-dir out/particle-batch -R particle-cpu -V`. This optional probe depends on Slang 2026.24 generated names. It checks 13,107 families in 65,536 slots, the dense drops against an independent double-precision search and 4,096 oblique sweeps against the linear version of the same kernel. Omit `-DTEST_SLANG_CPU=ON` when building only the native probe in a fresh directory.

## Why this schedule

The D3D12 path uses UAV barriers between dependent dispatches and [buffer promotion and decay](https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12#state-decay-to-common) between submissions. [Indirect drawing](https://learn.microsoft.com/en-us/windows/win32/direct3d12/indirect-drawing) consumes a 16-byte draw record. Combining lists in one submission would change the resource transition requirements.

The [six kernels](gpu-particles.md) use the stable split principle from [Blelloch's prefix sums](https://www.cs.cmu.edu/~guyb/papers/Ble93.pdf) and per-block histograms as in [Satish, Harris and Garland](https://www.cs.umd.edu/class/spring2021/cmsc714/readings/Satish-sorting.pdf). Equal depth retains slot order. Eight four-bit passes match the digit width in [FidelityFX Parallel Sort](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/parallel-sort/). Here one invocation scans offsets serially. Benchmark this cost before increasing capacity.

[WebGPU's sample](https://github.com/webgpu/webgpu-samples/blob/main/sample/particles/main.ts) shares storage with a vertex stream. [Babylon.js](https://github.com/BabylonJS/Babylon.js/blob/master/packages/dev/core/src/Particles/computeShaderParticleSystem.pure.ts) alternates two particle buffers. Independent slots let this integrator update in place. Only key and index pairs alternate. Each dispatch sees a distinct aligned uniform offset for its tick or digit. The [WebGPU indirect draw](https://gpuweb.github.io/gpuweb/#dom-gpurendercommandsmixin-drawindirect) uses first instance zero. A one-step sorted view uses 26 dispatches and no CPU readback. Centre sorting can still misorder intersecting translucent geometry.

## Cost

Storage grows with the maximum simultaneous particle count.

## Limits

Reduce capacity or split your batches if the device limit is too low.

[Compiled example](../examples/particle-lab/lab.cpp) · [How this was measured](progress.md)
