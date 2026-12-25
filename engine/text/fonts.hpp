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

namespace engine::text {
enum class Align { left, center, right, start, end }; // start is the right side for a line that runs from right to left.
enum class Direction { automatic, leftToRight, rightToLeft }; // Of a paragraph. Its first letter decides when automatic.

struct Style {
    float size = 24;      // Em height in pixels, from 4 to 512.
    float width = 0;      // Wrap lines at this many pixels. Zero breaks only at '\n'.
    float lineHeight = 1; // Scales the font's own line advance.
    float spacing = 0;    // Extra pixels after every character.
    // Inside width, or around the origin when width is zero.
    Align align = Align::left;
    // These need a shaper.
    Direction direction = Direction::automatic;
    std::string_view language{}; // Such as "ar" or "sr". Some fonts draw a letter in the way of the language.
    std::string_view features{}; // OpenType features, such as "tnum,-liga".
};

struct Layout {
    std::vector<render::GlyphQuad> quads;
    std::vector<unsigned> at; // For each quad the first byte of its character, to show or colour a part of the text.
    glm::vec2 size{0};     // Widest line without trailing spaces, and the full height.
    unsigned lines = 0;
    unsigned missing = 0;  // Characters no font in the chain has. Drawn as a box or U+FFFD.
    // Glyphs that did not fit the sheet. beginFrame makes room over the next frames, until one
    // frame needs more than a sheet of GlyphSheet::maxSize can hold.
    unsigned deferred = 0;
    unsigned unshaped = 0; // Characters from scripts that need a shaper, when there is none.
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
    // Load fonts you ship. This is not a sandbox for fonts from untrusted sources.
    Id add(std::span<const std::byte> file, unsigned index = 0);
    // Look in next when font lacks a character. Chains in call order.
    void fallback(Id font, Id next);
    // Join, stack and order letters as each script needs, with text::shaper() of engine::shaping. Applies to every font.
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
} // namespace engine::text
