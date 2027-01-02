# Write in any script

Show Arabic, Hebrew, Hindi, Thai and others on the starter's HUD, with letters that join and lines that run from right to left.

Put a font of the script into `fonts/`, with its licence. In `CMakeLists.txt` write `set(RAYSYNAPSE_BUILD_SHAPING ON)` below `set(RAYSYNAPSE_BUILD_TEXT ON)`, and add `RaySynapse::shaping` to the libraries of `game`.

```cpp
#include "host/hud.hpp"
#include <raysynapse/text/shaping.hpp>

// Call once, at the end of MyGame's constructor.
inline void addArabic(host::Overlay& hud, const std::filesystem::path& content) {
    hud.fonts.fallback(hud.font, hud.fonts.add(host::readFile(content / "fonts/NotoSansArabic-Regular.ttf")));
    hud.fonts.shape(raysynapse::text::shaper());
}

// Call inside MyGame::draw() right before pipeline->setHud(hud.draw(...)).
inline void greet(host::Overlay& hud) {
    hud.text(reinterpret_cast<const char*>(u8"اضغط على زر القفز"), {32.f, 210.f}, 30.f);
}
```

## What you should see

The Arabic line reads from right to left, and its letters join. Digits and Latin names inside it stay the right way round.

## Likely mistakes

- **Letters stand apart or in the wrong order**: `fonts.shape` was not called. `Layout::unshaped` counts such characters.
- **Boxes instead of letters**: no font has them. Add one for each script with `fonts.fallback`.
- **Letters look very thin**: a variable font starts at its first weight. Take the static file, such as `NotoSansHebrew-Regular.ttf`.
- **The text sits on the left**: use `text::draw` with `Align::start` and a `width`. Then each paragraph starts on its own side.
