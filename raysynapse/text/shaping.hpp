#pragma once

// Text shaping for RaySynapse::text: Arabic, Hebrew, Indic scripts, Thai, Khmer and others, with joined, stacked, reordered
// and right-to-left letters, and ligatures and accents in every script. CPU only. See docs/text.md.

#include "shaper.hpp"

#include <functional>
#include <string_view>

namespace raysynapse::text {
struct Shaping {
    // Thai, Lao, Khmer and Burmese do not separate words with spaces, so wrapping needs a dictionary. Writes the
    // indices of the characters that start a word. Empty uses the dictionary of Windows or the browser.
    std::function<void(std::u32string_view text, std::vector<unsigned>& starts)> words;
};
// For Fonts::shape. Each Fonts object needs its own shaper.
[[nodiscard]] std::unique_ptr<Shaper> shaper(Shaping options = {});
} // namespace raysynapse::text
