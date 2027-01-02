# Keep a crowd of sounds clear

Let many enemies shoot at once, hear the near ones, and never lose the alarm or the music.

```cpp
#include <raysynapse/sound/sound.hpp>

// The files are sounds/shot and sounds/alarm, each as .wav, .ogg or .mp3.
struct BattleSounds {
    raysynapse::sound::Group guns, warnings;
    raysynapse::sound::Voice alarm;

    explicit BattleSounds(raysynapse::sound::Mixer& sounds) : guns(sounds.group("guns")), warnings(sounds.group("warnings")) {
        sounds.hold(guns, raysynapse::sound::decibels(-9));                              // However many shoot, music stays as loud as it is.
        sounds.duck(guns, warnings, {.volume = .4f, .attack = .02f, .from = 2500}); // The alarm is clear and the shots keep their weight.
        sounds.limit("shot", {.copies = 6, .apart = .03f}); // Six at once, 0.03 seconds between two starts.
        alarm = sounds.play("alarm", {.loop = true, .group = warnings, .priority = raysynapse::sound::Priority::vital});
    }
    void shoot(raysynapse::sound::Mixer& sounds, glm::vec3 muzzle) {
        sounds.play("shot", {.group = guns, .at = muzzle, .space = {.close = 3, .reach = 200}});
    }
};
```

Make one `BattleSounds` after the `Mixer` of the starter, which is named `sounds`.

## What you should see

Nothing on screen. Near shots are heard and far ones make room for them. The alarm goes on whatever happens. `sounds.state().skipped` counts the shots that were left out, and `held` says by how many decibels all of them were turned down.

## Likely mistakes

- **Shots are missing**: raise `copies` or lower `apart`.
- **Shots sound flat**: the level of `hold` is too low. A single shot should not reach it.
- **Everything is `vital`**: then nothing is. Keep it for one or two sounds.
