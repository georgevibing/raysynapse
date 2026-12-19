# Draw text and a counter on screen

Render crisp Unicode HUD text and a live score counter using `engine::text::Fonts` and `engine::text::draw`.

```cpp
#include "host/world.hpp"
#include <engine/text/hud.hpp>
#include <string>

struct ScoreHud {
    engine::text::Fonts fonts;
    engine::text::Fonts::Id font;
    engine::gpu::Hud hud;

    explicit ScoreHud(const std::filesystem::path& content)
        : font(fonts.add(host::readFile(content / "fonts/NotoSans.ttf"))) {}

    void drawScore(engine::gpu::Pipeline& pipeline, int score, unsigned width, unsigned height) {
        (void)fonts.beginFrame(); // Call once per frame before any text::draw().
        hud.clear();
        const float scale = float(height) / 720.f;
        const engine::text::Style style{.size = 28.f * scale, .width = float(width) - 64.f};
        const std::string line = "Score: " + std::to_string(score);
        engine::text::draw(hud, fonts, font, line, {32.f, 24.f}, style, {0.f, 0.f, 0.f, 0.6f});
        engine::text::draw(hud, fonts, font, line, {30.f, 22.f}, style, {1.f, 0.95f, 0.6f, 1.f});
        pipeline.setHud(hud);
    }
};
```

## What you should see

A warm yellow `Score: <N>` counter with a subtle drop shadow stays crisp in the top-left corner at any window size, composited cleanly after tone mapping.

## Likely mistakes

- **Skipping `fonts.beginFrame()` each frame**: the glyph atlas never reclaims full pages and starts returning `Layout::deferred > 0` for new characters.
- **Destroying `Fonts` while `hud` still holds its `GlyphSheet`**: keep `Fonts` and `Hud` as members of your game class and call `pipeline.setHud(hud)` before `pipeline.draw(...)`.
