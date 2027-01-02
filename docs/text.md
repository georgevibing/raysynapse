# Draw text with your own fonts

Load a TrueType or OpenType font and draw Unicode text over a game. Each character is rasterized on first use, so a font with thousands of characters costs only what you show. It works with the forward `Device`, the HDR `Pipeline` and [render targets](display.md).

## Use it

```cmake
set(RAYSYNAPSE_BUILD_TEXT ON)          # Before adding the engine
target_link_libraries(my_player PRIVATE RaySynapse::device RaySynapse::text)
raysynapse_stage_hud(my_player)
```

```cpp
#include <raysynapse/text/hud.hpp>

text::Fonts fonts;
const auto body = fonts.add(bytes);          // std::span<const std::byte> of a .ttf, .otf or .ttc
fonts.fallback(body, fonts.add(cjkBytes));   // Characters missing from body come from here.

// Every frame
(void)fonts.beginFrame();
hud.clear();
text::draw(hud, fonts, body, u8"Γειά σου! 你好", {32, 24}, {.size = 40});
pipeline.setHud(hud);
```

Positions are pixels from the top left. Multiply sizes by the window scale yourself. `RaySynapse::text` does not read files and ships no fonts. The [starter project](../examples/starter/README.md) shows both steps on Windows and the web.

### Fit a box

```cpp
const text::Style style{.size = 22, .width = 480, .align = text::Align::center};
const auto size = fonts.measure(body, message, style);
hud.rect({at.x - 12, at.y - 12, style.width + 24, size.y + 24}, {0, 0, 0, .6f});
text::draw(hud, fonts, body, message, at, style);
```

| `Style` field | Meaning | Default |
|---|---|---|
| `size` | Em height in pixels, up to 4094 | 24 |
| `width` | Wrap lines at this many pixels. Zero breaks only at `\n` | 0 |
| `lineHeight` | Scales the font's own line distance | 1 |
| `spacing` | Extra pixels after every character | 0 |
| `align` | `left`, `center` or `right`, inside `width` or around the origin | `left` |

`width` wraps at spaces and between Chinese, Japanese and Korean characters. A word wider than the box breaks inside the word. Pair kerning from the font is applied.

### Write in any script

Arabic letters join, Hebrew runs from right to left, and the letters of Hindi, Thai or Khmer stack and change places. Link `RaySynapse::shaping` and turn it on once:

```cmake
set(RAYSYNAPSE_BUILD_SHAPING ON)       # Before adding the engine. Brings the text module too.
target_link_libraries(my_player PRIVATE RaySynapse::device RaySynapse::shaping)
```

```cpp
#include <raysynapse/text/shaping.hpp>

fonts.fallback(body, fonts.add(arabicBytes));
fonts.shape(text::shaper());       // For all fonts, also those added later.

text::draw(hud, fonts, body, u8"اضغط على زر القفز", at, {.size = 30, .width = 480, .align = text::Align::start});
```

`Align::start` is the right side for a paragraph that runs from right to left, and `end` the other. `left` and `right` always mean what they say. A paragraph runs the way of its first letter. All text also gets ligatures, and accents written as separate characters.

| `Style` field | Meaning | Default |
|---|---|---|
| `direction` | `automatic`, `leftToRight` or `rightToLeft`, for a paragraph that starts with a name or a number | `automatic` |
| `language` | Such as `"ur"` or `"sr"`, for fonts that draw a letter differently in it | none |
| `features` | OpenType features, such as `"tnum"` for digits of one width or `"-liga"` | none |

Thai, Lao, Khmer and Burmese write no spaces between words. Lines break where the dictionary of Windows or the browser finds a word. Pass `{.words = ...}` to `text::shaper` for one of your own.

### Show a part of a text

`layout.at[i]` is the first byte of the character that `layout.quads[i]` draws. Lay out the whole line, then draw the quads whose byte is below a limit that grows. Joined letters keep their shape while a line of speech appears.

### Keep a layout

Call `layout` once and pass its quads to `hud.glyphs(fonts.sheet(), layout.quads, origin, color)` for a label that rarely changes. `beginFrame` returns true after it starts an empty sheet. Build your kept layouts again then.

## Cost

- **Memory.** Each loaded face keeps a copy of its file and its glyph geometry. The glyph sheet is one byte per pixel and grows from 1024 to at most 4096 pixels on a side.
- **First use.** A character is rasterized the first time it is drawn at a size. `measure` does not rasterize.
- **Other scripts.** `RaySynapse::shaping` adds 103 kB to a browser game and nothing to a game without it. A new sentence takes under 0.05 ms. The last 500 are kept, so drawing one again takes a few thousandths of a millisecond.

## Limits

### What is covered

| Text | Support |
| --- | --- |
| Latin, Greek, Cyrillic, Armenian, Georgian | Yes, with kerning |
| Chinese, Japanese, Korean | Yes, left to right |
| Arabic, Hebrew, Indic scripts, Thai, Lao, Khmer, Burmese, Tibetan and others | With [`RaySynapse::shaping`](#write-in-any-script). Without it `unshaped` counts them |
| Ligatures and accents as separate characters | With `RaySynapse::shaping`. Without it use precomposed accents, for example with `normalize("NFC")` in a build script |
| Colour emoji, vertical text | Not supported |
| Variable fonts | Default instance only. In some fonts that is the thinnest weight, so take a static file |

- **Up to 4094 pixels high,** as the largest glyph sheet allows. Large sizes fill it quickly, so few different characters fit at once. Scaling text with a transform softens it, so ask for the final size.
- **Fonts you ship only.** The parser is not a sandbox for files from players. Check each font's licence before you include it.
- **Tall scripts.** The distance between lines comes from the first font. Raise `lineHeight` for Urdu, Tibetan or Burmese beside a Latin font.
- **Fallback faces.** Include glyphs for each script you support and check the fallback face.
- **Pixel fonts.** The older [cell font](display.md#hud-over-the-hdr-pipeline) `hud.text` still works for them.

## When it fails

- **A font is rejected.** `add` throws `std::invalid_argument` for a damaged file.
- **Boxes appear.** `layout` counts them in `missing`. Add a fallback font with `fonts.fallback`.
- **Letters stand apart or in the wrong order.** `unshaped` counts characters that need `fonts.shape(text::shaper())`.
- **A style is refused.** `layout` throws `std::invalid_argument` and names the field, its value and the range. Write features as `"tnum,-liga"`.
- **Glyphs are absent for a frame.** `deferred` glyphs did not fit the sheet. It clears and grows over the next few frames until they fit. If `deferred` stays above zero, one frame needs more than a 4096 pixel sheet holds. Use fewer different sizes or smaller text.
- **A kept label vanishes.** `beginFrame` returned true and started an empty sheet. Build the layout again.
- **A replacement mark appears.** A malformed UTF-8 sequence becomes U+FFFD.

[Compiled example](../examples/starter/template/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#text-and-fonts)
