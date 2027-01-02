# Bodies that fall and collide

Crates fall, stacks stand, doors swing and nothing goes through a wall, however fast it is. Shapes come from the models and levels you already load. The same run gives the same result on Windows and in the browser. The module is optional. A game that does not link it pays nothing, and you can use another physics library.

## Use it

Link the module in the `CMakeLists.txt` of your game:

```cmake
set(RAYSYNAPSE_BUILD_PHYSICS ON)          # Before adding the engine
target_link_libraries(game PRIVATE RaySynapse::physics)
```

Make a world, add bodies and move it once a frame:

```cpp
#include <raysynapse/physics/stage.hpp>
using namespace raysynapse::physics;

World world;
Props props(world, stage);

world.add(box({40, 1, 40}), {.at = {0, -.5f, 0}, .motion = Motion::still}); // The floor.
props.add(stage.spawn(crate, at), {.mass = 20});                            // An object and its body.

world.update(seconds);
props.show(); // Moves the objects whose bodies moved.
```

`Props` makes the shape from the model: a hull for what falls and all triangles for what stands. Units are metres, kilograms, seconds and radians. Without a stage, include `physics.hpp` and draw at `world.where(body)`.

The world moves in equal steps, 60 a second. `where` gives a smooth place between two of them, so 144 frames a second look like 144.

### Choose a shape

`props.add(object, shape, settings)` takes a shape of your own:

| Shape | For |
|---|---|
| `ball`, `box`, `capsule`, `cylinder` | Anything you can. They are the fastest |
| `hull(points)` | Crates, stones and props. It wraps them without dents, with up to 256 corners |
| `compound({...})` | A table: a box on four boxes |
| `mesh(points, indices)` | Walls, stairs and streets. Every triangle counts, and it never falls |
| `heights(ground)` | The ground that [terrain](terrain.md) draws |

`hull`, `mesh` and `box` also take an `raysynapse::render::Scene`, or `trianglesOf(stage, model)`. A shape is cheap to copy. Make it once and give it to a thousand bodies.

### Choose how a body moves

`Motion::still` never moves. `Motion::moving` falls and is pushed. `Motion::driven` goes where you say with `world.drive(lift, pose)`, and carries or pushes what is in its way. Call `drive` rather than `place` for doors and lifts. `place` puts a body somewhere at once.

Kick a body with `push`, pull it with `force` during a step, and throw everything around with `blast`.

### Make a level solid

```cpp
LevelBodies solid(level.file(), world);
solid.make();
solid.add(world);
solid.follow(props, level, world);
```

Each model of the level becomes a mesh. Custom properties in Blender say what differs:

| Property | Value |
|---|---|
| `collider` | `mesh`, `hull`, `box`, `cylinder` or `none` |
| `mass` | Kilograms. The object falls |
| `driven` | `true` for a door or a lift that the game moves |
| `trigger` | `true`, or a name of yours. It tells who is inside and stops nobody. An empty becomes a box of its size |
| `material`, `layer` | A name from `Settings` |

`solid.body(node)` gives the body of a node, and its `tag` is the number of the node.

### Load it while the game plays

`make` can run on another thread, or once a frame with a number of models. `add` and `remove` take a number of bodies for one frame:

```cpp
if (solid.make(1)) // One model a frame.
    loaded = solid.add(world, 200);
```

### Say what touches what

```cpp
enum class On { world, player, debris };
enum class Of { stone, wood };
World world({.materials = {{.id = Of::stone, .name = "stone"},
                           {.id = Of::wood, .name = "wood", .friction = .5f, .density = 600}},
             .layers = {{.id = On::world, .name = "world"}, {.id = On::player, .name = "player"},
                        {.id = On::debris, .name = "debris", .ignores = {On::player}}}});
```

Give a body its `layer` and `material`. Without a `mass` it weighs what its volume and material say.

### Hear what happened

After `update`, read what began, hit and ended:

```cpp
for (const auto& hit : world.contacts())
    if (hit.type != Contact::Type::ended && hit.speed > 1)
        play(sound(hit.materialA, hit.materialB), hit.at, hit.impulse);
for (const auto& visit : world.visits())
    if (visit.trigger == exit && visit.entered) win();
```

A pair that touches already reports a `hit` when it meets faster than `Settings::hitSpeed`, 1 m/s by default. [A recipe](recipes/drop-and-hear.md) plays the right sound for each pair.

### Ask about the world

| Call | Answer |
|---|---|
| `ray(from, way)` | The first thing on the way: body, place, normal and material |
| `through(from, way)` | Everything on the way |
| `sweep(shape, pose, way)` | The same with a thick shape |
| `overlap(shape, pose)` | Who is there |

A `Filter` picks layers and leaves out the one who asks. Questions can come from any thread. They suit [cameras](game-cameras.md#stay-out-of-walls) and [sounds behind walls](sound-rooms.md).

### Join bodies

```cpp
const auto door = world.join(panel, frame, Hinge{.at = edge, .lowest = 0, .highest = 1.6f});
world.motor(door, 1, 50);                                   // Radians a second, newton metres.
world.join(sign, wall, Weld{}, {.force = 2000});            // Breaks above 2000 newtons.
```

There are `Weld`, `Pin`, `Hinge`, `Slider`, `Rope` and `Limb`. `motor` moves one, `aim` holds it at a value like a spring, and `world.broken()` lists those that broke.

### See it

Draw the world into the [shapes of your frame](debug-draw.md), over the picture:

```cpp
world.watch(true, true); // Once. Keeps the contacts and the questions.
world.draw(draws, {.eye = camera.eye});
```

| You see | Meaning |
|---|---|
| Grey, yellow, blue, purple, green | A body that stands, moves, rests, is driven, or is a trigger. `paint` colours by layer or material |
| Violet lines, a pale blue range | A joint and how far it lets go. It turns red before it breaks |
| Orange arrows | Where bodies touch |
| Red and pale blue ways | What `ray`, `through`, `sweep` and `overlap` asked since the last picture. Red ones hit |

`centres`, `speeds` and `bounds` add more. Set `chosen` to the body that a ray from the camera hits, and its material, weight, speed and tag stand beside it in words. `Character`, `Vehicle`, `Water` and `Breakables` have a `draw` of their own, with what their wheels carry or how close a wall is to falling. [Physics Yard](../examples/physics-yard/README.md) shows all of it on key **4**.

### Act in every step

What must happen in all steps goes into the second value of `update`. Each press of a [button](input.md#move-in-fixed-steps) then reaches one step:

```cpp
world.update(seconds, [&](float tick) {
    if (player.step(tick).pressed(Do::fire)) world.push(ball, way * 30.f);
});
```

### Travel far

Places get less exact with the distance from 0. In a very large world, bring the player back to it now and then. Everything in the physics moves at once, and nothing notices:

```cpp
const auto far = hero.exact();
if (glm::length(glm::vec2(far.x, far.z)) > 4096) {
    const glm::vec3 by{-std::round(far.x), 0, -std::round(far.z)}; // Whole metres stay exact.
    world.shift(by);
}
```

Move your camera, lamps and still objects by the same, and draw that frame as a cut. `world.origin()` is the sum of all shifts.

### Go on from here

[Characters that walk](walking.md), [characters that fall](ragdolls.md), [vehicles](vehicles.md), [things that break](breaking.md), [things that float](floating.md) and [going back in time](physics-saves.md) are part of the module.

## Cost

- **Processor.** 1,000 bodies in one pile that never rests take about 1.8 ms a step on one core of a laptop, and 2.2 ms in a browser. Bodies at rest cost almost nothing. `world.stats()` has the time of the last step.
- **Threads.** Windows uses half of the cores, at most eight. A browser uses one. `Settings::threads` changes it.
- **A busy computer.** A step waits for its threads, and Windows can put one aside while a video is encoded or a compiler runs. Then the picture stands still for a tenth of a second or more. Set `Settings::urgent` in a game, and a step goes before other programs. It is off by default, for tools and servers that should not push others aside. It does nothing in a browser.
- **Hulls.** A hull with 256 corners costs about four times as much in contacts as one with 64. Give fewer points to what lies in large piles.
- **Memory.** About 54 MB for a world of 16,384 bodies, and 14 MB with `Settings::bodies` at 2,000. Room for 32,768 pairs that touch, the default, takes about 43 MB of it, also in a browser. `Settings::contacts` sets their number, at 1.3 KB each. A triangle of a mesh takes 15 bytes, a height 3.
- **Download.** About 200 kB in a browser.

## Limits

- **Meshes and heights never fall.** Use a hull or a compound for what moves.
- **Fast bodies stop at walls, but may skip a trigger.** Cast a ray along the way of a bullet.
- **32 layers and 16,384 bodies** at once. Raise `Settings::bodies` for more.
- **Dice and coins.** Contacts are tuned for bodies of about a metre, which may overlap by 5 mm. Set `Settings::scale` to the size of smaller ones, for example 0.02.
- **Large worlds.** Places are exact to a millimetre within 8 km of the origin. [Travel far](#travel-far) goes on from there.
- **Not here:** cloth and other soft things, moving fluids, networking and cutting models while the game runs. [Water](floating.md) carries things and tells you about splashes, and drawing it is yours.
- **Tested so far** on a Mac, in browsers and by Windows and Linux machines without a screen. The [test log](progress.md#add-physics) has the numbers.

## When it fails

Wrong settings throw where you give them and say what to change. Nothing throws while you play:

- **The world has its 16384 bodies.** Raise `Settings::bodies`, or remove what the player cannot see.
- **More pairs of bodies touch than Settings::contacts allows.** The others fall through each other. Raise it.
- **A mesh or a ground has no volume, so it cannot be Motion::moving.** Use a hull or a compound.
- **The node Rock has a mass and the collider mesh.** Set its `collider` to `hull`, `box` or `cylinder`.
- **A body floats beside its model.** The shape has the origin of the model. Add bodies with `Props`, which starts at the object.
- **Everything moves in slow motion.** The computer cannot keep up, and `Settings::mostSteps` holds the game together. Look at `world.stats()`.
- **It stutters only while other programs work.** Set [`Settings::urgent`](#cost).
- **A push does nothing.** The body is gone, or it does not fall. The call returned false.

[Recipe](recipes/drop-and-hear.md) · [Example](../examples/physics-yard/README.md) · [How this was measured](progress.md#add-physics) · [How it works](engineering/how-it-works.md#physics)
