# Raise the music with the danger

Play calm music, bring in the drums as enemies come near, and change to a fight on the bar.

```cpp
#include <raysynapse/sound/sound.hpp>
#include <algorithm>

// The files are sounds/strings, sounds/drums and sounds/fight, each as .wav, .ogg or .mp3.
struct GameMusic {
    const raysynapse::sound::Music calm{.layers = {{"strings"}, {"drums", 0}}, .tempo = 120};
    const raysynapse::sound::Music fight{.layers = {{"fight"}}, .tempo = 120};

    // Every frame. metres: to the nearest enemy.
    void update(raysynapse::sound::Mixer& sounds, float metres, bool fighting) const {
        sounds.music(fighting ? fight : calm, {.fade = .5f});
        if (!fighting)
            sounds.layer(1, std::clamp(1 - (metres - 5) / 20, 0.f, 1.f)); // From 25 metres on, full at 5.
    }
};
```

Keep one `GameMusic` beside the `Mixer` of the starter, which is named `sounds`, and call it before `sounds.update(...)`.

## What you should see

Nothing on screen. The drums grow as an enemy comes closer. The fight begins with the next bar, and `sounds.state().musicNext` names it until then.

## Likely mistakes

- **The change does not wait for the bar**: set the right `tempo`, and `first` if the file starts with a pickup.
- **Drums and strings are not together**: export both with the same length.
