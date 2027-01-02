# Bounce particles and trigger bursts

Give the [CPU particle world](fx-runtime.md) your triangles, still or animated, and its particles bounce off them. Each hit or expiry can spawn a burst of children, and size and colour can follow age. On the GPU, [Managed particles](particle-batch.md) has its own contacts and children.

## Use it

[Particle Lab](../examples/particle-lab/lab.cpp) is a complete host with trails.

### Try one impact

Build this as `main.cpp` with the [standalone CMake project](fx-runtime.md#emit-from-a-point-and-a-line). The parent travels two metres in one tick. It should hit triangle 0, bounce and produce two children. Expect one depth 0 radius near 0.0983 and two depth 1 radii of 0.02.

```cpp
#include <raysynapse/render/fx-runtime.hpp>
#include <iostream>

namespace fx = raysynapse::render::fx;

int main() {
    fx::World world({.particles = 32, .emitters = 1, .events = 16, .triangles = 1});
    const fx::Triangle mesh[] = {{{-2, 0, -2}, {2, 0, -2}, {0, 0, 2}}};
    world.setCollider(mesh, {.restitution = .5f, .friction = .2f});

    const fx::Source points[] = {fx::Source::point({0, 1, 0})};
    fx::Emitter emitter;
    emitter.particlesPerSecond = 0;
    emitter.particle.radius = .1f;
    emitter.particle.velocityMin = emitter.particle.velocityMax = {0, -120, 0};
    const auto h = world.play(emitter, {.source = points, .seed = 42});

    const fx::Child children[] = {{
        .trigger = fx::Trigger::impact,
        .particle = {.velocityMin = {-1, 1, -1}, .velocityMax = {1, 2, 1}, .radius = .02f},
        .count = 2,
        .seed = 7,
        .minImpactSpeed = 1,
    }};
    world.setChain(h, children);
    const fx::LifetimeKey keys[] = {
        {0, 1, {1, 1, 1, 1}},
        {1, 0, {1, .3f, .1f, 0}},
    };
    world.setCurve(h, keys);
    world.burst(h, 1);
    world.step();

    for (const auto& event : world.events())
        if (event.trigger == fx::Trigger::impact)
            std::cout << "hit triangle " << event.triangle << '\n';
    for (const auto& p : world.particles()) {
        const auto look = world.appearance(p);
        std::cout << "depth " << p.depth << " radius " << look.radius << '\n';
    }
}
```

| Setting | Meaning | Range | Default |
| --- | --- | --- | --- |
| `Limits::events` | Events stored per tick. Child rules need it, collision does not | 0 to 1,048,576 | 0 |
| `Limits::triangles` | Collision triangles | 0 to 65,536 | 0 |
| `Limits::motionSegments` | Equal intervals a moving collider can have per tick | 1 to 32 | 1 |
| `restitution` | Fraction of inward speed reversed | 0 to 1 | 0 |
| `friction` | Fraction of tangential speed removed on each hit | 0 to 1 | 0 |
| `Child::count` | Children per matching event | 1 to 65,536 | |
| `Child::minImpactSpeed` | Least inward speed that spawns, m/s | 0 or more | |
| `setCurve` keys | Time is age divided by lifetime, strictly increasing | Up to 16, time 0 to 1 | |
| Key radius scale | Multiplies the particle radius for drawing | 0 to 1024 | |
| Key colour | Linear RGB with straight alpha | RGB 0 to 65504, alpha 0 to 1 | |

### Edit while playing

- **Shape the look.** `setCurve` keys blend linearly and hold outside the first and last key. `appearance(p)` samples the current keys for every generation. The collision radius stays fixed. For independent bursts use `fx::LifetimeCurve curve; curve.set(keys);` and `curve.sample(p.age / p.lifetime, p.radius)`.
- **Replace the surface.** `setCollider` copies two-sided triangles for all particles, including independent bursts. Supply world coordinates within ±1,000,000 m, with twice the triangle area at least 10⁻¹² m².
- **Add a generation.** Append a second `fx::Child` with `.trigger = fx::Trigger::death` to make the first children burst on expiry. A chain takes up to eight rules, each feeding the next depth. Children start at age zero and move from the next tick. An impact starts them one child radius from the surface, a death at the last live centre. Child velocities use world axes. A minimum inward speed stops repeated births at resting contacts.
- **Restart or disable.** `restart(h)` keeps the latest sources, keys and rules and resets the emitter seed sequence. `setEnabled(h, false)` and drain suppress all births, including children. `burst(h, count)` needs an enabled emitter, works during pause and returns the count accepted.

### Move a collision mesh

Supply matching triangles at the beginning and end of **each simulation tick**. For a skinned model, sample the skeleton at both times, run `player.skin(vertices)`, transform the positions into world metres and gather the same indexed faces in the same order.

```cpp
world.setMovingCollider(before, after, {.restitution = .5f, .friction = .2f});
world.step();
for (const auto& hit : world.events())
    if (hit.trigger == fx::Trigger::impact)
        std::cout << hit.tickFraction << " of a tick, surface speed "
                  << glm::length(hit.surfaceVelocity) << " m/s\n";
```

The world copies both poses. Keep the same vertex order within each triangle. If you mix moving and fixed surfaces, supply the fixed faces in both arrays.

- **Play or pause.** The next step consumes the interval. A paused world leaves it pending. If you skip an update after a step, the end pose stays still. Pausing one emitter freezes only its particles.
- **Cut or replay.** For a teleport, topology change or fallback, `world.setCollider(after, response)` installs a static pose at once. For replay, repeat each pose pair on its original tick.
- **Use the hit.** `tickFraction` runs from 0 to 1 across the whole tick. `surfaceVelocity` is the velocity of the material point at contact. Bounce, friction and `minImpactSpeed` use the velocity relative to that point. A child born at tick end follows that point to the end pose.

To try it, run the [two-joint example](../examples/moving-contact/main.cpp) from the renderer root. It uses real skinning on a fast test triangle. Expect one impact near 0.33 of a tick with the surface rising near 180 m/s.

```sh
cmake -S examples/moving-contact -B out/moving-contact -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/moving-contact
ctest --test-dir out/moving-contact --output-on-failure -V
```

For WebAssembly use an activated Emscripten shell with Node. Prefix the first command with `emcmake` and use `out/moving-contact-web` in all three commands. Both tests run on the CPU without opening a window.

### Catch a rotating tip

A thin part can swing through a particle between two poses, so sample the animation again halfway through the tick. In the [moving contact example](../examples/moving-contact/main.cpp) a 10 cm arm turns through 10 degrees past a 0.35 mm sphere. The endpoint sweep misses. With the extra pose, expect a hit around 0.48225 of a tick.

```cpp
fx::World world({.particles = 32, .events = 64, .triangles = 1, .motionSegments = 2});
world.emit({.radius = .00035f}, {.position = {.10015f, 0, 0}});
world.setSampledCollider(before, middle, after);
world.step();
```

Use the **actual** halfway pose: averaging the endpoints gives the same straight path. Only the receiver motion subdivides. Particle travel, forces, lifetime, birth and the contact limit still use one 60 Hz tick. The event reports the fraction of the full tick.

For finer motion reserve up to 32 segments and pass the poses in time order, including both endpoints. In the hinge example, replace the world and collider setup with this:

```cpp
fx::World world({.particles = 32, .events = 64, .triangles = 1, .motionSegments = 4});
world.emit({.radius = .00035f}, {.position = {.10015f, 0, 0}});
const auto q1 = pose(.25 * tick), q3 = pose(.75 * tick);
const std::array<std::span<const fx::Triangle>, 5> poses{before, q1, middle, q3, after};
world.setSampledCollider(poses, {.restitution = .5f});
world.step();
```

The samples need equal time spacing and identical topology, from two poses up to `motionSegments + 1`. To cut or hold the last pose use `setCollider(after)`. To go back to one interval use `setMovingCollider(before, after)`. Start with two intervals on a small collision proxy.

### Check an imported rig

The [optional native probe](../examples/moving-contact/rig.cpp) takes a compiled [animated mesh](../raysynapse/animation/README.md), a zero-based clip index and a zero-based 60 Hz tick. It compares first contact across 1 to 32 intervals so you can choose a segment count. Replace the file and indices below, and pick a tick with strong rotation.

```sh
cmake -S examples/moving-contact -B out/rig-contact -G Ninja -DCMAKE_BUILD_TYPE=Release -DMOVING_CONTACT_IMPORT=ON
cmake --build out/rig-contact
out/rig-contact/moving-contact-rig.exe my.rig 0 28
```

A miss can be real. Inspect the input, neighbouring faces and finer samples before choosing a segment count.

### Read the events

Read `world.events()` after each completed tick, before the next step replaces the borrowed span. It lists particles in stable pool order and hits in travel order within each particle.

- **An impact** records the surface point, outward normal, triangle index in the supplied array and the velocity before response.
- **A death** records the last live position and velocity, zero normal and `UINT32_MAX` for the triangle. Explicit removal and restart produce no death events.
- **The owner** may already have retired. Check `world.alive(event.owner)` before editing it.

To replay, use a fresh world and repeat the same edits and bursts on the same ticks.

## Cost

- **Memory.** `World::requiredBytes(limits)` includes the collision tree and event queue. Check it before allocation. Reserve the triangle count once, even though each slot stores both poses.
- **Extra intervals.** The default `motionSegments = 1` reserves no extra buffers. Each extra interval costs one `Triangle` per reserved triangle. Any value above one also reserves one `glm::vec3` per event.
- **Queries.** The tree prunes separated bounds, but a sweep can still visit every triangle. Use a collision proxy for dense geometry. Measure skinning, tree construction and queries together.

## Limits

- **Experimental, on the CPU.** A sphere sweeps the straight segment between successive 60 Hz positions against faces, finite edges and vertices. The [GPU pool](gpu-particles.md) has its own integration path.
- **Four contacts per tick.** A fifth freezes that particle at its last resolved point with zero velocity.
- **Moving vertices travel on straight lines** between poses. A rapidly rotating joint follows a chord, and a full turn between samples can disappear. More intervals can still miss a fast turn between samples.
- **One-way response.** The mesh receives no forces. Particle pairs, curved travel within a tick and persistent resting contacts are outside this model.
- **Start particles clear of surfaces.** Initial inward overlap can resolve at time zero. Stationary overlaps are left in place.
- **Precision.** Thin, grazing or nearly degenerate contacts can lose precision. Keep coordinates close to the effect and avoid collapsed faces. Contact near an edge can differ between platforms, so test replay on the target build.
- **Forward chains.** Generations only go forward, so chains cannot cycle. Child requests come before continuous emission.
- **The rig probe** takes up to 65,536 triangles and needs a native build.

## When it fails

- **An edit is rejected.** Rejected edits throw `std::invalid_argument` and keep the previous setting, for example `fx.setChain requires nonzero fx.limits.events` or `fx.limits.triangles exhausted, increase the world limit`. Invalid endpoints, unequal counts or degenerate faces leave the last valid collider in place. The API cannot detect reordered vertices.
- **Particles freeze against a surface.** `world.stats().contactClamps` counts them. Check the speed, particle size and narrow gaps, or use a collision proxy.
- **Children are missing.** In `world.stats()`, `droppedEvents` counts events lost to a full queue and `dropped` counts particle requests that did not fit. Reduce birth counts or increase the relevant capacity.
- **A turning part misses a particle.** Add a halfway pose, as in [Catch a rotating tip](#catch-a-rotating-tip).
- **Turn it off.** `setCollider({})`, `setCurve(h, {})` and `setChain(h, {})` disable each option on its own.

[Compiled example](../examples/particle-lab/lab.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#contacts-and-events)
