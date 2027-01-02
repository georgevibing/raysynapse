# Fall down and get up again

A character plays its clips, flinches when a ray hits it, falls when it has no strength left and gets up where it lies. See [a character that falls](../ragdolls.md).

```cpp
#include <raysynapse/physics/ragdoll.hpp>
#include <raysynapse/stage/stage.hpp>

#include <vector>

struct Fighter {
    raysynapse::physics::World& world;
    raysynapse::stage::Stage& stage;
    raysynapse::stage::Object object;
    raysynapse::physics::Ragdoll doll;
    int idle, getUp;
    float strength = 100;

    // `parts` is partsOf(*stage.rig(model), stage.limbs(model)). Make it once for a model.
    Fighter(raysynapse::physics::World& world, raysynapse::stage::Stage& stage, raysynapse::stage::Model model, const std::vector<raysynapse::physics::RagdollPart>& parts, const glm::mat4& at)
        : world(world), stage(stage), object(stage.spawn(model, at)), doll(world, *stage.rig(model), parts, at),
          idle(stage.clip(model, "Idle")), getUp(stage.clip(model, "GetUp")) {
        doll.animation().play(idle);
    }

    // A shot or a sword: from where, and how far it reaches.
    void strike(glm::vec3 from, glm::vec3 way, float damage) {
        const auto hit = world.ray(from, way);
        if (!hit || !doll.hit(hit->body, glm::normalize(way) * damage, hit->at))
            return; // It hit something else.
        if ((strength -= damage) <= 0)
            doll.limp(.3f);
    }

    // Once a frame, after world.update() and before stage.update().
    void update(float seconds) {
        doll.update(seconds);
        doll.show(stage, object);
        if (doll.rested()) {
            strength = 100;
            doll.animation().play(getUp, false);
            doll.rise();
        } else if (doll.state() == raysynapse::physics::Ragdoll::State::playing && doll.animation().finished()) {
            doll.animation().play(idle, true, .2f);
        }
    }
};
```

## What you should see

A weak blow bends the body back for a moment. The last one makes the character fall, roll and lie still. After half a second it gets up without a jump.

## Likely mistakes

- **It gets up in one frame**: the model has no clip named `GetUp`, and `stage.clip` returned -1.
- **Its picture stands still**: something else plays clips on `stage.player(object)`. Play them on `doll.animation()`.
- **It falls through the floor**: the floor has no body yet.
