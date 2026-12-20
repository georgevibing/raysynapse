# Draw text and a counter on screen

Add live HUD text and a score counter through the starter's `host::Overlay` so the greeting, help line and `./dev` reload problem text stay visible.

```cpp
#include "host/hud.hpp"
#include <string>

// Call inside MyGame::draw() right before pipeline->setHud(hud.draw(...)).
// Starter HUD lines sit at y = 22 (greeting), 84..114 (game.json), 142..166 (status),
// 500 (animation errors) and 560 (./dev reload problem). Safe band: y = 195..460 (text up to 32 px).
inline void addScoreHud(host::Overlay& hud, int score, glm::vec3 playerPos) {
    hud.text("Score: " + std::to_string(score), {32.f, 200.f}, 26.f, {1.f, 0.95f, 0.6f, 1.f});
    char buf[64];
    std::snprintf(buf, sizeof(buf), "Pos x %.2f  z %.2f", playerPos.x, playerPos.z);
    hud.text(buf, {32.f, 236.f}, 20.f, {0.85f, 0.95f, 1.f, 1.f});
}
```

## What you should see

A warm yellow `Score: <N>` line and live position readout appear cleanly below the starter help lines (`y = 200` and `y = 236` in virtual 720p coordinates) with drop shadows, while the greeting, `game.json` lines and `./dev` reload `problem` channel remain intact.

## Likely mistakes

- **Calling `pipeline->setHud(myOwnHud)` directly**: that replaces `host::Overlay`, wiping the starter's greeting, `game.json` help lines and `./dev` reload `problem` display. Queue lines with `hud.text(...)` before `hud.draw(...)` instead.
- **Placing custom text at `y < 195` or `y > 460` (or larger than 32 px at `y = 460`)**: stay inside `host::Overlay::safeTop..safeBottom` (`195..460`, valid for text up to 32 px) so text never overlaps the greeting (`y = 22`), `game.json` help (`y = 84..114`), status (`y = 142..166`), animation error (`y = 500`) or reload error banner (`y = 560`).
