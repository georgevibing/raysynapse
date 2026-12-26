#pragma once
// What the draw of a bolt of lightning needs from the CPU. No graphics types in here. See open-sky-bolts.slang.
#include "../render/lightning.hpp"
#include <vector>

namespace engine::gpu::detail {
struct BoltPiece {
    glm::vec4 from{0}; // Metres from the camera. w: width of the channel in metres.
    glm::vec4 to{0};   // w: light of a metre of it, thousands of candela.
};
static_assert(sizeof(BoltPiece) == 32);
inline constexpr std::size_t boltMost = 2048; // Pieces of the longest path.
// Candela of a metre of the channel at its brightest: the light that flashLights gives to the clouds, from the 4 km or so
// that shine, three times over. Real strokes are over in a few thousandths of a second, so the eye and a camera see the line
// brighter than light that is spread over a quarter of a second would make it.
inline constexpr double boltCandela = 3 * render::flashCandela / 4000.;

// The lines of all bolts that shine at this moment. Empty most of the time. Send them to the graphics card each frame.
[[nodiscard]] inline std::vector<BoltPiece> boltPieces(const render::Storm& s, double seconds, glm::dvec3 eye) {
    std::vector<BoltPiece> out;
    for (const auto& f : render::flashes(s, seconds - render::detail::flashLong, seconds)) {
        // The line itself is gone sooner than its light in the clouds, and its faint branches first.
        const double shine = render::flashGlow(f, seconds - f.start, s.flicker), glow = s.brightness * f.strength * shine * shine;
        if (!f.bolt || !(glow > 1e-4))
            continue;
        out.clear(); // The later one, as flashLights.
        for (const auto& p : render::boltPath(s, f)) {
            // The picture of the clouds hides what lies in them. Nothing is seen from deep inside, so that is left out here.
            const double inside = std::max(0., .5 * (double(p.from.y) + p.to.y) - s.base), left = 1 - glm::smoothstep(0., 160., inside);
            if (left < .02 || out.size() == boltMost)
                continue;
            out.push_back({glm::vec4(glm::vec3(glm::dvec3(p.from) - eye), .2f + .8f * std::min(1.f, p.bright)),
                           glm::vec4(glm::vec3(glm::dvec3(p.to) - eye), float(boltCandela / 1000 * glow * left * p.bright))});
        }
    }
    return out;
}
} // namespace engine::gpu::detail
