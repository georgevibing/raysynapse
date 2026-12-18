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

## Read the events

Read `world.events()` after each completed tick, before the next step replaces the borrowed span. It lists particles in stable pool order and hits in travel order within each particle. An impact records the surface point, outward normal, triangle index in the supplied array and integrated velocity before response. A death records the last live position and velocity, zero normal and `UINT32_MAX` for the triangle. Explicit removal and restart produce no death events. An owner can already have retired, so check `world.alive(event.owner)` before editing it.

The event seed depends on the spawn seed, ordinal, particle tick and contact number. Child rules mix in their own seed. To replay, use a fresh world and repeat the same edits and bursts on the same ticks. For cross-platform playback, test the target build. Floating-point contact near an edge can differ.

## Size the pool

Both new capacities default to zero. Reserve up to 65,536 triangles and 1,048,576 events per tick. Collision works without an event buffer. Child rules require one. A chain accepts up to eight rules and 1–65,536 children per matching event. Forward-only generations prevent cycles. The pool frees expired particles, accepts child requests, then handles continuous emission. Earlier arrivals take priority.

Check `world.stats()` for cumulative counts. `impacts` and `deaths` count simulation results. `events` still counts spawn batches. `droppedEvents` counts overflow of an enabled queue, including events that could have spawned children. `dropped` counts particle requests that did not fit. Reduce birth counts or increase the relevant capacity. `World::requiredBytes(limits)` includes the collision tree and event queue.

## Where the approximation ends

This experimental CPU path sweeps a sphere along the straight segment between successive 60 Hz positions. It checks faces, finite edges and vertices. The response redirects unused displacement and velocity. After four contacts, a fifth would freeze that particle at its last resolved point with zero velocity and increment `contactClamps`. Check the speed, particle size and narrow gaps if this happens. Use a collision proxy for dense geometry. The tree prunes separated bounds but a sweep can still visit every triangle.

A mesh replacement takes effect on the next tick. Motion between mesh revisions, particle pairs, curved travel within a tick and persistent resting manifolds are outside this model. Start particles clear of surfaces. Initial inward overlap can resolve at time zero. Stationary overlaps are left in place. The [GPU pool](gpu-particles.md) has its own integration path.

## Design and checks

The [CPU tests](../engine/render/fx-runtime-tests.cpp) compare 1,600 high-speed sweeps with independent 2D distances, including duplicate faces, then test parallel motion, repeated hits, capacity, replay and live edits. Run `ctest --test-dir build -R engine-fx-runtime-tests --output-on-failure` after building the engine tests in `build`.

- [Fauerby’s swept sphere study](https://peroxide.dk/papers/collision/collision.pdf) and [Eberly’s moving sphere and triangle analysis](https://www.geometrictools.com/Documentation/IntersectionMovingSphereTriangle.pdf) motivate separate face, segment and corner tests. [Babylon.js](https://github.com/BabylonJS/Babylon.js/blob/master/packages/dev/core/src/Collisions/collider.ts) uses quadratic feature tests. [PhysX 4.1](https://github.com/NVIDIAGameWorks/PhysX/blob/4.1/physx/source/geomutils/src/sweep/GuSweepSphereTriangle.cpp) considers alignment for nearly equal hits. Here exact ties prefer the earlier input triangle.
- [Reeves on particle hierarchies](https://graphics.cs.cmu.edu/courses/15-869-F07/Papers/Reeves-1983-PSA.pdf) and [Krajcevski and Reppy on particle rules](https://people.cs.uchicago.edu/~jhr/papers/2011/padl-particles.pdf) inform the separation of birth, simulation and presentation. [Unity](https://docs.unity3d.com/6000.0/Documentation/Manual/PartSysSubEmitModule.html) and [Godot](https://docs.godotengine.org/en/stable/classes/class_particleprocessmaterial.html) both expose collision and death triggers. RaySynapse limits automatic links to a chain so storage and replay order stay predictable.
