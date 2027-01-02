# Draw GPU particles

Give the batch particles or a point source, a camera and your render pipeline. It simulates, depth-sorts and draws them on WebGPU or Direct3D 12, with optional mesh bounces and child particles. Start here for GPU particles. [GPU particles](gpu-particles.md) is the layer below.

## Use it

[Particle Lab](../examples/particle-lab/README.md) runs the batch in the browser.

<a id="experimental-vulkan"></a>
### Vulkan

Stage the [Vulkan batch](../raysynapse/device/vulkan/particles.hpp) with `raysynapse_stage_particles(game)`. Add `INTERACTIONS` for contacts. Keep its context alive through submission.

```cpp
#include <raysynapse/device/vulkan/particles.hpp>

// context is an raysynapse::gpu::vk::Context, shaders the staged directory.
raysynapse::gpu::vk::ParticleBatch batch(context, shaders, 1024);
raysynapse::gpu::vk::ParticleInput step;
step.rate = 120;
batch.run(step);
```

| Step | [Working example](../raysynapse/device/vulkan/particle-tests.cpp) |
| --- | --- |
| Simulate | Submit up to eight fixed steps outside a render pass. Zero steps updates only the order. |
| Draw | Call `bind` with an idle descriptor set and two storage buffer bindings. Bind your material and set, call `draw` inside the render pass and submit on the same context. See the [vertex shader](../raysynapse/device/tests/pictures/particle-test.slang). |
| Diagnose | Use `readback` for blocking checks. Check compute and storage limits or use [CPU simulation](fx-runtime.md). |

### WebGPU

Run `make particle-lab-web`. Serve `particles.mjs` and the six `particle*.wgsl` files together over HTTPS or localhost. See the [module](../raysynapse/device/webgpu/particles.mjs) and [host example](../examples/particle-lab/gpu.mjs).

```js
import {createParticleBatch} from './particles.mjs';

const batch = await createParticleBatch(device, {capacity: 1024, dt: 1 / 60});
batch.load(myFloat32Records);
batch.run({steps: 0, eye, forward});
```

A record is 16 floats: centre and age, velocity and lifetime, previous centre and radius, then four values for your shader. Negative age or no record leaves a slot inactive. Live age must be below lifetime. Skip `load` to start empty.

Bind `batch.pool` and `batch.order` as read-only storage in your vertex shader. For instance `i`, build the vertices around the particle in slot `order[i].y`. The batch issues six vertices per live particle unless you set `vertices` in `run`.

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

To emit on the GPU, start empty and pass a source each frame. Keep the step fixed and choose the number of steps from elapsed time. Zero steps only re-sort for the camera.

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

Expect particles to rise and bounce. `run` submits to the queue, so submit your draw before the next `run`, also for a second view. Each call starts from the defaults.

| Input | Meaning |
| --- | --- |
| `capacity`, `active` | Allocate 0–65,536 slots. A simulation tick clears slots at or above the active count, which defaults to capacity. |
| `dt`, `steps`, `seed` | Fixed seconds per tick in (0, 1], 0–8 ticks per call, seed from 0 to 16,777,215. Reset before exceeding 4,194,304 ticks. |
| `rate`, `lifetime` | Each eligible empty slot attempts emission with probability min(1, rate × dt). Lifetime is in seconds. |
| `center`, `spread`, `radius`, `floor` | World metres, Y up. Spread gives nonnegative half-widths. Omit floor to disable contact. |
| `velocity`, `variation`, `wind`, `drag` | Metres per second, velocity half-widths, air velocity and drag per second. Zero drag ignores wind and flow. |
| `acceleration`, `restitution`, `style` | Metres per second squared, bounce in [0, 1] and four caller values. |
| `eye`, `forward`, `near`, `far` | Centre depth along normalized forward must exceed near and be at most far. Zero far disables the far cutoff. |
| `flow` at creation | `{buffer, grid: [nx, ny, nz], origin, spacing}`: a read-only storage buffer of one float4 per cell, X fastest, at least two cells per axis, positive spacing. Keep it valid until the last submission finishes. |
| `flowGain` | 0 to 1. Mixes the flow with wind. |
| `loadShader` at creation | Returns the WGSL source, or a promise of it, for the entry point it is given. Use it to bundle the shaders yourself. |

`batch.reset()` clears the draw and restarts at tick zero. `batch.dispose()` frees the buffers.

### Direct3D 12

Include the [batch header](../raysynapse/device/d3d12/particles.hpp) and link the [device](../raysynapse/device/d3d12/README.md). Pass the six [particle kernels](gpu-particles.md) as DXIL byte spans in `ParticleBatch::entries` order. The constructor consumes them at once.

```cpp
#include <raysynapse/device/d3d12/particles.hpp>
using namespace raysynapse::gpu::d3d12;

ParticleBatch batch(context, shaders, 1024, 1.f / 60.f);
batch.load(myParticles);
batch.run({.steps = 0, .eye = eye, .forward = forward});
// Set your graphics pipeline and two vertex shader root SRVs first.
batch.bind(list, 0, 1);
batch.draw(list);
const auto fence = context.submit(list);
```

`myParticles` is a span of `raysynapse::device::particles::Particle`. The two root indices hold the pool and sorted keys. See the [probe shader](../tools/particle-batch/probe.slang) and [complete host](../tools/particle-batch/main.cpp).

- **Emit.** Set `ParticleInput::source` and `motion` to the [point and motion values](gpu-particles.md#try-a-point-source), and `floorContact` to use the floor. A velocity field is a `ParticleFlow` with a readable buffer on the same device.
- **Order.** Use one thread and the context's direct queue. `run` submits simulation and sorting and returns a fence value, or zero for no work. Submit the draw before the next update. After load or reset `ready()` is false and `draw` skips until a new sort.
- **Lifetime.** Destroy the batch before the context. Destruction drains the queue.

### Change size and colour over life

Give your draw shader a curve. Edit the keys to restyle live particles while paused. Collision radius, records, sort order and clock stay unchanged.

On WebGPU upload the result of `packParticleCurve` from [particles.mjs](../raysynapse/device/webgpu/particles.mjs) to a uniform buffer your draw pass owns.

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

In C++ [pack](../raysynapse/device/particle-curve.hpp) the same [LifetimeKey](../raysynapse/render/fx-curves.hpp) values as the CPU pool and upload them to your own constant buffer, as the [D3D12 test](../tools/particle-batch/main.cpp) does.

```cpp
#include <raysynapse/device/particle-curve.hpp>
const auto curve = raysynapse::device::particles::packParticleCurve(myLifetimeKeys);
```

Include [particle-curve.slang](../raysynapse/device/shaders/particle-curve.slang) in your shader on a free binding. Here the pool and sorted indices use bindings 0 and 1.

```hlsl
#include "raysynapse/device/shaders/particle-curve.slang"
[[vk::binding(2,0)]] ConstantBuffer<ParticleCurve> material : register(b2);

ParticleAppearance appearance(float age, float lifetime, float radius) {
    return sampleParticleCurve(material, saturate(age / lifetime), radius);
}
```

Use the returned `radius` for the sprite and `color` for linear RGB with straight alpha. At half life the example gives 0.375 times the original radius and RGBA (0.25, 0.625, 1, 0.625).

| Key field | Range |
| --- | --- |
| Keys | Up to 16, times strictly increasing from 0 to 1 after float32 conversion |
| `scale` | 0 to 1024 |
| RGB | 0 to 65504 |
| Alpha | 0 to 1 |
| Base radius | 0 to 100 m, the same input range as the CPU |
| Between keys | Values interpolate linearly and hold beyond the first and last key |
| No keys | White, opaque particles at the original radius |

### Mesh contact and child particles

Compile the extra `particleInteract` entry in [particle-interactions.slang](../raysynapse/device/shaders/particle-interactions.slang), as [Particle Lab](../examples/particle-lab/gpu.mjs) does. Pass three XYZ positions per triangle in world metres, as a flat list. An empty list removes the mesh.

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

A first inward hit at 0.35 m/s or faster spawns two children, and each emits one more on expiry. Children draw at once and move from the next tick. Death triggers need no mesh. A floor given to `run` also triggers children.

On D3D12 pass the seventh DXIL blob separately. Use the same triangle and rule values in the [C++ records](../raysynapse/device/particle-interactions.hpp).

```cpp
using namespace raysynapse::gpu::d3d12;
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

| Rule or response | Meaning |
| --- | --- |
| `trigger` | `impact` starts children one child radius from the contact. `death` starts them at the parent's last centre |
| `count` | Children per event |
| `velocity`, `variation` | World-space launch velocity and its half-widths, m/s |
| `minImpactSpeed` | Least incoming speed along the first contact normal in that tick, m/s |
| `friction` | Fraction of tangential velocity removed at each contact, 0 to 1 |
| `restitution` in `run` | Fraction of inward velocity reversed, 0 to 1 |

- **Counters.** After a tick, `batch.events` or `batch.eventCounters()` gives one uint4 per slot: depth, impacts, deaths and dropped child births since restart.
- **Changes.** `setInteractions` validates and restarts the simulation. Call it outside the hot loop. C++ uploads the rules with the next `run`.

### Use a larger receiver

The default batch has room for 128 triangles. Raise the budget at creation. Above 128 triangles the host builds a bounding volume hierarchy on the CPU, so call `setInteractions` during loading.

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

### Move a receiver

To see it, open [Particle Lab](../examples/particle-lab/README.md#add-a-second-burst), choose **WebGPU**, open **Graph → Mesh** and raise **Travel**. Particles bounce when the surface rises.

Enable motion at creation and install the initial triangles once. For each fixed tick, supply the positions at its start and end in world metres, with every triangle and corner in the same order. For a skinned mesh, evaluate the vertices at both times. It does not depend on a particular rig or clip.

```js
const batch = await createParticleBatch(device, {
  capacity: 4096, interactions: true, moving: true, maxTriangles: 256
});
batch.setInteractions({triangles: before, friction: 0.1});
batch.load(myFloat32Records);
batch.setMovingCollider(before, after);
batch.run({steps: 1, eye, forward, restitution: 0.5});
```

JavaScript takes a flat `Float32Array` of nine numbers per triangle. D3D12 takes spans of `particle::Triangle`. The last constructor argument enables motion.

```cpp
ParticleBatch batch(context, shaders, 4096, 1.f / 60.f, interactionDxil, 256, true);
batch.setInteractions(before, {}, .1f);
batch.load(myParticles);
batch.setMovingCollider(before, after);
ParticleInput frame{.eye = eye, .forward = forward};
frame.motion.restitution = .5f;
batch.run(frame);
```

- **Playback.** The next simulation tick consumes the pair. Extra ticks in the same call hold the final pose, so submit one pair and one step at a time to animate every catch-up tick. For a teleport, pass the destination twice. After reset, replay the pairs in order.
- **Response.** Bounce, friction and impact thresholds use speed relative to the surface.

### Check both paths

Run `node --test tools/particle-batch.test.mjs` for the CPU checks. Build the native probe in a Visual Studio x64 developer shell with Slang, CMake, Ninja and Windows Graphics Tools.

```sh
cmake -S tools/particle-batch -B out/particle-batch -G Ninja -DCMAKE_BUILD_TYPE=Release -DTEST_SLANG_CPU=ON
cmake --build out/particle-batch
ctest --test-dir out/particle-batch -V
```

## Cost

- **Memory.** Storage grows with the peak particle count, and `batch.bytes` reports it. [GPU particles](gpu-particles.md) lists the buffer sizes.
- **Work.** A one-step sorted view uses 26 dispatches and no CPU readback. Benchmark the serial prefix scan before raising capacity.
- **Contact.** The rule buffer takes up to 2,097,840 bytes. Large overlapping triangles and very wide sweeps can visit every leaf of the tree. If the host misses its frame budget, use a smaller collision mesh or split the workload.
- **Families.** Each root reserves a family of slots. Two children followed by one per child need 1 + 2 + 2 = 5 slots, so a 4,096-slot batch supports 819 roots. Read `batch.roots` or `batch.roots()` before loading records or setting a per-root rate, and leave `active` at capacity.
- **Uploads.** On D3D12 `load` waits for completion. Steady playback rotates three submissions.

## Limits

- **Experimental.** Without compute, use the [CPU simulation](fx-runtime.md).
- **Device limits.** WebGPU needs six storage bindings at the compute stage for interactions. Split your batches if a device limit is too low.
- **Sorting.** Centre sorting can misorder intersecting translucent geometry.
- **Contact.** Up to 32,768 two-sided triangles and three contacts per tick. Coordinates must be finite and within ±1,000,000 m, and triangle areas at least 0.0000005 m² in both poses. Precision is best near the origin.
- **Child rules.** Up to eight generations of one impact or death rule each, and at most 64 slots per family. A birth into an occupied or disabled slot is dropped.
- **Moving receivers.** Vertices follow straight lines between samples, so a fast rotation can miss a hit, as [the rotating tip](fx-events.md#catch-a-rotating-tip) shows. Use a shorter step with a fresh pair per step. Start particles outside the mesh. Collapsing faces, grazing paths and a second hit on one deforming face can be unreliable.

## When it fails

- **The device is lost.** On WebGPU the batch disposes itself and later calls throw `Particle batch disposed or device lost`. Stop the loop, get a new device and recreate your draw pipeline and batch. On D3D12 recreate the context and the batch.
- **Creation throws.** `Cannot fetch <name>.wgsl` names a missing shader. `Particle buffers exceed device limits. Reduce capacity, maxTriangles or disable interactions` says what to change. Otherwise check the input ranges before retrying.
- **The linker misses `ParticleBatch`.** Link `RaySynapse::device`.
- **Packing a curve throws.** Keep the previous buffer and fix the reported key.
- **A mesh or rule change is rejected.** The previous simulation stays intact. If the optional shader fails, construct a plain six-kernel batch or switch to the CPU, and report the change to the user.
- **A contact reports −2, or fast particles stick in tight corners.** Shorten the step or use a simpler shape.
- **Turn it off.** Set `rate` to zero and keep ticking to drain. `setInteractions()` with no arguments restores the plain step kernel. Pack `[]` in JavaScript or `{}` in C++ and upload again to drop the curve.

[Compiled example](../examples/particle-lab/lab.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#managed-particles)
