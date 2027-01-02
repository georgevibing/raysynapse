# Turn music down under speech

Keep every word clear, and muffle the game while its menu is open.

```cpp
#include <raysynapse/sound/sound.hpp>

// The files are sounds/theme and sounds/hello, each as .wav, .ogg or .mp3.
struct GameMix {
    explicit GameMix(raysynapse::sound::Mixer& sounds) {
        using namespace raysynapse::sound;
        sounds.duck(groups::music, groups::speech);
        sounds.save("menu", {{groups::effects, .4f, 900}, {groups::music, .6f}}); // Group, volume and highest tone in hertz.
        sounds.play("theme", {.loop = true, .group = groups::music});
    }
    void say(raysynapse::sound::Mixer& sounds, std::string_view line) { // say(sounds, "hello")
        sounds.play(line, {.group = raysynapse::sound::groups::speech});
    }
    void menu(raysynapse::sound::Mixer& sounds, bool open) { // Call it when the menu opens or closes.
        sounds.blend("menu", open ? 1.f : 0.f, .3f);
    }
};
```

Make one `GameMix` after the `Mixer` of the starter, which is named `sounds`.

## What you should see

Nothing on screen. The music falls as the first word starts, stays down in short pauses and comes back after the last word. With the menu open the game sounds as if it was behind a wall.

## Likely mistakes

- **The music stays loud**: play the line in `groups::speech`. Other groups do not count.
- **The volumes in the settings are wrong after a menu**: use `blend` and not `volume`. A mix goes on top of what the player chose.
