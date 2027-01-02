# Drive a car

Put wheels under a model, drive it with the keys or a gamepad and let the camera follow. See [cars, bikes and tanks](../vehicles.md).

```cpp
#include "host/world.hpp"

#include <raysynapse/physics/stage.hpp>
#include <raysynapse/physics/vehicle.hpp>

#include <array>

struct Car {
    raysynapse::stage::Stage& stage;
    raysynapse::physics::Vehicle vehicle;
    std::array<raysynapse::stage::Object, 4> wheels;

    static raysynapse::physics::VehicleSettings settings() {
        raysynapse::physics::VehicleSettings s;
        s.axle({.at = {.8f, .35f, 1.4f}, .steer = .6f});
        s.axle({.at = {.8f, .35f, -1.3f}, .drive = 1, .hold = 1});
        return s;
    }
    // `body` is the model of the car without wheels, and `wheel` that of one wheel with its axle along x.
    Car(raysynapse::physics::World& world, raysynapse::physics::Props& props, raysynapse::stage::Stage& stage, raysynapse::stage::Model body,
        raysynapse::stage::Model wheel, const glm::mat4& at)
        : stage(stage), vehicle(world, props.add(stage.spawn(body, at), {.mass = 1400}), settings()) {
        for (auto& one : wheels)
            one = stage.spawn(wheel, at);
    }

    // Once a frame, before world.update().
    void drive(const host::Input& input) {
        const auto way = [&](host::Key more, host::Key less) { return float(input.down(more)) - float(input.down(less)); };
        vehicle.drive(way(host::Key::w, host::Key::s), way(host::Key::d, host::Key::a), 0, float(input.down(host::Key::space)));
        if (vehicle.toppled())
            vehicle.right();
    }
    // Once a frame, after world.update() and props.show(). Returns where the camera should look.
    glm::vec3 show() {
        for (unsigned i = 0; i < wheels.size(); ++i)
            stage.move(wheels[i], vehicle.wheel(i).pose.matrix());
        return .5f * (vehicle.wheel(0).pose.at + vehicle.wheel(3).pose.at);
    }
};
```

## What you should see

The car leans back when it pulls away and forward when it brakes. **Space** locks the back wheels, and in a curve the back swings out.

## Likely mistakes

- **The wheels lie flat**: the axle of the wheel model is not x. Turn it in Blender.
- **It hangs in the air**: the hull of the body includes the wheels. Load a body without them.
- **It creeps with the brake on**: `drive` has to be called in every frame, or it keeps the last values.
