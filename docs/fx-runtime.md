# Simulate particles in C++

Use [fx::World](../engine/render/fx-runtime.hpp) to spawn particles, change their motion and replay a fixed sequence. This experimental CPU API needs C++23 and GLM. Your application chooses the shapes, materials and draw calls. For stateless geometry at an absolute time, see [decals and billboards](fx.md). For compute dispatches, see [GPU particles](gpu-particles.md).

Try the [interactive editor](../examples/particle-lab/README.md). Add [mesh collisions, child particles and curves](fx-events.md) to a world. Use [ribbons](trails.md) to draw paths or [managed GPU batches](particle-batch.md) to simulate on the device.

## Emit from a point and a line

Save this as `main.cpp`. One emitter alternates between two sources. Each particle lives for one second. Drag lets the wind carry both streams to the right.

```cpp
#include <engine/render/fx-runtime.hpp>
#include <iostream>

namespace fx = engine::render::fx;

int main() {
    fx::World world;
    const fx::Source sources[] = {
        fx::Source::point({0, 0, 0}),
        fx::Source::segment({-1, 1, 0}, {1, 1, 0}),
    };
    fx::Emitter emitter;
    emitter.particlesPerSecond = 24;
    emitter.particle.radius = .02f;
    emitter.particle.velocityMin = {-.2f, .5f, 0};
    emitter.particle.velocityMax = { .2f,  1.f, 0};
    emitter.particle.drag = 1.f;

    auto h = world.play(emitter, {.source = sources, .seed = 42});
    world.setWind(h, {.8f, 0, 0});
    for (unsigned i = 0; i < fx::ticksPerSecond; ++i)
        world.advance();
    std::cout << world.particles().size() << " live\n";

    world.stop(h, fx::Stop::Drain);
    while (world.alive(h))
        world.advance();
    std::cout << world.particles().size() << " live\n";
}
```

Already linking `engine::render`? Build and run your program. For a standalone test, copy the [engine directory](../engine/README.md) beside `main.cpp` as `engine/`. Add this `CMakeLists.txt` next to it.

```cmake
cmake_minimum_required(VERSION 3.28)
project(ParticleDemo LANGUAGES CXX)
add_subdirectory(engine)
add_executable(particles main.cpp)
target_link_libraries(particles PRIVATE engine::render)
```

From that folder, run the following commands with CMake 3.28+ and Ninja. The first configure downloads GLM.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/particles
```

On Windows use a Visual Studio developer shell and run `./build/particles.exe`. Expect `24 live`, then `0 live`. The program runs entirely on the CPU and opens no window.

## Drive a frame

1. Set controls before the next tick. Use `world.setEnabled(h, false)` to stop new births while existing particles keep moving. Resume with `true`. Passing new sources to `world.attach(h, sources)` moves only future births.
2. Call `world.advance()` once per 1/60 s of simulation time. Accumulate any remainder in the host. Call `world.pause(true)` to pause everything or `world.step()` to force one tick. A separate `world.pause(h, true)` freezes that emitter and its particles even during a step.
3. Read `world.inspect(h)` for the sources, seed, local tick, wind and playback state. Read `world.particles()` for all live particles. Use `p.owner` to choose their appearance. Interpolate positions with `p.interpolate(alpha)`, where `alpha` is the fractional tick in [0, 1]. Draw each view from the same state. Consume borrowed spans before modifying the pool.

## Choose a source and motion

- Pass 1–16 sources in world metres. The world copies them and cycles through them in order. `fx::Source::point(p)` emits exactly at `p`. `fx::Source::segment(a, b)` samples the line between the endpoints. Add a positive third argument to sample the side of a cylinder of that radius.
- Set `emitter.particle` before calling `play`. Velocity limits are per axis in m/s. Set `acceleration` in m/s² and `drag` in 1/s. With zero drag, wind has no effect. Set `minLifetime` and `maxLifetime` in seconds. The CPU integrates motion without collisions by default.
- For a one-time burst use `world.emit(emitter.particle, {.position = {2, 0, 0}, .count = 8})`. Pass a span of `fx::Burst` for several bursts. Each burst supplies its own wind and seed. The return value counts accepted particles. Bursts have no emitter owner.

## Restart or remove an emitter

`world.restart(h)` removes that emitter’s particles and resets its clock, seed sequence, wind and enabled state. It keeps the latest attachment. The global clock and particle IDs keep advancing.

`fx::Stop::Drain` releases an emitter pause, stops spawning and retires the handle after the last particle expires. An empty emitter retires on the next tick. Before retirement, restart to resume emission. Use `world.stop(h, fx::Stop::Kill)` to remove that emitter and its particles immediately. Independent bursts survive. Keep handles in their original world and check `world.alive(h)` before reusing one.

## Size, diagnose and replay

- The default pool holds 16 emitters and 4,096 particles. Pass `fx::Limits{.particles = 8192, .emitters = 32}` to the world constructor to change it. The maxima are 1,048,576 particles and 1,024 emitters. Zero disables a pool. Use `fx::World::requiredBytes(limits)` to estimate storage. `world.stats().reservedBytes` counts vector payload, excluding allocator overhead.
- Each emitter accepts 0–65,536 particles per second. Positions must stay within ±1,000,000 m, wind within ±100 m/s, velocity within ±1,000 m/s and acceleration within ±1,000 m/s² per axis. Drag ranges from 0 to 1,000. Lifetimes must be positive and at most 3,600 s. Particle and cylinder radii must be positive and at most 100 m. Cylinder endpoints must be at least 0.00001 m apart.
- Invalid controls, stale handles and exhausted emitter slots throw `std::invalid_argument`. Correct the named input or release a slot. Invalid burst batches fail as a whole. Valid bursts fill available slots in order. Check cumulative `emitted` and `dropped` alongside `live`. Dropped particles consume IDs and advance source selection.
- Start a fresh world with the same initial sources. `world.replayTo(target, cues, apply)` visits ordered cues with unsigned `tick` fields, including those at the target. Supply a callback taking the world and one cue. Apply edits there and leave stepping to the replay. To seek backwards, reconstruct from zero. Exact repeats apply within one build. Different floating-point implementations may vary.

Run the [CPU test](../engine/render/fx-runtime-tests.cpp) with `./out/core/engine/engine-fx-runtime-tests --inspect 60` after a [core build](build.md#run-the-portable-no-gpu-check). Expect wind [1.4, 0, 0] m/s. At tick 72 the wind reverses. At 96 spawning stops. The command accepts integer ticks 0–3,600. Invalid usage exits 2. GPU time is reported as null.

## Migrate from runtime version 1

Replace the old fire preset with an `fx::Emitter` and explicit sources. Set the particle parameters and emission rate in your application. Replace the old wind and fuel setters with `setWind` and `setEnabled`. Rename the effect capacity to `limits.emitters`. The version 2 inspection record reports `enabled`. Derive any colour or brightness curve from age and lifetime in your host.

[The Last Coal](../examples/last-coal/README.md) owns its burn and cooling curves, meshes and GPU simulation. Its [scene code](../examples/last-coal/scene.hpp) shows how a host supplies those controls. It runs its particles on the GPU and does not create a CPU particle world.

## Repeat the range check

Use this separate viewer test to check that animated vertices and particle vertices do not overwrite each other.

Build the [model viewer](../examples/model-viewer/README.md) with its clip tests to obtain
`tests/ribbon.rig`. On Windows use
`model-viewer.exe night-line.pack --stage night-line.stage --rig tests/ribbon.rig --studio`.
On WebGPU put the files beside the player as `demo.pack`, `demo.stage` and `demo.rig`, then
open `?stage&rig`. Add `&still` to hold the start. In a copy of the stage add the line
`rig-origin -0.28 2.4 1.65` to place the diagnostic green strip among the motes. This optional
world translation defaults to zero. The server receives fixed filenames only.

Press P to pause or resume the stage and clip. During an active camera take, its controls
take precedence. Backtick enters and leaves free flight. To restore the original stage,
omit `--rig` or open `?stage`. No attachment setting persists. A failed stage or rig load
leaves the previous viewer scene available.

For a custom host, prepare [SceneEffects](../examples/model-viewer/scene-fx.hpp) before
appending the actor. Pass `{.prefix = dust.range()}` to
[ClipPlayer::attachRig](../examples/model-viewer/clip-player.hpp). The shared dynamic
upload starts at the dust. Only the final opaque rig can pack previous positions into RGBA.
`gpu::Effects::firstPackedDraw` chooses the first packed draw with `packedMotion` enabled.
Leaving it at `UINT32_MAX` retains whole-tail packing. Compute bend requires the whole tail.
Use `player.detach(scene)` to hide the actor and restore its vertex colours without moving
the dust. Rebuild the scene and device to change topology or reclaim the reserved span.

The [mixed tests](../examples/model-viewer/clip-tests.cpp) check both update orders, frozen
topology, replay, pause, cuts and detach. The [metrics runner](../examples/model-viewer/metrics/runner.mjs)
accepts `--rig` with `--stage`. Check the 1,024 dust vertices, 256 live motes and a packed
start one draw after the motes in Studio. Both producers still upload the entire dynamic
tail when either changes. GPU particle simulation, depth fades and independent per-range
transfers remain open.

### Repeat the range check

This is a diagnostic ribbon, separate from the fire. Use the original
[Night Line stage](../examples/night-line/night-line.stage) with its lighting and emitter.
Replace the camera track in a copy named `crossing.stage` and add the translation as follows.

```text
rig-origin -0.28 2.4 1.65
cut 0 -0.28 2.6 4.65 0 2.4 1.95
move 30 0.85 2.25 4.35 0 2.4 1.95
cut 31 -0.95 2.25 4.35 0 2.4 1.95
move 60 -0.28 2.6 4.65 0 2.4 1.95
move 240 0.75 2.47 4.70 0 2.4 1.95
```

Build the [measurement players](../examples/model-viewer/metrics/CMakeLists.txt)
for Windows and WebGPU with `VIEWER_METRICS=ON` and `RAYSYNAPSE_ROOT` pointing to the checkout.
Use fresh output directories for each run. With `VIEWER_PLAYWRIGHT` pointing to the installed
Playwright module, run the following from the checkout.

```sh
node examples/model-viewer/metrics/runner.mjs --native out/coal-contract/metrics/player --web out/coal-contract/metrics-web/player --pack out/night-line/night-line.pack --stage out/coal-contract/crossing.stage --variants studio --api both --rig out/coal-contract/viewer/tests/ribbon.rig --mode capture --route take --frames 121 --capture-at 0,15,30,45,59,60,61,62,75,90,105,120 --out out/coal-contract/mixed
```

Omit `--rig` and its path for the dust control. For timing, replace everything from
`--mode` onward with `--mode timing --route take --warm 60 --frames 360 --trials 3`
and a fresh `--out` path. Compare the hinge at tick 60, the camera cut at 62 and the
restored pose at 120. Keep exposure, lights and emitter position fixed.

### Measurements on 18 December 2026

The RTX 4090 ran the same 1672 × 941, four-sample Studio take on D3D12 and Chromium
160.0.8195.19 WebGPU with driver 32.0.16.1692. The input SHA-256 prefixes were
`985a05579f25` for the station, `5596ab01657f` for the ribbon and `73fd3aa5a7dc` for the
diagnostic stage. Each variant ran three trials on each API with 60 warmup and 360
measured frames per trial. Timings are for the entire player. The three variants ran in
separate batches. Small differences between batches need an interleaved retest.

| Variant | API | GPU p95 in each trial (ms) | CPU submission p95 in each trial (ms) |
|---|---|---|---|
| Dust and rig | D3D12 | 7.291, 7.223, 6.925 | 1.223, 1.218, 1.153 |
| Dust and rig | WebGPU | 8.061, 8.126, 7.995 | 2.175, 2.230, 2.225 |
| Dust alone | D3D12 | 4.696, 4.840, 4.758 | 0.411, 0.431, 0.471 |
| Dust alone | WebGPU | 5.833, 5.833, 5.833 | 0.655, 0.680, 0.640 |
| Rig without the stage `fx` line | D3D12 | 6.845, 7.007, 6.878 | 1.026, 1.104, 1.148 |
| Rig without the stage `fx` line | WebGPU | 8.126, 7.995, 7.995 | 2.035, 2.065, 2.050 |

With both producers active, the worst GPU p99 was 7.887 ms on D3D12 and 8.389 ms on
WebGPU. CPU submission p99 reached 1.382 and 2.485 ms. Explicit payload reached
403,234,816 and 358,867,612 bytes respectively. Setup took 389–437 ms and 1,034–1,462 ms.
No measured wall interval exceeded 33 ms. The second WebGPU dust-only trial had one
38.775 ms interval at warmup tick 1. Submission measurements exclude presentation pacing.

The lighting pass accounts for most of the extra time. Its p95 stayed under 0.79 ms for
dust alone and reached 3.65 ms with the rig. The [shadow-page cache](../engine/render/shadow-pages.hpp)
conservatively treats a moving opaque caster as touching every page. The actor-only
control retained this cost. The next comparison should measure tighter caster bounds,
including off-camera shadow contacts, before changing that policy.

In the 121-frame capture, dust occupied draw 93 and the six-vertex rig began at draw 94.
Both APIs retained 256 motes through the cut. The twelve sampled frames repeated exactly
on each API. Across APIs the largest frame mean absolute difference was 0.00432 in 8-bit
RGB codes. Of 319 pixels with any channel differing by more than ten codes across the
twelve pairs, 313 also differed by more than ten in the dust-only control. At tick 90,
pixel (926, 428) differed by 118 codes and by 117 with the actor removed. The isolated
differences remain unresolved. These checks cover one diagnostic actor and emitter.
Full particle qualification and independent visual inspection remain open.

## Cost

Reserve particle storage for peak overlap.

## Limits

Measure the effect at its intended screen size and cap particle counts.

[Compiled example](../examples/particle-lab/lab.cpp) · [How this was measured](progress.md)
