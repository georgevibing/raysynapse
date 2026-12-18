# Control effects from C++

[fx-runtime.hpp](../engine/render/fx-runtime.hpp) adds an experimental CPU simulation to
[engine::render](../engine/README.md). It requires C++23 and GLM. Keep the existing
[decal and billboard API](fx.md) for stateless sampling at absolute times.

## Start a fire and turn the wind

The two log segments below are in world metres with +Y up. Each has two end centres and one
radius. The world copies the segments at ignition. A draw can read the same state from several
cameras without ticking the simulation again.

```cpp
#include <engine/render/fx-runtime.hpp>

namespace fx = engine::render::fx;

int main() {
    const fx::Log logs[] = {
        {{-.20f, .12f, -.06f}, {.20f, .14f, -.03f}, .05f},
        {{-.06f, .21f, -.16f}, {.02f, .23f, .18f}, .04f},
    };
    fx::World world;
    auto fire = world.play(fx::presets::woodFire(), {.source = logs, .seed = 42});
    world.emit(fx::presets::sparks(), {.position = logs[0].a, .count = 8});
    world.set(fire, fx::woodFire::wind, {1.4f, 0, 0});
    for (unsigned i = 0; i < fx::ticksPerSecond; ++i)
        world.advance();
    world.stop(fire, fx::Stop::Drain);
    while (world.alive(fire))
        world.advance();
}
```

The preset starts lit, emits twelve sparks per second and supplies normalized heat and smoke
controls. It models flight under vertical acceleration and linear drag relative to moving air.
The host provides drawing, lighting and any volumetric simulation. The envelopes represent
control signals. They do not predict a real log's burn rate. The CPU sparks have no collisions.

## Drive a frame

1. Apply controls at the current integer tick. Use `world.set(fire, fx::woodFire::fuel, false)` to
   suspend births while keeping the handle. Turn fuel back on to resume. Set wind in m/s.
   To follow a moving attachment, pass updated world segments to `world.attach(fire, logs)`.
   A teleport moves future births. Airborne sparks retain their world positions.
2. Call `world.advance()` once per 1/60 s of simulation time. Accumulate any remainder in the
   host. `world.pause(true)` holds all effects. `world.step()` forces one tick while globally
   paused. `world.pause(fire, true)` independently freezes the source and its particles.
3. Use `world.inspect(fire)` for the source, seed, local tick, wind, wind unit, fuel, pause,
   drain, heat and smoke. Read `world.particles()` for the combined stream. Interpolate each
   position with `p.interpolate(alpha)` from the previous to the current tick, using the same
   fractional remainder for every view. Consume borrowed spans before the next mutation.

With the default preset, fuel cutoff lowers heat to zero over 30 ticks and smoke over the
following 150. Draining releases a local pause and retires the handle when both envelopes and
its sparks have expired. Restart before retirement with `world.restart(fire)` to restore the
original seed, fuel and wind on the current attachment. The global clock and IDs keep advancing.
`world.stop(fire, fx::Stop::Kill)` removes just that fire and its sparks immediately. Separate
bursts have their own wind and lifetime. Keep handles within their originating world. A stale
generation fails validation even after its slot is reused.

## Size, diagnose and replay

- Inspect `fx::World::requiredBytes(limits)` before construction. The default pool reserves
  16 fire slots and 4,096 particles. Maximum capacities are 1,024 and 1,048,576 respectively.
  Zero disables a pool. `world.stats().reservedBytes` counts reserved vector payload, excluding
  allocator overhead and any device work. Destroy the world to release it.
- Supply 1–16 nondegenerate segments. Coordinates must be within ±1,000,000 m, radii in
  (0, 100] m and wind components within ±100 m/s. Adjust a copy of the preset before playing
  it. Invalid controls and exhausted fire slots throw `std::invalid_argument`.
- Use `world.emit(recipe, std::span<const fx::Burst>{bursts})` for several bursts. Invalid
  inputs reject the whole batch. Valid requests fill free slots in caller order and return
  the number accepted. Check cumulative `emitted` and `dropped` alongside `live`. Dropped
  requests still consume particle IDs. Seed each burst separately for distinct trajectories.
- Use a fresh world and play the same initial sources. `world.replayTo(target, cues, apply)`
  visits ordered cues with unsigned `tick` fields, including those at the target. Supply a
  callback taking the world and one cue. Apply edits there and leave stepping to the replay.
  To seek backwards, reconstruct from zero. Expect exact repeats within one build. Different
  floating-point implementations can differ slightly.

Run the [CPU test](../engine/render/fx-runtime-tests.cpp) without arguments for validation.
In a native [Last Coal build](../examples/last-coal/CMakeLists.txt), run
`fx-runtime-tests --inspect 60` for a JSON record. The two-log test applies a gust at tick
45, reverses at 72 and cuts fuel at 96. At 60 expect wind [1.4, 0, 0] m/s. At 126 expect
zero heat and residual smoke. At 276 both envelopes reach zero. GPU time is unavailable
and reported as null. The command accepts integer ticks 0–3,600. Invalid usage exits 2.

## Combine the viewer's dust with a rig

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
Full particle qualification and independent visual review remain open.
