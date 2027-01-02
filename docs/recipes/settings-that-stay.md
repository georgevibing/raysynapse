# Keep what the player chose

Remember the volume, the field of view and the language from one start to the next.

```cpp
#include "host/game.hpp"

#include <raysynapse/sound/sound.hpp>

struct Choices {
    float volume, fieldOfView; // From 0 to 1, and in degrees.
    std::string language;
};

// Read them when the game starts. The second value holds until the player chooses, the last two are the limits.
inline Choices loadChoices() {
    const auto& settings = host::settings();
    return {.volume = settings.get("volume", .8f, 0.f, 1.f),
            .fieldOfView = settings.get("field of view", 60.f, 40.f, 110.f),
            .language = settings.get("language", "en")};
}

// Call it when the player moves the slider. The game writes it half a second after the last change.
inline void chooseVolume(raysynapse::sound::Mixer& sounds, float volume) {
    host::settings().set("volume", volume);
    sounds.volume(raysynapse::sound::groups::all, volume);
}

// A button "Back to the start values".
inline void forgetChoices() {
    host::settings().clear();
}
```

## What you should see

Change the volume, close the game and start it again: it is as loud as you left it. On Windows the values are in `settings.json` in the player's `Saved Games` folder, where a person can read and repair them.

## Likely mistakes

- **A test run knows nothing.** `./dev check`, `shot` and `--smoke` start without settings and keep none, so a test never depends on who runs it.
- **Progress in the settings.** They are for choices. Use [saves](save-and-continue.md) for progress: these have slots, a copy of the one before and work with large worlds.
- **Another type under the same name.** `get` then gives the start value. Choose a new name when the meaning of a setting changes.
