# Draw text with your own fonts

Load a TrueType or OpenType font and draw Unicode text over a game. Each character is rasterized on first use, so a font with thousands of characters costs only what you show. It works with the forward `Device`, the HDR `Pipeline` and [render targets](display.md).

## Use it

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

### Fit a box

```cpp
const text::Style style{.size = 22, .width = 480, .align = text::Align::center};
const auto size = fonts.measure(body, message, style);
hud.rect({at.x - 12, at.y - 12, style.width + 24, size.y + 24}, {0, 0, 0, .6f});
text::draw(hud, fonts, body, message, at, style);
```

| `Style` field | Meaning | Default |
|---|---|---|
| `size` | Em height in pixels, 4 to 512 | 24 |
| `width` | Wrap lines at this many pixels. Zero breaks only at `\n` | 0 |
| `lineHeight` | Scales the font's own line distance | 1 |
| `spacing` | Extra pixels after every character | 0 |
| `align` | `left`, `center` or `right`, inside `width` or around the origin | `left` |

`width` wraps at spaces and between Chinese, Japanese and Korean characters. A word wider than the box breaks inside the word. Pair kerning from the font is applied.

### Keep a layout

Call `layout` once and pass its quads to `hud.glyphs(fonts.sheet(), layout.quads, origin, color)` for a label that rarely changes. `beginFrame` returns true after it starts an empty sheet. Build your kept layouts again then.

## Cost

- **Memory.** Each loaded face keeps a copy of its file and its glyph geometry. The glyph sheet is one byte per pixel and grows from 1024 to at most 4096 pixels on a side.
- **First use.** A character is rasterized the first time it is drawn at a size. `measure` does not rasterize.

## Limits

### What is covered

| Text | Support |
| --- | --- |
| Latin, Greek, Cyrillic, Armenian, Georgian | Yes, with kerning |
| Chinese, Japanese, Korean | Yes, left to right |
| Precomposed accents (NFC) | Yes. Convert combining sequences first, for example with `normalize("NFC")` in a build script |
| Arabic, Hebrew, Indic scripts, Thai, Khmer | Not supported. They need shaping or right-to-left order. `unshaped` counts them |
| Colour emoji, ligatures | Not supported |
| Variable fonts | Default instance only |

- **Sizes run from 4 to 512 pixels.** Scaling text with a transform softens it, so ask for the final size.
- **Fonts you ship only.** The parser is not a sandbox for files from players. Check each font's licence before you include it.
- **Fallback faces.** Include glyphs for each script you support and check the fallback face.
- **Pixel fonts.** The older [cell font](display.md#hud-over-the-hdr-pipeline) `hud.text` still works for them.

## When it fails

- **A font is rejected.** `add` throws `std::invalid_argument` for a damaged file.
- **Boxes appear.** `layout` counts them in `missing`. Add a fallback font with `fonts.fallback`.
- **A script draws wrongly.** `unshaped` counts characters from a script that is not supported yet.
- **Glyphs are absent for a frame.** `deferred` glyphs did not fit the sheet. It clears and grows over the next few frames until they fit. If `deferred` stays above zero, one frame needs more than a 4096 pixel sheet holds. Use fewer different sizes or smaller text.
- **A kept label vanishes.** `beginFrame` returned true and started an empty sheet. Build the layout again.
- **A replacement mark appears.** A malformed UTF-8 sequence becomes U+FFFD.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#text-and-fonts)
