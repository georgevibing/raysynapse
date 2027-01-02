# Show the sounds

Write the name and level of each sound on screen, at the place it comes from, and list the silent ones with their reason.

```cpp
#include "host/hud.hpp"
#include <raysynapse/render/camera.hpp>
#include <raysynapse/sound/sound.hpp>
#include <cmath>
#include <string>

inline void showSounds(host::Overlay& hud, const raysynapse::sound::Mixer& sounds, const raysynapse::render::Perspective& camera) {
    float line = host::Overlay::safeTop + 30;
    for (const auto& v : sounds.voices()) {
        const auto words = v.file + (v.heard ? "  " + std::to_string(int(std::lround(v.level))) + " dB" : "  " + v.why);
        const auto spot = v.at ? camera.project(*v.at) : std::nullopt;
        if (v.heard && spot && spot->inside)
            hud.text(words, spot->uv * glm::vec2(720 * camera.aspect, 720), 16, {.6f, 1, .7f, 1});
        else if (line < host::Overlay::safeBottom) {
            hud.text(words, {34, line}, 16, v.heard ? glm::vec4(1) : glm::vec4(1, .75f, .4f, 1));
            line += 22;
        }
    }
}
```

Call `sounds.update(seconds)` once per frame. In `draw`, call `showSounds` before `hud.draw(...)`, for example while a key is held. Capture `sounds.json()` before editing the voices or updating again to compare it with the list.

## What you should see

Each sound has its name at its source, in green. Sounds without a place and those out of view stand in a list on the left. Silent ones are orange and say why. While the device opens, a muted loop can say `The sound is starting`. The HUD and JSON switch together when the mixer learns that the device is ready.

## Likely mistakes

- **The names are beside their objects**: pass the camera that draws the frame.
- **Nothing is listed**: only sounds that have started and not ended are.
