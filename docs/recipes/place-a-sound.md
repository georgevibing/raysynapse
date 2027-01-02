# Place a sound in the world

Let a car hum from where it is, fall in pitch as it passes and fade with distance.

```cpp
#include <raysynapse/sound/sound.hpp>

// Call once a frame, just before sounds.update(seconds). The file is sounds/engine.wav, .ogg or .mp3.
struct CarSound {
    raysynapse::sound::Voice hum;

    void update(raysynapse::sound::Mixer& sounds, const raysynapse::render::Perspective& camera, std::uint64_t shot, glm::vec3 car) {
        sounds.listen(camera, shot); // The camera and the shot number that you also draw with.
        if (!sounds.playing(hum))    // The first time.
            hum = sounds.play("engine", {.loop = true, .at = car, .space = {.close = 2, .reach = 150, .doppler = 1}});
        sounds.move(hum, car);
    }
};
```

In the starter, `views->cameras.frame(1, 1)` gives both values as `camera` and `number`.

## What you should see

Nothing on screen. The hum comes from the side of the car, also while the camera turns. It grows louder and higher as the car comes and falls when it has passed.

## Likely mistakes

- **It is always in the middle**: call `listen` every frame with the camera you draw with.
- **It is too quiet in a game seen from behind**: pass the position of the player as the third value of `listen`.
- **The pitch does not change**: `doppler` is 0 unless you set it, and the car has to move with `move`.
