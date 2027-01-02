#pragma once

#include "../render/debug-draw.hpp"
#include "sound.hpp"

#include <cstdio>
#include <string>

namespace raysynapse::sound {
// Draws every voice with a position: its file, level and distance, or why it is silent.
inline void drawVoices(render::DebugDraw& draws, const Mixer& mixer, const render::DebugStyle& style = {.depth = render::DebugDepth::always}) {
    for (const auto& voice : mixer.voices()) {
        if (!voice.at)
            continue;
        auto look = style;
        if (!voice.heard)
            look.color.a *= .5f;
        char text[64];
        std::snprintf(text, sizeof(text), "\n%.0f dB, %.1f m", double(voice.level), double(voice.distance));
        draws.cross(*voice.at, .3f, look);
        draws.text(*voice.at + glm::vec3(0, .35f, 0), voice.file + (voice.heard ? text : "\n" + voice.why), look, 9);
    }
}
} // namespace raysynapse::sound
