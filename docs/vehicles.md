# Cars, bikes and tanks

A car that pulls away, shifts, slides on ice and climbs a curb. A motorcycle that leans into the curve. A tank that turns on the spot, and a trailer behind any of them. Say where the wheels are and drive. The rest has defaults that fit the weight. It is part of the physics module.

## Use it

Add [physics](physics.md#use-it). A vehicle is a body that you have already, and its wheels:

```cpp
#include <raysynapse/physics/vehicle.hpp>
using namespace raysynapse::physics;

const Body body = props.add(car, {.mass = 1400});       // The hull of the model, without wheels.

VehicleSettings s;
s.axle({.at = {.8f, .35f, 1.4f}, .steer = .6f});        // The left front wheel. The right one mirrors it.
s.axle({.at = {.8f, .35f, -1.3f}, .drive = 1, .hold = 1}); // The engine and the handbrake work on these.
Vehicle vehicle(world, body, s);
```

The front is +z, up is +y and the left side is +x, as in a glTF file. `at` is the middle of the wheel when the car stands.

```cpp
vehicle.drive(throttle, steer);              // -1 to 1. Back brakes first, and then reverses.
world.update(seconds);
props.show();
for (unsigned i = 0; i < vehicle.wheels(); ++i)
    stage.move(wheels[i], vehicle.wheel(i).pose.matrix());
```

[The recipe](recipes/drive-a-car.md) has the keys and a camera that follows.

### Change how it drives

| Setting | Default | What it does |
|---|---|---|
| `drive` of a wheel | 0 | Its part of the engine. Set it on all wheels for four-wheel drive |
| `grip` of a wheel | 1 | Less in the back makes it slide. It multiplies the `friction` of the [material](physics.md#say-what-touches-what) below |
| `spring`, `damping`, `travel` of a wheel | 1.7, 0.5, 0.25 m | Soft and long for a buggy, hard and short for a race car |
| `torque` | fits the weight | More is faster. 0 to 100 km/h takes about 8 seconds without it |
| `gears`, `axleRatio`, `shift` | a road car | The gearbox. It shifts by itself until you call `gear(2)` |
| `drag`, `down` | 0.4, 0 | The air. The first sets the top speed, the second presses it onto the road |
| `sway` | 1 | 0 leans more in curves |
| `help` | on | Turns less at speed and on slippery ground, and no wheel spins or locks |
| `roads` | all layers | What the wheels stand on. Leave out the layer of your [ragdolls](ragdolls.md), or a car that runs somebody over takes off |
| `centre` | low, between the wheels | Of the weight. Higher tips over sooner |

`vehicle.settings(s)` changes them while it drives, for an upgrade or a slider.

### Drive a bike, a tank or a trailer

- **Bike.** `s.type = VehicleSettings::Type::bike`, one wheel in front and one behind. It leans up to `lean` and does not fall over. `rake` tilts the fork.
- **Tank.** `Type::tracks`. Wheels with an x above 0 are in the left track. Steering without throttle turns it on the spot. A `Hinge` with a motor holds the turret.
- **Trailer.** Wheels without `drive`, and a `Pin` between the two bodies.

### Hear and see it

`turns()` is the speed of the engine for its [sound](sound.md). Each `wheel(i)` tells its `slip`, `slide`, `load` and the `material` below it, for squeals, dust and skid marks.

### Put it back on its wheels

`toppled()` says that it lies on its side or roof. `right()` puts it on its wheels where it is.

## Cost

About 0.01 ms a step for each car on one core, and 0.02 ms in a browser. Nothing on the graphics card.

## Limits

- **Wheels roll and do not collide.** What reaches between them hits the body. Give it a hull that covers what must not go through a wall.
- **A model of a car with its wheels in one piece** cannot turn them. Export the wheels as their own model.
- **Damage is yours.** Set `grip` or `torque` lower, or remove the joint that holds a bumper.
- **Tracks are wheels.** The belt between them is yours to draw. `wheel(i).spin` moves its texture.

## When it fails

- **A vehicle needs a body of this world with Motion::moving.** The body stands, is driven, or was removed.
- **A vehicle has 1 to 64 wheels.** Add them with `axle` before you make it.
- **Tracks need wheels on both sides.** All have an x of the same sign.
- **It drives backwards.** The model looks along -z. Turn it in Blender, or turn the shape.
- **It does not move.** No wheel has `drive`, or the hull reaches below the wheels and drags on the ground.
- **It jumps over people and small things.** Its wheels climb them. Leave their layer out of `roads`.
- **It rolls over in curves.** The wheels are close together, or `centre` is high. Lower it or lower `grip`.

[Recipe](recipes/drive-a-car.md) · [Example](../examples/physics-yard/README.md) · [How this was measured](progress.md#add-ragdolls-and-vehicles) · [How it works](engineering/how-it-works.md#vehicles)
