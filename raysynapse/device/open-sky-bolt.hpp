#pragma once
// CPU side of lightning: the constants for its light and the geometry of its channel. No graphics types. See
// open-sky-flash.slang and open-sky-bolts.slang.
#include "../render/lightning.hpp"
#include "../render/weather-state.hpp"
#include "open-sky.hpp"
#include <tuple>
#include <vector>

namespace raysynapse::gpu::detail {
// Luminous segments of a lightning channel, for the passes that light clouds, rain and ground.
struct FlashPlaces { // Mirrors CloudLamp::flash in open-sky-cloud-light.slang.
    // Kilometres in scene axes, with the height above the sea. The first four are the end points of three segments in
    // the cloud, the last two those of the segment below it. w: light share of each segment in the cloud,
    // LightningLook::rain, ground and clouds, light share of the segment below, unused.
    std::array<glm::vec4, 6> places{};
    // Thousands of lux at one kilometre, at the three wavelengths of the sky. Scales every flash term in the shaders.
    glm::vec4 color{0};
};
// A thousand lux in the unit of OpenSky::sunlight, as for the moon and the stars.
[[nodiscard]] inline double flashUnit(const render::OpenSky& sky) { return 1000 / render::detail::sunLux * sky.sunlight; }
[[nodiscard]] inline glm::dvec3 flashWaves(const render::Storm& s) {
    return render::detail::skyWaves(glm::dvec3(render::flashColor) * glm::dvec3(s.look.color));
}
// `unit`: a thousand lux in the unit of the result.
[[nodiscard]] inline FlashPlaces flashPlaces(const render::Storm& s, double seconds, float seaLevel, double unit = 1) {
    FlashPlaces f;
    const auto l = render::flashLights(s, seconds);
    if (l.within + l.below <= 0)
        return f;
    const auto place = [&](glm::vec3 p) { return glm::vec4(p.x / 1000, (p.y - seaLevel) / 1000, p.z / 1000, 0); };
    for (std::size_t i = 0; i < 4; ++i)
        f.places[i] = place(l.inside[i]);
    f.places[4] = place(l.base), f.places[5] = place(l.foot);
    f.places[0].w = l.within / 3, f.places[1].w = s.look.rain, f.places[2].w = s.look.ground, f.places[3].w = s.look.clouds, f.places[4].w = l.below;
    f.color = glm::vec4(flashWaves(s) * (double(l.intensity) / 1e9 * unit), 0);
    return f;
}
// Scene colour, with exposure, for one unit of the third channel of the cloud images. That channel is attenuated at the
// green wavelength, so this applies the transmittance of red and blue relative to green. One transmittance serves all
// segments, whose distances are nearly equal.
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

// Light of a flash near the camera, in scene space. FlashSky and FlashHead are its shader forms.
struct FlashLight {
    glm::vec4 shares{0};               // Of the light below the cloud and in it, both 0 without a flash. Red and green at one metre.
    glm::vec4 more{0};                 // Blue, air extinction per metre, the share of the colour that drops and haze
                                       // around the camera receive as ambient light, and the share that they scatter
                                       // to it.
    std::array<glm::vec4, 5> places{}; // Metres: end points of three segments in the cloud, then the strike point.
};
// Fraction of the light inside a cloud that leaves through its base.
inline constexpr float flashOut = .7f;
[[nodiscard]] inline float flashAround(const FlashLight& l, glm::vec3 p) {
    if (l.shares.x + l.shares.y <= 0)
        return 0;
    const auto reach = [&](glm::vec3 a, glm::vec3 b, float wide) { // Inverse squared distance to the nearest point.
        const glm::vec3 v = b - a, to = p - a;
        const glm::vec3 off = to - v * std::clamp(glm::dot(to, v) / std::max(1.f, glm::dot(v, v)), 0.f, 1.f);
        const float square = glm::dot(off, off);
        return std::exp(-l.more.y * std::sqrt(square)) / (square + wide);
    };
    return (l.shares.x * reach(glm::vec3(l.places[3]), glm::vec3(l.places[4]), 1e4f) +
            flashOut * l.shares.y * reach(glm::vec3(l.places[1]), glm::vec3(l.places[2]), 1e6f)) / 12.566371f;
}
// Fraction of the light of the channel below a cloud that the cloud base reflects.
inline constexpr float flashBack = .5f;
// Extinction per metre of the precipitation at a position in the scene.
[[nodiscard]] inline float fallsAround(const render::SkyClouds& c, const render::SkyAir& air, glm::dvec3 p) {
    if (p.y > air.seaLevel + c.height)
        return 0;
    double rate = c.cover * c.rain;
    for (const auto& s : c.storms)
        if (s.radius > 0 && s.age > .1f && s.age < .86f)
            rate = std::max(rate, double(s.rain) * std::clamp((s.radius - std::hypot(p.x - s.x, p.z - s.z)) / (.3 * s.radius), 0., 1.));
    return float(glm::mix(render::weather::rainLoss(rate), .5 * render::weather::snowLoss(rate), double(c.snow)));
}
// `falls`: from fallsAround() at the camera.
[[nodiscard]] inline FlashLight flashLight(const FlashPlaces& f, const SkyFrame& sky, const render::SkyAir& air, float falls = 0) {
    FlashLight l;
    const float ground = f.places[2].w;
    if (!(f.color.y > 0 || f.color.x > 0 || f.color.z > 0) || !(ground > 0))
        return l;
    glm::vec3 color;
    for (int i = 0; i < 3; ++i)
        color[i] = float(std::max(0., 1e6 * glm::dot(glm::dvec3(sky.own[std::size_t(i)]), glm::dvec3(f.color))));
    l.shares = {f.places[4].w * ground, (3 * f.places[0].w + flashBack * f.places[4].w) * ground, color.x, color.y};
    // Drops do not absorb and scatter mostly forward, so attenuation is low: a quarter in a kilometre of heavy rain, as
    // in rainFlash of open-sky-cloud-rain.slang.
    const float haze = float(render::detail::airAt(render::detail::airNumbers(air), .3).loss.y / 1000);
    l.more = {color.z, haze + falls / 8, 0, 0};
    for (std::size_t i = 0; i < 5; ++i) {
        const auto& p = f.places[i < 4 ? i : 5];
        l.places[i] = {1000 * p.x, 1000 * p.y + air.seaLevel, 1000 * p.z, 0};
    }
    const glm::vec3 eye(sky.eye), foot(l.places[4]);
    l.more.z = flashAround(l, eye);
    // Rain and haze between the camera and the strike scatter as in open-sky-cloud-rain.slang, at twice the isotropic
    // phase function.
    const float between = std::clamp(glm::length(glm::vec2(foot.x - eye.x, foot.z - eye.z)), 300.f, 3000.f);
    l.more.w = 2 * (1 - std::exp(-(haze + falls) * between)) / 12.566371f;
    return l;
}

// Header of the cloud shadow map: the segment below the cloud, for the light on surfaces. See
// open-sky-flash-surface.slang.
struct FlashHead {
    glm::vec4 color{0}; // At one metre, times its share. w: air extinction per metre.
    glm::vec4 base{0};  // Metres in the scene. w: 1 during a flash.
    glm::vec4 foot{0};
};
[[nodiscard]] inline FlashHead flashHead(const FlashLight& l) {
    FlashHead h;
    if (l.shares.x > 0)
        h = {{glm::vec3(l.shares.z, l.shares.w, l.more.x) * l.shares.x, l.more.y}, {glm::vec3(l.places[3]), 1}, {glm::vec3(l.places[4]), 0}};
    return h;
}

// Indirect light of a flash, as light from the sky: rain and haze around the camera, the cloud base, and for
// reflections the channel as well. Mirrors FlashSky in open-sky-flash-light.slang.
struct FlashSky {
    glm::vec4 color{0};                // In the units of the atlas. w: air extinction per metre.
    std::array<glm::vec4, 5> places{}; // Metres from the camera, as in FlashLight. w: shares of the channel, of the light in
                                       // the cloud and of the light scattered by rain and haze, then their range
                                       // in metres.
    glm::vec4 matte{0};                // Irradiance on diffuse surfaces over pi: the mean and a slope for each axis.
};
static_assert(sizeof(FlashSky) == 112);
// Mean of 1/distance^2 along the ray from the camera toward d and along a segment from a to b. An approximation: 0.6 to
// 1.7 times the exact mean for the channel of a flash 900 m away. As in open-sky-flash.slang.
[[nodiscard]] inline float flashAlong(glm::vec3 d, float until, glm::vec3 a, glm::vec3 b, float wide, float& away) {
    glm::vec3 v = b - a;
    const float size = std::max(1e-3f, glm::length(v));
    v /= size;
    const float c = glm::dot(d, v), lean = 1 - c * c + 1e-6f, y = glm::dot(a, v), off = glm::dot(a, d) - c * y, closest = off / lean;
    const float beside = std::sqrt(std::max(0.f, glm::dot(a, a) - y * y - off * off / lean) + wide), slant = std::sqrt(lean);
    const float s = std::clamp(closest, 0.f, until), along = glm::dot(d * s - a, v), l = -slant * closest / beside, r = slant * (until - closest) / beside;
    away = std::sqrt(beside * beside + lean * (s - closest) * (s - closest));
    return (std::atan((size - along) / away) + std::atan(along / away)) / size * (std::asinh(r) - std::asinh(l)) / (slant * until);
}
// Radiance of the sky toward d without the channel itself, for a colour of 1.
[[nodiscard]] inline float flashDome(const FlashSky& f, glm::vec3 d) {
    const float up = std::clamp(4 * d.y + .5f, 0.f, 1.f), channel = f.places[3].w, cloud = f.places[0].w, low = f.places[3].y;
    if (up <= 0)
        return 0;
    const auto seen = [&](float share, glm::vec3 a, glm::vec3 b, float wide) {
        float away = 0;
        const float lit = share * flashAlong(d, f.places[2].w, a, b, wide, away); // First: it sets `away`.
        return lit * std::exp(-f.color.w * away);
    };
    float light = channel > 0 ? seen(channel, glm::vec3(f.places[3]), glm::vec3(f.places[4]), 1e4f) : 0;
    // Mean over the cloud base 1.7 degrees above and below, and the horizontal distances to both ends of that
    // range in metres.
    constexpr float side = .03f;
    const float flat = glm::length(glm::vec2(d.x, d.z)), run = flat / std::max(.001f, d.y);
    const glm::vec2 way = flat > 1e-4f ? glm::vec2(d.x, d.z) / flat : glm::vec2(1, 0);
    const float begin = low * (run - side) / (1 + run * side), end = low * std::min(1000.f, (run + side) / std::max(1e-4f, 1 - run * side));
    float under = 0;
    for (std::size_t k = 0; k < 3; ++k) {
        const glm::vec3 a(f.places[k]), b(f.places[k + 1]);
        light += seen(cloud / 3, a, b, 1e6f);
        const float deep = std::max(300.f, .5f * (a.y + b.y) - low);
        const glm::vec2 c = .5f * glm::vec2(a.x + b.x, a.z + b.z);
        const float along = glm::dot(c, way), beside = c.x * way.y - c.y * way.x, s = deep * deep + beside * beside;
        const auto part = [&](float x) { return (x - along) / std::sqrt(s + (x - along) * (x - along)); };
        const float best = std::clamp(along, std::min(begin, end), end), square = low * low + best * best;
        under += deep / s * (part(end) - part(begin)) * low / (2 * side * square) * std::exp(-f.color.w * std::sqrt(square));
    }
    light *= f.places[1].w;
    if (low > 0)
        light += cloud / 3 * under / 6.2831853f;
    return light * up;
}
// `stored`: what the atlas holds for one unit of light.
[[nodiscard]] inline FlashSky flashSky(const FlashLight& l, glm::vec3 eye, float stored) {
    FlashSky f;
    if (l.shares.x + l.shares.y <= 0)
        return f;
    f.color = {glm::vec3(l.shares.z, l.shares.w, l.more.x) * stored, l.more.y};
    for (std::size_t i = 0; i < 5; ++i)
        f.places[i] = {glm::vec3(l.places[i]) - eye, 0};
    const float reach = std::clamp(glm::length(glm::vec2(f.places[4].x, f.places[4].z)), 300.f, 3000.f);
    f.places[0].w = flashOut * l.shares.y, f.places[1].w = l.more.w, f.places[2].w = reach, f.places[3].w = l.shares.x;
    constexpr int count = 192;
    for (int i = 0; i < count; ++i) { // Uniform over the sphere.
        const float y = 1 - (2 * float(i) + 1) / count, r = std::sqrt(1 - y * y), turn = 2.39996323f * float(i);
        const glm::vec3 d(r * std::cos(turn), y, r * std::sin(turn));
        f.matte += flashDome(f, d) / count * glm::vec4(1, 2.f * d);
    }
    return f;
}
struct BoltPiece {
    glm::vec4 from{0}; // Metres from the camera. w: width in metres of the channel, or the negated width of the glow.
    glm::vec4 to{0};
    glm::vec4 light{0}; // Thousands of candela per metre, at the three wavelengths of the sky.
};
static_assert(sizeof(BoltPiece) == 48);
// The narrow and the wide glow follow a channel in steps of this many segments.
inline constexpr std::size_t boltGlowNarrow = 8, boltGlowWide = 32;
// Most results of boltPieces: each segment of the longest path, and the steps of both glows with a shorter last one in each
// channel. The size of the buffer on the GPU.
inline constexpr std::size_t boltMost = render::boltSegments + render::boltSegments / boltGlowNarrow +
                                        render::boltSegments / boltGlowWide + 2 * render::boltChannels;
// Peak luminous intensity of the channel in candela per metre: the light that flashLights gives to the clouds, divided
// by about 4 km of luminous channel, times 3. The factor accounts for the duration: a real stroke lasts milliseconds,
// and this light is spread over about 250 ms.
inline constexpr double boltCandela = 3 * render::flashCandela / 4000.;

// Channel segments of the active flash and the glow around them. Empty without a flash. Uploaded every frame.
[[nodiscard]] inline std::vector<BoltPiece> boltPieces(const render::Storm& s, double seconds, glm::dvec3 eye, double unit = 1) {
    std::vector<BoltPiece> out;
    const glm::vec4 waves(flashWaves(s) * unit, 0);
    for (const auto& f : render::flashes(s, seconds - render::detail::flashLong, seconds)) {
        const double since = seconds - f.start, most = boltCandela / 1000 * s.look.strength * s.look.line * f.strength;
        if (!(render::flashGlow(f, since, s.look) > 1e-4) || !(most > 0))
            continue;
        out.clear(); // The last flash wins, as in flashLights.
        if (f.kind == render::FlashKind::inside)
            continue; // A flash inside the cloud draws its light alone, without a channel.
        // The channel decays faster than its light in the clouds, faint branches first.
        auto quick = f;
        const auto shine = [&](double after) {
            if (f.kind == render::FlashKind::crawler)
                quick.kind = render::FlashKind::bolt; // Each part of an arm lights up instantly, in sequence.
            const double glow = render::flashGlow(quick, since - after, s.look);
            return glow * glow;
        };
        const auto put = [&](glm::vec3 a, glm::vec3 b, double width, double light) {
            if (light > 1e-6 * most)
                out.push_back({glm::vec4(glm::vec3(glm::dvec3(a) - eye), width), glm::vec4(glm::vec3(glm::dvec3(b) - eye), 0), waves * float(light)});
        };
        const auto path = render::boltPath(s, f);
        for (const auto& p : path.pieces)
            put(p.from, p.to, s.look.width * (.2 + .8 * std::min(1.f, p.bright)), most * shine(p.after) * p.bright);
        // The glow has a narrow and a wide part. Both follow the channel in longer segments, the wide part in the
        // fewest because it covers many pixels. None is drawn inside the cloud, where the lit cloud replaces it.
        const float highest = f.kind == render::FlashKind::crawler ? s.top : s.base;
        for (const auto& [wide, step, share] : {std::tuple{120., boltGlowNarrow, .3}, std::tuple{1400., boltGlowWide, 1.}})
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
} // namespace raysynapse::gpu::detail
