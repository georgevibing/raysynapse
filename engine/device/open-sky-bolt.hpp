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
inline constexpr std::size_t boltMost = 1536; // Pieces of the longest path.

// Candela of a metre of the channel. Its light lasts a few thousandths of a second. An eye or a camera adds up a twentieth
// of a second, so it looks as bright as if it shone evenly for so long, four times brighter than the light of flashLights,
// which is spread over a quarter of a second to be kind to eyes.
inline constexpr double boltCandela = 9000;

// The lines of all bolts that shine at this moment. Empty most of the time. Send them to the graphics card each frame.
[[nodiscard]] inline std::vector<BoltPiece> boltPieces(const render::Storm& s, double seconds, glm::dvec3 eye) {
    std::vector<BoltPiece> out;
    for (const auto& f : render::flashes(s, seconds - render::detail::flashLong, seconds)) {
        const double glow = s.brightness * f.strength * render::flashGlow(f, seconds - f.start, s.flicker);
        if (!f.bolt || !(glow > 1e-4))
            continue;
        out.clear(); // The later one, as flashLights.
        for (const auto& p : render::boltPath(s, f)) {
            // The cloud swallows it a little above its underside.
            const double inside = std::max(0., .5 * (double(p.from.y) + p.to.y) - s.base), left = std::exp(-inside / 90);
            if (left < .01 || out.size() == boltMost)
                continue;
            out.push_back({glm::vec4(glm::vec3(glm::dvec3(p.from) - eye), .25f + .75f * p.bright),
                           glm::vec4(glm::vec3(glm::dvec3(p.to) - eye), float(boltCandela / 1000 * glow * left * p.bright))});
        }
    }
    return out;
}
} // namespace engine::gpu::detail
