# Draw GPU particles

**Experimental · P2.2.** The batch owns simulation, depth ordering and indirect draw arguments. You provide particles or a point source, a camera and a render pipeline. It emits nothing by default. For collisions against a mesh, event chains or a machine without compute, use the [CPU simulation](fx-runtime.md).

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

## Check both paths

Run `node --test tools/particle-batch.test.mjs` for the CPU command checks. To run the optional WebGPU readback test, start `make particle-lab`, install a Playwright Chromium browser and set `PARTICLE_LAB_URL` to the served directory URL ending in a slash. Run the same command. Set `PARTICLE_REQUIRE_4090=1` for the production adapter checks in Chromium. If Playwright lives outside the checkout set `VIEWER_PLAYWRIGHT` to its module path.

For the native probe use a Visual Studio x64 developer shell with Slang, CMake, Ninja and Windows Graphics Tools installed.

```sh
cmake -S tools/particle-batch -B out/particle-batch -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/particle-batch
ctest --test-dir out/particle-batch -V
```

Both hardware probes check an indirect pixel, velocity sampling, floor contact and active cutoff. Expect 130,383 sorted slot comparisons across 0, 1, 129, 1,024 and 65,536 slots at 30, 60 and 120 Hz. The tests include depth ties, camera reversal, paused state, repeat and drain. Readbacks make these correctness checks unsuitable for timing.

## Why this schedule

The D3D12 path uses UAV barriers between dependent dispatches and [buffer promotion and decay](https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12#state-decay-to-common) between submissions. [Indirect drawing](https://learn.microsoft.com/en-us/windows/win32/direct3d12/indirect-drawing) consumes a 16-byte draw record. Combining lists in one submission would change the resource transition requirements.

The [six kernels](gpu-particles.md) use the stable split principle from [Blelloch's prefix sums](https://www.cs.cmu.edu/~guyb/papers/Ble93.pdf) and per-block histograms as in [Satish, Harris and Garland](https://www.cs.umd.edu/class/spring2021/cmsc714/readings/Satish-sorting.pdf). Equal depth retains slot order. Eight four-bit passes match the digit width in [FidelityFX Parallel Sort](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/parallel-sort/). Here one invocation scans offsets serially. Benchmark this cost before increasing capacity.

[WebGPU's sample](https://github.com/webgpu/webgpu-samples/blob/main/sample/particles/main.ts) shares storage with a vertex stream. [Babylon.js](https://github.com/BabylonJS/Babylon.js/blob/master/packages/dev/core/src/Particles/computeShaderParticleSystem.pure.ts) alternates two particle buffers. Independent slots let this integrator update in place. Only key and index pairs alternate. Each dispatch sees a distinct aligned uniform offset for its tick or digit. The [WebGPU indirect draw](https://gpuweb.github.io/gpuweb/#dom-gpurendercommandsmixin-drawindirect) uses first instance zero. A one-step sorted view uses 26 dispatches and no CPU readback. Centre sorting can still misorder intersecting translucent geometry.
