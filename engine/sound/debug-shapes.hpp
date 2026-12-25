#pragma once

#include "../render/debug-draw.hpp"
#include "sound.hpp"

#include <cstdio>
#include <string>

namespace engine::sound {
// Every playing sound that has a place: its file, how loud it is and how far away, or why nobody hears it.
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
} // namespace engine::sound
