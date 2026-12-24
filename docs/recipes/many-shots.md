# Keep a crowd of sounds clear

Let many enemies shoot at once, hear the near ones, and never lose the alarm.

```cpp
#include <engine/sound/sound.hpp>

// The files are sounds/shot and sounds/alarm, each as .wav, .ogg or .mp3.
struct BattleSounds {
    engine::sound::Voice alarm;

    explicit BattleSounds(engine::sound::Mixer& sounds) {
        sounds.limit("shot", {.copies = 6, .apart = .03f}); // Six at once, 0.03 seconds between two starts.
        alarm = sounds.play("alarm", {.loop = true, .priority = engine::sound::Priority::vital});
    }
    void shoot(engine::sound::Mixer& sounds, glm::vec3 muzzle) {
        sounds.play("shot", {.at = muzzle, .space = {.close = 3, .reach = 200}});
    }
};
```

Make one `BattleSounds` after the `Mixer` of the starter, which is named `sounds`.

## What you should see

Nothing on screen. Near shots are heard and far ones make room for them. The alarm goes on whatever happens. `sounds.state().skipped` counts the shots that were left out.

## Likely mistakes

- **Shots are missing**: raise `copies` or lower `apart`.
- **Everything is `vital`**: then nothing is. Keep it for one or two sounds.
