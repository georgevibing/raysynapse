# Simulate particles in C++

Spawn particles from emitters on the CPU with [fx::World](../raysynapse/render/fx-runtime.hpp), steer them with wind and controls, and replay a fixed sequence. You draw them with your own shapes and materials. Add bounces and bursts with [Contacts and events](fx-events.md). For particles on the GPU, use [Managed particles](particle-batch.md).

## Use it

The API needs C++23 and GLM. Try it in the [interactive editor](../examples/particle-lab/README.md). For stateless geometry at an absolute time, see [decals and billboards](fx.md). Use [ribbons](trails.md) to draw paths.

### Emit from a point and a line

Save this as `main.cpp`. One emitter alternates between two sources. Each particle lives for one second. Drag lets the wind carry both streams to the right.

```cpp
#include <raysynapse/render/fx-runtime.hpp>
#include <iostream>

namespace fx = raysynapse::render::fx;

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

Already linking `RaySynapse::render`? Build and run your program. For a standalone test, copy the [raysynapse directory](../raysynapse/README.md) beside `main.cpp` as `raysynapse/` and add this `CMakeLists.txt` next to it.

```cmake
cmake_minimum_required(VERSION 3.28)
project(ParticleDemo LANGUAGES CXX)
add_subdirectory(raysynapse)
add_executable(particles main.cpp)
target_link_libraries(particles PRIVATE RaySynapse::render)
```

Build with CMake 3.28+ and Ninja. The first configure downloads GLM.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/particles
```

On Windows use a Visual Studio developer shell and run `./build/particles.exe`. Expect `24 live`, then `0 live`. The program runs on the CPU and opens no window.

### Drive a frame

1. **Set controls before the next tick.** `world.setEnabled(h, false)` stops new births while existing particles keep moving. Resume with `true`. `world.attach(h, sources)` moves only future births.
2. **Advance once per 1/60 s** of simulation time with `world.advance()`, and keep the remainder in the host. `world.pause(true)` pauses everything and `world.step()` forces one tick. `world.pause(h, true)` freezes one emitter and its particles, even during a step.
3. **Draw.** `world.particles()` lists every live particle. Use `p.owner` to choose its look and `p.interpolate(alpha)` for its position, where `alpha` is the fractional tick in [0, 1]. Draw each view from the same state. Consume borrowed spans before modifying the pool. `world.inspect(h)` reports an emitter's sources, seed, local tick, wind and playback state.

### Choose a source and motion

Pass 1 to 16 sources in world metres. The world copies them and cycles through them in order. `fx::Source::point(p)` emits exactly at `p`. `fx::Source::segment(a, b)` samples the line between the endpoints. A positive third argument samples the side of a cylinder of that radius. Set `emitter.particle` before calling `play`. By default the CPU integrates motion without collisions.

| Setting | Unit | Range | Default |
| --- | --- | --- | --- |
| `Emitter::particlesPerSecond` | 1/s | 0 to 65,536 | 1 |
| `ParticleSpec::velocityMin`, `velocityMax` | m/s per axis | ±1,000 | 0 |
| `ParticleSpec::acceleration` | m/s² per axis | ±1,000 | 0 |
| `ParticleSpec::drag` | 1/s, relative to the wind. Zero ignores wind | 0 to 1,000 | 0 |
| `ParticleSpec::minLifetime`, `maxLifetime` | s | above 0, up to 3,600 | 1 |
| `ParticleSpec::radius` | m | above 0, up to 100 | 0.5 |
| `setWind` | m/s per axis | ±100 | |
| Positions | m | ±1,000,000 | |
| Cylinder | m | radius above 0, up to 100. Endpoints at least 0.00001 apart | |

For a one-time burst use `world.emit(emitter.particle, {.position = {2, 0, 0}, .count = 8})`. Pass a span of `fx::Burst` for several bursts, each with its own wind and seed. The return value counts accepted particles. Bursts have no emitter owner.

### Restart or remove an emitter

- **Restart.** `world.restart(h)` removes that emitter's particles and resets its clock, seed sequence, wind and enabled state. It keeps the latest sources. The global clock and particle IDs keep advancing.
- **Drain.** `fx::Stop::Drain` releases an emitter pause, stops spawning and retires the handle after the last particle expires. An empty emitter retires on the next tick. Before retirement, restart to resume emission.
- **Kill.** `world.stop(h, fx::Stop::Kill)` removes that emitter and its particles at once. Independent bursts survive.

Keep handles in their original world and check `world.alive(h)` before reusing one.

### Replay

Start a fresh world with the same initial sources. `world.replayTo(target, cues, apply)` visits ordered cues with unsigned `tick` fields, including those at the target. Supply a callback taking the world and one cue. Apply edits there and leave stepping to the replay. To seek backwards, rebuild from zero. Repeats are exact within one build. Different floating-point implementations may vary.

<a id="repeat-the-range-check"></a>
### Draw beside a skinned rig

CPU particles and a skinned model can share one dynamic upload, as in the [model viewer](../examples/model-viewer/README.md). Prepare [SceneEffects](../examples/model-viewer/scene-fx.hpp) before appending the actor. Pass `{.prefix = dust.range()}` to [ClipPlayer::attachRig](../examples/model-viewer/clip-player.hpp), so the shared upload starts at the dust.

- **Motion packing.** Only the final opaque rig can pack previous positions into RGBA. `gpu::Effects::firstPackedDraw` chooses the first packed draw with `packedMotion` enabled. Leaving it at `UINT32_MAX` keeps whole-tail packing. Compute bend requires the whole tail.
- **Detach.** `player.detach(scene)` hides the actor and restores its vertex colours without moving the dust. Rebuild the scene and device to change topology or reclaim the reserved span.

## Cost

- **Memory.** The default pool holds 16 emitters and 4,096 particles. `fx::World::requiredBytes(limits)` estimates storage before you allocate. `world.stats().reservedBytes` counts vector payload, without allocator overhead.
- **Work.** Everything runs on the CPU, one tick per 1/60 s. Reserve storage for peak overlap.
- **Uploads.** Beside a skinned rig, both producers upload the entire dynamic tail when either changes.

## Limits

- **Experimental.** Your application chooses the shapes, materials and draw calls.
- **Pool size.** Pass `fx::Limits{.particles = 8192, .emitters = 32}` to the world constructor. The maxima are 1,048,576 particles and 1,024 emitters. Zero disables a pool. Measure the effect at its intended screen size and cap particle counts.
- **No GPU simulation here.** Use [Managed particles](particle-batch.md). [The Last Coal](../examples/last-coal/README.md) runs its particles on the GPU and creates no CPU world. Its [scene code](../examples/last-coal/scene.hpp) shows how a host supplies burn and cooling controls.
- **Beside a skinned rig** there are no depth fades and no independent per-range transfers.

## When it fails

- **A call throws `std::invalid_argument`.** Invalid controls, stale handles and exhausted emitter slots throw, and the message names the input, for example `fx.particlesPerSecond must be in [0,65536]` or `fx.limits.emitters exhausted, kill an emitter or increase the limit`. Correct it or release a slot.
- **Bursts go missing.** An invalid burst batch fails as a whole. Valid bursts fill free slots in order. Check cumulative `emitted` and `dropped` alongside `live`. Dropped particles still consume IDs and advance source selection.
- **Inspect an emitter.** After a [core build](build.md#run-the-portable-no-gpu-check), run the [CPU test](../raysynapse/render/fx-runtime-tests.cpp) with `./out/core/raysynapse/raysynapse-fx-runtime-tests --inspect 60`. Expect wind [1.4, 0, 0] m/s. At tick 72 the wind reverses and at 96 spawning stops. It accepts integer ticks 0 to 3,600. Invalid usage exits 2.
- **Code from runtime version 1.** Replace the old fire preset with an `fx::Emitter` and explicit sources, and set the particle parameters and rate yourself. Replace the old wind and fuel setters with `setWind` and `setEnabled`. Rename the effect capacity to `limits.emitters`. Derive any colour or brightness curve from age and lifetime.
- **Turn it off.** `world.setEnabled(h, false)` stops births, `fx::Stop::Drain` lets particles finish and `fx::Stop::Kill` removes them at once.

[Compiled example](../examples/particle-lab/lab.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#emitters)
