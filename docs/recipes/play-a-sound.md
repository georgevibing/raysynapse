# Play a sound

Play a file from `sounds/` once, and keep one that repeats and follows a value of your game.

```cpp
#include <raysynapse/sound/sound.hpp>

// Call once a frame. Files are sounds/jump.wav and sounds/wind.wav, or .ogg or .mp3.
struct GameSounds {
    raysynapse::sound::Voice wind;

    void update(raysynapse::sound::Mixer& sounds, bool jumped, float speed) {
        if (jumped)
            sounds.play("jump", {.volume = .8f});
        if (!sounds.playing(wind)) // The first time.
            wind = sounds.play("wind", {.volume = 0, .loop = true});
        sounds.volume(wind, speed * .1f, .1f); // Speed in metres per second, over 0.1 seconds.
        sounds.pitch(wind, .8f + speed * .05f, .1f);
    }
};
```

The starter has a `Mixer` named `sounds` and calls `sounds.update(seconds)` once a frame. Call this just before it.

## What you should see

Nothing on screen. You hear one sound for each jump, also when they overlap. The wind grows louder and higher as the player speeds up and never clicks.

## Likely mistakes

- **Nothing plays in the browser**: it waits for the first click, tap or key press. `sounds.state().reason` says so.
- **`There is no such file`**: play the name without the folder and look at the suggestion in the message.
- **The loop stacks up**: check `playing` before you start it again.
