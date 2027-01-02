# Drop crates and hear what they hit

Let crates fall, and play the sound of the two materials that meet, as loud as they hit. See [bodies that fall and collide](../physics.md).

```cpp
#include <raysynapse/physics/stage.hpp>
#include <raysynapse/sound/sound.hpp>

#include <algorithm>

struct Crates {
    enum class Of { stone, wood };
    raysynapse::physics::World world{{.materials = {{.id = Of::stone, .name = "stone"},
                                                {.id = Of::wood, .name = "wood", .friction = .5f, .density = 600}}}};
    raysynapse::physics::Props props;

    explicit Crates(raysynapse::stage::Stage& stage) : props(world, stage) {
        world.add(raysynapse::physics::box({100, 1, 100}, Of::stone), {.at = {0, -.5f, 0}, .motion = raysynapse::physics::Motion::still});
    }

    // `crate` is what stage.load() returned. Its size and the wood say what it weighs.
    void drop(raysynapse::stage::Stage& stage, raysynapse::stage::Model crate, glm::vec3 at) {
        props.add(stage.spawn(crate, glm::translate(glm::mat4(1), at)), {.material = Of::wood});
    }

    // Once a frame. The files are sounds/wood-wood.wav and sounds/wood-stone.wav.
    void update(raysynapse::sound::Mixer& sounds, float seconds) {
        world.update(seconds);
        props.show();
        for (const auto& hit : world.contacts()) {
            if (hit.type == raysynapse::physics::Contact::Type::ended || hit.speed < .5f)
                continue;
            const bool both = hit.materialA == hit.materialB;
            sounds.play(both ? "wood-wood" : "wood-stone", {.volume = std::min(1.f, hit.impulse / 400), .at = hit.at});
        }
    }
};
```

## What you should see

Each crate lands, tips over and comes to rest with the others. A soft landing is quiet and a high fall is loud.

## Likely mistakes

- **A pile rattles for ever**: leave out slow hits, as `hit.speed < .5f` does here.
- **A crate as heavy as a car**: the model is in centimetres. Scale it to metres when you spawn it.
- **Too many sounds at once**: [limit them](many-shots.md).
