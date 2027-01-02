# Birds that circle over a town

Birds fly from place to place above the level that `game.json` names, around its roofs and each other. A bang sends all of them home. See [fly and swim](../flying.md).

```cpp
#include "host/world.hpp"
#include <raysynapse/navigation/flock.hpp>
#include <raysynapse/navigation/level.hpp>
#include <memory>
#include <random>
class Birds {
    raysynapse::stage::Stage& stage;
    raysynapse::navigation::Map map;
    std::unique_ptr<raysynapse::navigation::Volume> air;
    std::unique_ptr<raysynapse::navigation::Flock> flock;
    std::vector<raysynapse::stage::Object> objects;
    std::minstd_rand numbers{7};
    glm::vec3 home;
    float roll() { return float(numbers() % 10000) / 10000; }

  public:
    Birds(host::World& world, raysynapse::stage::Model model, glm::vec3 nest, int count) : stage(world.stage), home(nest) {
        raysynapse::navigation::LevelGround ground(world.level->file(), map); // The level must be there.
        air = std::make_unique<raysynapse::navigation::Volume>(map, raysynapse::navigation::VolumeSettings{.radius = .4f, .rooms = {{nest - glm::vec3(60, 20, 60), nest + glm::vec3(60, 30, 60)}}});
        map.finish();
        flock = std::make_unique<raysynapse::navigation::Flock>(*air);
        for (int i = 0; i < count; ++i) {
            flock->add({.at = nest + glm::vec3(i % 5, i / 25, i / 5 % 5), .speed = 7, .tag = objects.size()});
            objects.push_back(stage.spawn(model, glm::translate(glm::mat4(1), nest)));
        }
    }
    void bang() { // All of them together, each to its own place around the nest.
        std::vector<raysynapse::navigation::Member> all;
        for (const auto& bird : flock->flyers())
            all.push_back(bird.member);
        flock->go(all, home);
    }
    void update(float seconds) { // Once a frame.
        map.update();
        flock->update(seconds);
        for (const auto& bird : flock->flyers()) {
            if (bird.doing != raysynapse::navigation::Doing::going)
                if (const auto next = air->random([this] { return roll(); }, bird.at, 40))
                    flock->go(bird.member, *next);
            const float yaw = std::atan2(bird.facing.x, bird.facing.z), pitch = -std::asin(glm::clamp(bird.facing.y, -1.f, 1.f));
            stage.move(objects[bird.tag], glm::rotate(glm::rotate(glm::translate(glm::mat4(1), bird.at), yaw, glm::vec3(0, 1, 0)), pitch, glm::vec3(1, 0, 0)));
        }
    }
};
```

## What you should see

Birds cross the sky in smooth curves, rise over roofs and pass each other on the right. After `bang()` they gather around the nest.

## Likely mistakes

- **They stand in the air**: the nest is in a wall or outside of the room. `bird.why` says so, and `air->nearest` has the next free place.
- **They fly through a new house**: put it into the map too, with `map.add` or `map.block`.
- **They fly sideways**: the model must look along positive z.
