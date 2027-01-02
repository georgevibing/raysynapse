#pragma once
// Interface between RaySynapse::text and RaySynapse::shaping. Applications include shaping.hpp.
#include "fonts.hpp"

#include <cstdint>

namespace raysynapse::text {
struct Character {
    char32_t code = 0;
    unsigned at = 0;          // Offset of its first byte in the text.
    std::uint32_t script = 0; // OpenType script tag.
    std::uint8_t level = 0;   // Bidirectional embedding level. Odd levels run from right to left.
    bool inside = false;      // Belongs to the preceding character, such as an accent.
    bool word = false;        // Start of a word that no space precedes.
    bool joined = false;      // Of a script with joined letters.
};
struct Glyph {
    unsigned index = 0, character = 0; // First character covered by the glyph.
    int advance = 0, x = 0, y = 0;     // In font units, y up.
    bool whole = false;                // A cut at this glyph requires the text to be shaped again.
};
struct Wish {
    std::string_view language, features;
    bool spaced = false; // Letter spacing is used, which disables ligatures.
};

class Shaper {
  public:
    virtual ~Shaper() = default;
    // Called once per font, in the order of the font IDs. The bytes stay valid at the same address.
    virtual void open(std::span<const std::byte> file, unsigned index) = 0;
    // Sets all members except `code` and `at`. Returns whether the paragraph runs from right to left.
    virtual bool examine(std::span<Character> paragraph, Direction direction) = 0;
    // Appends the glyphs of paragraph[first, first + count) from left to right. The range has one script and one level.
    virtual void shape(unsigned font, std::span<const Character> paragraph, unsigned first, unsigned count, const Wish& wish,
                       std::vector<Glyph>& out) = 0;
    // Canonical decomposition into two characters. Returns false when there is none.
    virtual bool split(char32_t code, char32_t& base, char32_t& mark) const = 0;
    // Canonical composition of two characters, or 0.
    [[nodiscard]] virtual char32_t join(char32_t base, char32_t mark) const = 0;
};
} // namespace raysynapse::text
