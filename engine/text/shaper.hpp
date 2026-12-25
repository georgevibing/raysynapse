#pragma once
// What engine::text asks of engine::shaping. A game includes shaping.hpp instead.
#include "fonts.hpp"

#include <cstdint>

namespace engine::text {
struct Character {
    char32_t code = 0;
    unsigned at = 0;          // Its first byte in the text.
    std::uint32_t script = 0; // An OpenType tag.
    std::uint8_t level = 0;   // Odd levels run from right to left.
    bool inside = false;      // Belongs to the character before it, as an accent does.
    bool word = false;        // A word starts here that no space announces.
    bool joined = false;      // Of a script whose letters touch.
};
struct Glyph {
    unsigned index = 0, character = 0; // The first character that it draws.
    int advance = 0, x = 0, y = 0;     // In units of the font, y up.
    bool whole = false;                // Text cut before it has to be shaped again.
};
struct Wish {
    std::string_view language, features;
    bool spaced = false; // Letters stand apart, so none may melt together.
};

class Shaper {
  public:
    virtual ~Shaper() = default;
    // Called once for each font in the order of their numbers. The bytes stay where they are.
    virtual void open(std::span<const std::byte> file, unsigned index) = 0;
    // Fills all but code and at. Returns whether the paragraph runs from right to left.
    virtual bool examine(std::span<Character> paragraph, Direction direction) = 0;
    // Appends the glyphs of paragraph[first, first + count) from left to right. All of these have one script and one level.
    virtual void shape(unsigned font, std::span<const Character> paragraph, unsigned first, unsigned count, const Wish& wish,
                       std::vector<Glyph>& out) = 0;
    // The two characters that a character is made of, or false.
    virtual bool split(char32_t code, char32_t& base, char32_t& mark) const = 0;
    // The one character that two make, or 0.
    [[nodiscard]] virtual char32_t join(char32_t base, char32_t mark) const = 0;
};
} // namespace engine::text
