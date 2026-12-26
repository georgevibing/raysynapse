#pragma once
// What the light and the draw of lightning need from the CPU. No graphics types in here. See open-sky-flash.slang and
// open-sky-bolts.slang.
#include "../render/lightning.hpp"
#include "open-sky.hpp"
#include <tuple>
#include <vector>

namespace engine::gpu::detail {
// The stretches of channel that shine, for the passes that light clouds, rain and ground.
struct FlashPlaces { // Mirrors CloudLamp::flash in open-sky-cloud-light.slang.
    // Kilometres of the scene, the height above the sea. The first four are the ends of three stretches in the cloud, the
    // last two of the one below it. w: share of the light of each stretch in the cloud, LightningLook::rain, ground and
    // clouds, share of the light of the stretch below, nothing.
    std::array<glm::vec4, 6> places{};
    // Thousands of lux at one kilometre, at the three wavelengths of the sky. All that the shaders say about the light of
    // a flash is multiplied by it.
    glm::vec4 color{0};
};
[[nodiscard]] inline glm::dvec3 flashWaves(const render::Storm& s) {
    return render::detail::skyWaves(glm::dvec3(render::flashColor) * glm::dvec3(s.look.color));
}
[[nodiscard]] inline FlashPlaces flashPlaces(const render::Storm& s, double seconds, float seaLevel) {
    FlashPlaces f;
    const auto l = render::flashLights(s, seconds);
    if (l.within + l.below <= 0)
        return f;
    const auto place = [&](glm::vec3 p) { return glm::vec4(p.x / 1000, (p.y - seaLevel) / 1000, p.z / 1000, 0); };
    for (std::size_t i = 0; i < 4; ++i)
        f.places[i] = place(l.inside[i]);
    f.places[4] = place(l.base), f.places[5] = place(l.foot);
    f.places[0].w = l.within / 3, f.places[1].w = s.look.rain, f.places[2].w = s.look.ground, f.places[3].w = s.look.clouds, f.places[4].w = l.below;
    f.color = glm::vec4(flashWaves(s) * (double(l.intensity) / 1e9), 0);
    return f;
}
// What the picture gets for one unit in the third number of the places of the clouds: the colours of the scene, with
// exposure. That number has lost the green light that the air takes. Red comes further and blue less far. All of a flash
// is about equally far away, so one look at the air will do.
[[nodiscard]] inline glm::vec3 flashSeen(const FlashPlaces& f, const SkyFrame& sky, const render::SkyAir& air) {
    if (!(f.color.y > 0 || f.color.x > 0 || f.color.z > 0))
        return {0, 0, 0};
    const glm::dvec3 eye{sky.eye.x / 1000., std::max(0.f, sky.eye.w), sky.eye.z / 1000.};
    const glm::dvec3 to = (f.places[4].w > 0 ? glm::dvec3(f.places[4]) : .5 * (glm::dvec3(f.places[1]) + glm::dvec3(f.places[2]))) - eye;
    const auto numbers = render::detail::airNumbers(air);
    glm::dvec3 loss{0};
    for (int i = 0; i < 8; ++i)
        loss += render::detail::airAt(numbers, std::max(0., eye.y + to.y * (i + .5) / 8)).loss * (glm::length(to) / 8);
    const glm::dvec3 light = glm::dvec3(f.color) * glm::exp(loss.y - loss);
    glm::vec3 seen;
    for (int i = 0; i < 3; ++i)
        seen[i] = float(std::max(0., glm::dot(glm::dvec3(sky.own[std::size_t(i)]), light)) * sky.clock.w);
    return seen;
}

struct BoltPiece {
    glm::vec4 from{0}; // Metres from the camera. w: width in metres of a channel, or of the glow around it below zero.
    glm::vec4 to{0};
    glm::vec4 light{0}; // Thousands of candela of a metre of it, at the three wavelengths of the sky.
};
static_assert(sizeof(BoltPiece) == 48);
inline constexpr std::size_t boltMost = 2560; // Pieces of the longest path and its glow.
// Candela of a metre of the channel at its brightest: the light that flashLights gives to the clouds, from the 4 km or so
// that shine, three times over. Real strokes are over in a few thousandths of a second, so the eye and a camera see the line
// brighter than light that is spread over a quarter of a second would make it.
inline constexpr double boltCandela = 3 * render::flashCandela / 4000.;

// The lines of a flash that shine at this moment, and the soft glow around them. Empty most of the time. Send them to the
// graphics card each frame.
[[nodiscard]] inline std::vector<BoltPiece> boltPieces(const render::Storm& s, double seconds, glm::dvec3 eye) {
    std::vector<BoltPiece> out;
    const glm::vec4 waves(flashWaves(s), 0);
    for (const auto& f : render::flashes(s, seconds - render::detail::flashLong, seconds)) {
        const double since = seconds - f.start, most = boltCandela / 1000 * s.look.strength * s.look.line * f.strength;
        if (!(render::flashGlow(f, since, s.look) > 1e-4) || !(most > 0))
            continue;
        out.clear(); // The later one, as flashLights.
        // The line itself is gone sooner than its light in the clouds, and its faint branches first.
        auto quick = f;
        const auto shine = [&](double after) {
            if (f.kind == render::FlashKind::crawler)
                quick.kind = render::FlashKind::bolt; // Each part of an arm lights up at once, but not all of them together.
            const double glow = render::flashGlow(quick, since - after, s.look);
            return glow * glow;
        };
        const auto put = [&](glm::vec3 a, glm::vec3 b, double width, double light) {
            if (light > 1e-6 * most && out.size() < boltMost)
                out.push_back({glm::vec4(glm::vec3(glm::dvec3(a) - eye), width), glm::vec4(glm::vec3(glm::dvec3(b) - eye), 0), waves * float(light)});
        };
        const auto path = render::boltPath(s, f);
        for (const auto& p : path.pieces)
            put(p.from, p.to, s.look.width * (.2 + .8 * std::min(1.f, p.bright)), most * shine(p.after) * p.bright);
        // The glow is narrow and wide. More light in the narrow part would make a tube of neon of it. It follows the
        // channel in longer pieces, and the wide part, which covers many pixels, in few. In the cloud there is none: the
        // light of the cloud is the glow.
        const float highest = f.kind == render::FlashKind::crawler ? s.top : s.base;
        for (const auto& [wide, step, share] : {std::tuple{120., 8uz, .3}, std::tuple{1400., 32uz, 1.}})
            for (std::size_t i = 0; s.look.glow > 0 && i < path.pieces.size();) {
                std::size_t last = i;
                while (last + 1 < path.pieces.size() && last + 1 < i + step && path.pieces[last + 1].main && path.pieces[last + 1].from == path.pieces[last].to)
                    ++last;
                const auto& p = path.pieces[i];
                if (p.main && p.to.y < highest)
                    put(p.from, path.pieces[last].to, -wide, share * s.look.glow * most * shine(p.after) * p.bright);
                i = last + 1;
            }
    }
    return out;
}
} // namespace engine::gpu::detail
