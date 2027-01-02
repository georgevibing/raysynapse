#pragma once

#include "../device/hud.hpp"
#include "fonts.hpp"

namespace raysynapse::text {
// Lay out text and add it to a HUD. Returns the layout for its size and counters.
inline Layout draw(gpu::Hud& hud, Fonts& fonts, Fonts::Id font, std::string_view utf8, glm::vec2 origin,
                   const Style& style = {}, glm::vec4 color = glm::vec4(1)) {
    auto result = fonts.layout(font, utf8, style);
    hud.glyphs(fonts.sheet(), result.quads, origin, color);
    return result;
}
inline Layout draw(gpu::Hud& hud, Fonts& fonts, Fonts::Id font, std::u8string_view utf8, glm::vec2 origin,
                   const Style& style = {}, glm::vec4 color = glm::vec4(1)) {
    return draw(hud, fonts, font, std::string_view(reinterpret_cast<const char*>(utf8.data()), utf8.size()), origin,
                style, color);
}
} // namespace raysynapse::text
