# Draw text with your own fonts

Load a TrueType or OpenType font and draw Unicode text over a game. `engine::text` rasterizes each character on first use, so a font with thousands of characters costs only what you show. It works with the forward `Device`, the HDR `Pipeline` and [render targets](display.md).

## Say hello

```cmake
set(ENGINE_BUILD_TEXT ON)          # Before adding the engine
target_link_libraries(my_player PRIVATE engine::device engine::text)
engine_stage_hud(my_player)
```

```cpp
#include <engine/text/hud.hpp>

text::Fonts fonts;
const auto body = fonts.add(bytes);          // std::span<const std::byte> of a .ttf, .otf or .ttc
fonts.fallback(body, fonts.add(cjkBytes));   // Characters missing from body come from here.

// Every frame
(void)fonts.beginFrame();
hud.clear();
text::draw(hud, fonts, body, u8"Γειά σου! 你好", {32, 24}, {.size = 40});
pipeline.setHud(hud);
```

Positions are pixels from the top left. Multiply sizes by the window scale yourself. `engine::text` does not read files and ships no fonts. The [starter project](../examples/starter/README.md) shows both steps on Windows and the web.

## Fit a box

```cpp
const text::Style style{.size = 22, .width = 480, .align = text::Align::center};
const auto size = fonts.measure(body, message, style);
hud.rect({at.x - 12, at.y - 12, style.width + 24, size.y + 24}, {0, 0, 0, .6f});
text::draw(hud, fonts, body, message, at, style);
```

`width` wraps at spaces and between Chinese, Japanese and Korean characters. Closing marks stay with the previous character. A word wider than the box breaks inside the word. `lineHeight` scales the line distance and `spacing` adds pixels between characters. Pair kerning from the font is applied.

## Keep a layout

Call `layout` once and pass its quads to `hud.glyphs(fonts.sheet(), layout.quads, origin, color)` for a label that rarely changes. `beginFrame` returns true after it starts an empty sheet. Build your kept layouts again then.

`layout` also counts what went wrong. `missing` characters draw as a box or the font's own replacement mark. Add a fallback font. `unshaped` characters come from a script that is not supported yet. `deferred` glyphs did not fit the sheet. It clears and grows over the next few frames until they fit. If `deferred` stays above zero, one frame needs more than a 4096 pixel sheet holds. Use fewer different sizes or smaller text.

## What is covered

| Text | Support |
| --- | --- |
| Latin, Greek, Cyrillic, Armenian, Georgian | Yes, with kerning |
| Chinese, Japanese, Korean | Yes, left to right |
| Precomposed accents (NFC) | Yes. Convert combining sequences first, for example with `normalize("NFC")` in a build script |
| Arabic, Hebrew, Indic scripts, Thai, Khmer | Not supported. They need shaping or right-to-left order. `unshaped` counts them |
| Colour emoji, ligatures | Not supported |
| Variable fonts | Default instance only |

Sizes run from 4 to 512 pixels. The sheet is one byte per pixel and grows from 1024 to at most 4096 pixels on a side. Glyphs up to 48 pixels are placed on quarter pixels. Scaling text with a transform softens it, so ask for the final size.

Only load fonts you ship. Damaged files are rejected with `std::invalid_argument` and the parser was run against thousands of damaged fonts, but it is not a sandbox for files from players. Check each font's license before you include it.

The older [cell font](display.md#hud-over-the-hdr-pipeline) `hud.text` still works for pixel fonts.

## Cost

Font atlases and glyph geometry use memory per loaded face.

## Limits

Include glyphs for each supported script and check the fallback face.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md)
