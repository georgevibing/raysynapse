#pragma once

// Arabic, Hebrew, the scripts of India, Thai, Khmer and others for engine::text: letters that join, stack, change places
// or run from right to left. Also ligatures and accents in every script. CPU only. See docs/text.md.

#include "shaper.hpp"

#include <functional>
#include <string_view>

namespace engine::text {
struct Shaping {
    // Thai, Lao, Khmer and Burmese put no spaces between words, so wrapping needs a dictionary. This finds the starts of
    // words in such a piece of text, as indices of its characters. Empty asks the dictionary of Windows or the browser.
    std::function<void(std::u32string_view text, std::vector<unsigned>& starts)> words;
};
// Give it to Fonts::shape once. Each Fonts needs its own.
[[nodiscard]] std::unique_ptr<Shaper> shaper(Shaping options = {});
} // namespace engine::text
