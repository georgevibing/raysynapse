# Let a character speak

Play a line of dialogue and let the mouth of the character follow it.

```cpp
#include "host/world.hpp"
#include <raysynapse/sound/sound.hpp>

// The files are in sounds/, each as .wav, .ogg or .mp3: say(sounds, world, npc, "greeting").
struct Speaker {
    raysynapse::sound::Voice line;

    void say(raysynapse::sound::Mixer& sounds, host::World& world, const host::Model& who, std::string_view file) {
        sounds.stop(line);
        const glm::vec3 mouth = glm::vec3(world.stage.where(who.object)[3]) + glm::vec3(0, 1.6f, 0);
        line = sounds.play(file, {.group = raysynapse::sound::groups::speech, .at = mouth});
    }
    // Every frame, before world.animate(seconds).
    void update(raysynapse::sound::Mixer& sounds, host::World& world, const host::Model& who) {
        if (auto* face = world.stage.face(who.object))
            face->mouth(sounds.mouth(line));
    }
};
```

Keep one `Speaker` for each character. `sounds` is the `Mixer` of the starter.

## What you should see

The lips move with the words, close in every pause and stay shut after the last word. Pause the game and the mouth stops with the voice.

## Likely mistakes

- **The first word is missed**: call `sounds.load("greeting")` before the character has to speak.
- **The mouth stays shut**: the model needs shapes for the mouth, or a joint for the jaw. [Which mouths work](https://raysynapse.com/docs/speech/#which-mouths-work).
- **The mouth moves to the music**: play each line as a file of its own, without music under it.
