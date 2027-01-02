# Things that float

Crates bob on a lake, logs go down a river, a ship rides the waves and a stone sinks. Someone who falls in can swim. You say where the water is, and everything that moves takes part, the same on Windows and in the browser.

## Use it

Add [physics](physics.md#use-it). Then say where the water is. Its surface is the top of the box:

```cpp
#include <raysynapse/physics/water.hpp>
using namespace raysynapse::physics;

Water lake(world, {.minimum = {-50, -8, -50}, .maximum = {50, 0, 50}});
Water river(world, {.minimum = {60, -3, -200}, .maximum = {75, 2, 200}, .flow = {0, 0, 2}}); // Metres a second.
Water sea(world);                                                                         // Everywhere, up to height 0.
```

That is all. What weighs less than water of its size floats. Wood, iron and the rest come from the `density` of their [material](physics.md#say-what-touches-what), or from the `mass` you give.

The water has no picture. Draw a surface of yours at `lake.surface(at)`.

### Make waves

Give the height of your waves for a place and a time. Draw the surface with the same function at `sea.seconds()`, and everything floats on the waves that the player sees:

```cpp
float swell(glm::vec2 at, double seconds) {
    return .6f * float(std::sin(at.x * .2 + seconds)) + .3f * float(std::sin(at.y * .35 - seconds * 1.3));
}
Water sea(world, {.waves = swell});
```

### Hear and see a splash

```cpp
world.update(seconds);
for (const auto& splash : lake.splashes())
    if (splash.entered && splash.speed > 1)
        spray(splash.at, splash.speed);
```

### Swim

`depth` tells how far a place is under water. Someone whose chest is in it swims:

```cpp
const float depth = lake.depth(hero.exact()); // Above the feet.
hero.fly(depth > 1.2f);
if (depth > 1.2f) // Up to the surface, with the head above it.
    way.y = std::clamp(depth - 1.4f, -1.f, 1.f) * 3;
hero.move(way);
```

### Drive a boat

Take a hull with its weight down low, and push where the propeller is:

```cpp
const auto boat = world.add(box({2, 1, 5}).balanced({0, -.3f, 0}), {.mass = 1500});

world.update(seconds, [&](float tick) {
    const auto at = world.exact(boat);
    const auto stern = at * glm::vec3(0, -.4f, -2.4f);
    if (sea.depth(stern) > 0)
        world.push(boat, at.turn * glm::vec3(-rudder, 0, throttle) * 5000.f * tick, stern);
});
```

### Raise and lower it

`lake.level(height)` moves the surface: a tide, a lock or a cellar that fills up. What rests on it wakes up and goes along. `river.flow(way)` changes the current.

## Cost

About 0.1 ms a step for 1,000 things that float, and 0.2 ms with waves. In a browser it is 0.2 and 0.3 ms, and 6 kB more to download. Your function for the waves runs five times in a step for each thing that is awake and once for one that sleeps, so keep it short. What sleeps on calm water costs almost nothing.

## Limits

- **Water moves things, things do not move water.** A ship makes no waves.
- **Water is a box.** Use several for a river with a bend. They may overlap only where one ends, because both carry.
- **A body floats as if it were solid.** A boat with room inside floats by the `mass` that you give it. Water does not run in.
- **A light thing gives way slowly to the side** when another body or a joint pushes it, the more so the longer the step. `push` and `force` act in full.
- **Capsules and cylinders float like boxes** when a shape has several parts, so their corners resist a roll. On their own they roll freely.
- **Waves are flat below one body.** A ship much longer than a wave rides on the average.
- **The same run on every platform** needs a wave function that gives the same numbers there. `std::sin` does not. A curve of plain sums and products does.

## When it fails

- **It sinks.** Its mass is above 1,000 kg for each cubic metre. Give it a lighter material or a `mass`.
- **It floats too high.** It weighs too little. Give it more `mass`.
- **A ship turns over.** Its weight is too high. Lower it with `balanced`.
- **It floats beside the waves you draw.** Use `sea.seconds()` for the picture, not a clock of your own.
- **WaterSettings::minimum is not below its maximum.** Swap the corners.

[Recipe](recipes/float-and-swim.md) · [Example](../examples/physics-yard/README.md) · [How this was measured](progress.md#float-and-move-the-world) · [How it works](engineering/how-it-works.md#things-that-float)
