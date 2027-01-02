# Give steps and engines life

Play footsteps from the walk of a character, different each time, and an engine that follows its revs.

```cpp
#include <raysynapse/animation/graph.hpp>
#include <raysynapse/sound/sound.hpp>

// The files are sounds/step1, step2 and step3, and sounds/engine, each as .wav, .ogg or .mp3.
struct LivelySounds {
    const raysynapse::sound::Driven engine{{.file = "engine", .volume = {{{800, .5f}, {6000, 1}}}, .pitch = {{{800, .7f}, {6000, 2}}}}};
    raysynapse::sound::Voice car;

    explicit LivelySounds(raysynapse::sound::Mixer& sounds) {
        sounds.vary("step");
        car = sounds.drive(engine, 800);
    }
    // After hero.update(). The graph has markers named "step".
    void walk(raysynapse::sound::Mixer& sounds, const raysynapse::animation::Animator& hero, glm::vec3 feet) const {
        for (const auto& event : hero.events())
            if (event.name == "step" && event.weight > .1f)
                sounds.play("step", {.volume = event.weight, .at = feet});
    }
    void drive(raysynapse::sound::Mixer& sounds, float revs, glm::vec3 place) const {
        sounds.drive(car, revs);
        sounds.move(car, place);
    }
};
```

Make one `LivelySounds` after the `Mixer` of the starter, which is named `sounds`.

## What you should see

Nothing on screen. Each step sounds a little different and lands with the foot. The engine rises with its revs.

## Likely mistakes

- **No steps**: add the markers to `Description::markers`, and call `walk` after `hero.update(...)`.
- **The engine stays at one pitch**: call `drive` every frame.
