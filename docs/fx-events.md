# Bounce particles and trigger bursts

Give [the CPU pool](fx-runtime.md) your triangles, size and colour keys, and a rule for each generation. Use the resulting positions and colours in your own draw code. See [Particle Lab](../examples/particle-lab/lab.cpp) for a complete host with trails.

## Try one impact

Build this as `main.cpp` with the [standalone CMake project](fx-runtime.md#emit-from-a-point-and-a-line). The parent travels two metres in one tick. It should hit triangle 0, bounce and produce two children. Expect one depth 0 radius near 0.0983 and two depth 1 radii of 0.02.

```cpp
#include <engine/render/fx-runtime.hpp>
#include <iostream>

namespace fx = engine::render::fx;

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

## Edit while playing

- **Shape the look.** Give `setCurve` up to 16 keys with strictly increasing times in [0, 1]. Each time is age divided by lifetime. The other fields are radius scale [0, 1024] and linear RGB [0, 65504] with straight alpha [0, 1]. Values blend linearly and hold outside the first and last keys. Calling `appearance(p)` samples the current keys for every generation. The collision radius stays fixed. For independent bursts use `fx::LifetimeCurve curve; curve.set(keys);` and `curve.sample(p.age / p.lifetime, p.radius)`.
- **Replace the surface.** `setCollider` copies two-sided triangles for all particles, including independent bursts. Supply world coordinates within ±1,000,000 m, with twice the triangle area at least 10⁻¹² m². Restitution reverses a fraction of inward speed. Friction removes a fraction of tangential speed on each hit. Both range from 0 to 1 and default to 0.
- **Add a generation.** Append a second `fx::Child` with `.trigger = fx::Trigger::death` to make the first children leave a burst on expiry. Each rule consumes events at its own depth and creates particles at the next depth. Children start at age zero and first move on the next tick. An impact starts them one child radius from the surface. Death starts them at the last live centre. Child velocities use world axes. Set a minimum inward speed in m/s to suppress repeated births at resting contacts.
- **Restart or disable.** `restart(h)` keeps the latest sources, keys and rules while resetting the emitter seed sequence. Particle IDs keep advancing. `setEnabled(h, false)` and drain suppress all births, including children. Explicit `burst(h, count)` requires an enabled emitter, works during pause and returns the count accepted. Use `setCollider({})`, `setCurve(h, {})` and `setChain(h, {})` to disable each option independently. Rejected edits throw `std::invalid_argument` and preserve the previous setting.

## Move a collision mesh

Supply matching triangles at the beginning and end of **each simulation tick**. For a skinned model, sample the skeleton at both times, run `player.skin(vertices)`, transform the positions into world metres and gather the same indexed faces in the same order. Only the application needs the animation module.

```cpp
world.setMovingCollider(before, after, {.restitution = .5f, .friction = .2f});
world.step();
for (const auto& hit : world.events())
    if (hit.trigger == fx::Trigger::impact)
        std::cout << hit.tickFraction << " of a tick, surface speed "
                  << glm::length(hit.surfaceVelocity) << " m/s\n";
```

The world copies both poses. Keep the same vertex order within each triangle. Supply stationary faces in both arrays if you mix moving and fixed surfaces. Invalid endpoints or unequal counts leave the last valid submission intact. The API cannot detect reordered vertices. Reserve the triangle count once, even though each slot stores both poses.

- **Play or pause.** The next step consumes the interval. Pausing the whole world and calling `advance()` leaves the interval pending. If you skip an update after a step, the end pose stays still. Pausing one emitter freezes its particles while the rest of the world advances.
- **Cut or replay.** For a teleport, topology change or fallback, use `world.setCollider(after, response)` to install the new static pose immediately. For replay, repeat each pose pair on its original tick. Restarting one emitter leaves the shared mesh alone. Pass `world.setCollider({})` to remove it.
- **Use the hit.** `tickFraction` runs from 0 to 1 across the whole tick, including repeat bounces. `surfaceVelocity` is the velocity of the material point at contact, interpolated from the three vertices. Bounce, friction and `minImpactSpeed` use the velocity relative to that point. The event preserves the actual impact position. A child born at tick end follows that point to the end pose and offsets along the impact normal.

Run the [two-joint example](../examples/moving-contact/main.cpp) from the renderer root. It uses real skinning on a fast test triangle. Both endpoint poses clear the stationary particle. Expect one impact near 0.33 of a tick with the surface rising near 180 m/s.

```sh
cmake -S examples/moving-contact -B out/moving-contact -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build out/moving-contact
ctest --test-dir out/moving-contact --output-on-failure -V
```

For WebAssembly use an activated Emscripten shell with Node. Prefix the first command with `emcmake` and use `out/moving-contact-web` in all three commands. Both tests run on the CPU without opening a window.

## Catch a rotating tip

A thin part can swing through a particle between two poses. Sample the animation again halfway through the tick. The second test in the [moving contact example](../examples/moving-contact/main.cpp) turns a 10 cm arm through 10 degrees. The endpoint sweep misses a sphere of radius 0.35 mm. With the extra pose, expect a hit around 0.48225 of a tick, within 7 µs of the exact circular path.

~~~cpp
fx::World world({.particles = 32, .events = 64, .triangles = 1, .motionSegments = 2});
world.emit({.radius = .00035f}, {.position = {.10015f, 0, 0}});
world.setSampledCollider(before, middle, after);
world.step();
~~~

Use the **actual** halfway pose. Averaging the endpoint positions reproduces the same straight path. Only the receiver motion subdivides. Forces, particle travel, lifetime, birth and the four-contact limit still use one 60 Hz tick. The event reports the fraction of that full tick and the velocity during the segment that hit. At a shared boundary the incoming hit wins. Child particles follow the contacted material point to the last pose, even if the surface changes direction. Their offset uses the normal at impact.

For finer motion reserve up to 32 segments. Pass a span of triangle spans in time order, including both endpoints. The world copies the input during the call. For example, in the same hinge example, replace the world and collider setup with the following code.

~~~cpp
fx::World world({.particles = 32, .events = 64, .triangles = 1, .motionSegments = 4});
world.emit({.radius = .00035f}, {.position = {.10015f, 0, 0}});
const auto q1 = pose(.25 * tick), q3 = pose(.75 * tick);
const std::array<std::span<const fx::Triangle>, 5> poses{before, q1, middle, q3, after};
world.setSampledCollider(poses, {.restitution = .5f});
world.step();
~~~

The samples must have equal time spacing and identical topology. Submit from two poses up to `motionSegments + 1`. Rejected counts, invalid vertices and degenerate faces leave the last good submission active. To cut or hold the last pose use `setCollider(after)`. To go back to one interval use `setMovingCollider(before, after)`.

The default `motionSegments = 1` reserves no extra buffers. Each extra interval costs one `Triangle` per reserved triangle. Enabling extra intervals also reserves one `glm::vec3` per event, independent of the number of segments. Check `World::requiredBytes` before allocation. Start with two intervals on a small collision proxy and measure skinning, tree construction and queries together. More intervals can still miss a fast turn between samples.

## Check an imported rig

The [optional native probe](../examples/moving-contact/rig.cpp) takes a compiled [animated mesh](../engine/animation/README.md), a zero-based clip index and a zero-based 60 Hz tick. Replace the file and indices below. Pick a tick with strong rotation.

~~~sh
cmake -S examples/moving-contact -B out/rig-contact -G Ninja -DCMAKE_BUILD_TYPE=Release -DMOVING_CONTACT_IMPORT=ON
cmake --build out/rig-contact
out/rig-contact/moving-contact-rig.exe my.rig 0 28
~~~

The probe places a stationary 0.35 mm radius particle half a radius beyond the vertex that bends farthest from its chord at the midpoint. It excludes triangles collapsed at any of 65 sampled poses. Compare first contact across 1, 2, 4, 8, 16 and 32 intervals. It checks exact event replay and compares 32 joined intervals to 32 separate sweeps. The 64-sweep reference measures convergence on the same solver. Use the circular tip test above for an independent timing check. A miss can be real. Inspect the input, neighboring faces and finer samples before choosing a segment count. Limit input to 65,536 triangles and use a native build for this offline study.

## Read the events

Read `world.events()` after each completed tick, before the next step replaces the borrowed span. It lists particles in stable pool order and hits in travel order within each particle. An impact records the surface point, outward normal, triangle index in the supplied array and integrated velocity before response. A death records the last live position and velocity, zero normal and `UINT32_MAX` for the triangle. Explicit removal and restart produce no death events. An owner can already have retired, so check `world.alive(event.owner)` before editing it.

The event seed depends on the spawn seed, ordinal, particle tick and contact number. Child rules mix in their own seed. To replay, use a fresh world and repeat the same edits and bursts on the same ticks. For cross-platform playback, test the target build. Floating-point contact near an edge can differ.

## Size the pool

Both new capacities default to zero. Reserve up to 65,536 triangles and 1,048,576 events per tick. Collision works without an event buffer. Child rules require one. A chain accepts up to eight rules and 1–65,536 children per matching event. Forward-only generations prevent cycles. The pool frees expired particles, accepts child requests, then handles continuous emission. Earlier arrivals take priority.

Check `world.stats()` for cumulative counts. `impacts` and `deaths` count simulation results. `events` still counts spawn batches. `droppedEvents` counts overflow of an enabled queue, including events that could have spawned children. `dropped` counts particle requests that did not fit. Reduce birth counts or increase the relevant capacity. `World::requiredBytes(limits)` includes the collision tree and event queue.

## Where the approximation ends

This experimental CPU path sweeps a sphere along the straight segment between successive 60 Hz positions. It checks faces, finite edges and vertices. The response redirects unused displacement and velocity. After four contacts, a fifth would freeze that particle at its last resolved point with zero velocity and increment `contactClamps`. Check the speed, particle size and narrow gaps if this happens. Use a collision proxy for dense geometry. The tree prunes separated bounds but a sweep can still visit every triangle.

Moving vertices travel on straight lines between poses. A rapidly rotating joint follows a chord here. A full turn between samples can disappear. Use a simple proxy, avoid collapsed faces and keep coordinates close to the effect. Extremely thin, grazing or nearly degenerate contacts can lose precision. This is a one-way particle response. The mesh does not receive forces. Particle pairs, curved particle travel within a tick and persistent resting contacts are outside this model. Start particles clear of surfaces. Initial inward overlap can resolve at time zero. Stationary overlaps are left in place. The [GPU pool](gpu-particles.md) has its own integration path.

## Design and checks

The [CPU tests](../engine/render/fx-runtime-tests.cpp) compare 1,600 high-speed sweeps with independent 2D distances, including duplicate faces, then test parallel motion, repeated hits, capacity, replay and live edits. Run `ctest --test-dir build -R engine-fx-runtime-tests --output-on-failure` after building the engine tests in `build`.

Motion tests include 256 stretching-face crossings at 780 m/s, 128 known contacts on a turning face, 16 narrow translated edge hits, a moving corner, a close miss and two bounces in a moving corridor. Early versions missed a one-micrometre moving face contact and a smaller translated edge contact. The solver now evaluates the distance directly during refinement and uses perpendicular distance for translated edge tests.

The [Unity sweep guide](https://docs.unity3d.com/6000.0/Documentation/Manual/sweep-based-ccd.html) illustrates why a rotating tip can evade a linear test. [Ferguson et al., section 4.3](https://cims.nyu.edu/gcl/papers/2021-RigidIPC.pdf#page=6) bound rigid trajectory error and subdivide adaptively. Our caller can supply arbitrary deformation, so the renderer only knows the sampled positions. One tree encloses every pose. The search walks equal intervals in time order and stops at the first contact. The CPU controls check boundary hits, late invalid inputs, response across a speed change, motion reversal before birth and a known contact inside each of 32 intervals.

Translation uses the surface frame. For [deforming faces](../engine/render/fx-moving.hpp), vertex, edge and face contacts give equations of degree 2, 4 and 6. The solver separates roots at stationary points and bisects each bracket at most 56 times. It checks the nearest finite feature and accepts inward motion. [Wang et al.](https://cims.nyu.edu/gcl/papers/2021-CCD.pdf) describe the higher-order equations and their numerical limits. [Li et al.](https://ipc-sim.github.io/C-IPC/file/paper.pdf) describe a conservative alternative based on distance and displacement bounds. The current solver has no formal guarantee against missed contacts. [Bullet](https://github.com/bulletphysics/bullet3/blob/master/src/BulletCollision/NarrowPhaseCollision/btContinuousConvexCollision.cpp) illustrates relative motion for rigid shapes. [Blender](https://github.com/blender/blender/blob/main/source/blender/blenkernel/intern/collision.cc) interpolates contact velocity over a moving triangle.

- [Fauerby’s swept sphere study](https://peroxide.dk/papers/collision/collision.pdf) and [Eberly’s moving sphere and triangle analysis](https://www.geometrictools.com/Documentation/IntersectionMovingSphereTriangle.pdf) motivate separate face, segment and corner tests. [Babylon.js](https://github.com/BabylonJS/Babylon.js/blob/master/packages/dev/core/src/Collisions/collider.ts) uses quadratic feature tests. [PhysX 4.1](https://github.com/NVIDIAGameWorks/PhysX/blob/4.1/physx/source/geomutils/src/sweep/GuSweepSphereTriangle.cpp) considers alignment for nearly equal hits. Here exact ties prefer the earlier input triangle.
- [Reeves on particle hierarchies](https://graphics.cs.cmu.edu/courses/15-869-F07/Papers/Reeves-1983-PSA.pdf) and [Krajcevski and Reppy on particle rules](https://people.cs.uchicago.edu/~jhr/papers/2011/padl-particles.pdf) inform the separation of birth, simulation and presentation. [Unity](https://docs.unity3d.com/6000.0/Documentation/Manual/PartSysSubEmitModule.html) and [Godot](https://docs.godotengine.org/en/stable/classes/class_particleprocessmaterial.html) both expose collision and death triggers. RaySynapse limits automatic links to a chain so storage and replay order stay predictable.

## Cost

Capacity determines how many simultaneous events can survive.

## Limits

Bound event counts and reset emitters after a scene change.

[Compiled example](../examples/particle-lab/lab.cpp) · [How this was measured](progress.md)
