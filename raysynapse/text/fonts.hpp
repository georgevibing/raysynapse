#pragma once

// Unicode text for a HUD. Loads TrueType and OpenType outlines, rasterizes glyphs on
// first use and returns positioned quads. CPU only. See docs/text.md.

#include "../render/glyphs.hpp"
#include <cstddef>
#include <glm/glm.hpp>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace raysynapse::text {
enum class Align { left, center, right, start, end }; // `start` is the right side for a right-to-left line.
enum class Direction { automatic, leftToRight, rightToLeft }; // Of a paragraph. `automatic` uses its first letter.

struct Style {
    float size = 24;      // Em height in pixels, above 0 and at most GlyphSheet::maxSize - 2. Rounded to 1/8 pixel.
    float width = 0;      // Wrap lines at this many pixels. Zero breaks only at '\n'.
    float lineHeight = 1; // Scales the font's own line advance.
    float spacing = 0;    // Extra pixels after every character.
    // Inside width, or around the origin when width is zero.
    Align align = Align::left;
    // The following options need a shaper.
    Direction direction = Direction::automatic;
    std::string_view language{}; // Language tag such as "ar" or "sr". Some fonts have glyph variants for a language.
    std::string_view features{}; // OpenType features, such as "tnum,-liga".
};

struct Layout {
    std::vector<render::GlyphQuad> quads;
    std::vector<unsigned> at; // For each quad the offset of the first byte of its character in the text.
    glm::vec2 size{0};     // Widest line without trailing spaces, and the full height.
    unsigned lines = 0;
    unsigned missing = 0;  // Characters that no font in the chain has. Drawn as a box or U+FFFD.
    // Glyphs that did not fit the sheet. beginFrame makes room over the next frames, unless one
    // frame needs more than a sheet of GlyphSheet::maxSize can hold.
    unsigned deferred = 0;
    unsigned unshaped = 0; // Characters of scripts that need a shaper while none is set.
    bool rightToLeft = false; // The first paragraph runs from right to left.
};
class Shaper; // See shaping.hpp.

class Fonts {
  public:
    using Id = unsigned;

    // Size of the first sheet. It grows up to GlyphSheet::maxSize when one frame needs more.
    explicit Fonts(unsigned sheetSize = 1024);
    ~Fonts();
    Fonts(const Fonts&) = delete;
    Fonts& operator=(const Fonts&) = delete;

    // Copies a .ttf, .otf or .ttc file. index selects a face in a collection. A variable
    // font uses its default instance. Throws std::invalid_argument for a damaged file.
    // The parser is not hardened against malicious fonts. Load only fonts from trusted sources.
    Id add(std::span<const std::byte> file, unsigned index = 0);
    // Uses `next` for characters that `font` lacks. Several fallbacks are searched in call order.
    void fallback(Id font, Id next);
    // Enables shaping for all fonts: joining, stacking and reordering. Takes text::shaper() of RaySynapse::shaping.
    void shape(std::unique_ptr<Shaper> with);
    [[nodiscard]] bool has(Id font, char32_t character) const; // Includes fallbacks.

    // Call once per frame before building any HUD. Returns true after starting an empty
    // sheet, which happens when the current one is nearly full. Rebuild cached Layouts then.
    bool beginFrame();

    // UTF-8. A malformed sequence becomes U+FFFD. Without a shaper it uses precomposed characters (NFC).
    Layout layout(Id font, std::string_view utf8, const Style& style = {});
    Layout layout(Id font, std::u8string_view utf8, const Style& style = {}) {
        return layout(font, std::string_view(reinterpret_cast<const char*>(utf8.data()), utf8.size()), style);
    }
    // Same result as layout().size without rasterizing.
    [[nodiscard]] glm::vec2 measure(Id font, std::string_view utf8, const Style& style = {});

    [[nodiscard]] const std::shared_ptr<const render::GlyphSheet>& sheet() const noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

// Decode the sequence at the front and remove it. Returns U+FFFD for a malformed one,
// consuming the longest valid prefix or one byte. The view must not be empty.
char32_t decode(std::string_view& utf8) noexcept;
} // namespace raysynapse::text
