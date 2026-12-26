#pragma once
// The air of the open sky in numbers: what it scatters and swallows by height, what it leaves of a beam, and the
// colours that come of it. engine/device/shaders/open-sky.slang works with the same numbers, so what the CPU says of
// the sun is what the picture shows. Needs GLM alone. render/open-sky.hpp makes them from the settings of a game.
//
// Light has three channels here that are not red, green and blue: 610, 540 and 450 nm, each beside what the sun sends
// of it, so 1, 1, 1 is sunlight above the air. Three wavelengths and a matrix give the colours of a whole spectrum
// within what an eye can tell. Red, green and blue used as wavelengths do not, and turn dusk purple.
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace engine::render::detail {
inline constexpr double skyPi = std::numbers::pi;
// Rows from the three wavelengths to linear sRGB, fitted to 41 wavelengths over clean and hazy air and all heights of
// the sun. Sunlight has the luminance 1.
inline constexpr glm::dvec3 skyMeter[3]{{1.764135, -.728057, .075607}, {-.025007, 1.036933, -.040778}, {-.034611, -.042455, 1.034393}};
// The same as a camera set to daylight takes it, which is what the sky is drawn with. A white wall in the sun of noon is
// white then, not yellow, and the sky is as blue as in a photograph. Two changes of white after Bradford in one: from D55
// to D65, and from the light that three wavelengths give to real daylight of the same warmth. Without the second, sunlit
// clouds and snow lack some green, by the same share at every height of the sun.
inline constexpr glm::dvec3 skyRows[3]{{1.673054, -0.783565, 0.065737}, {-0.017857, 1.065041, -0.043767}, {-0.033052, -0.039250, 1.170304}};
inline constexpr glm::dvec3 skyLuma{.2126, .7152, .0722};
using SkyRows = std::array<glm::dvec3, 3>;
inline constexpr SkyRows skyPlain{skyRows[0], skyRows[1], skyRows[2]};
// What an eye makes of faint light. Its rods see no colour. They take this much of each wavelength, within four
// percent for every sky, and blue counts for them where red does not. What they see looks blue, by as much as in
// Jensen and others, Night Rendering (2000), who measured x and y of a quarter each. Sunlight keeps its luminance.
inline constexpr glm::dvec3 nightEye{0, .59, .41}, nightBlue{.7062, .9899, 1.9657};
// Lux of the sun above the air at its mean distance, and what one lux is beside it.
inline constexpr double sunLux = 132600;

// The colour of light in the scene. The reddest light of a sunset lies outside of what red, green and blue can mix. It
// keeps its brightness and its hue. `soft` is for colours that a game made stronger: from that share of its brightness on
// the weakest channel falls more and more slowly and stops before zero, or a sunset ends in a flat yellow patch. Mirrors
// skyColour in open-sky.slang.
inline glm::dvec3 skyColour(glm::dvec3 light, const SkyRows& rows = skyPlain, double soft = 0) {
    const glm::dvec3 c{glm::dot(rows[0], light), glm::dot(rows[1], light), glm::dot(rows[2], light)};
    const double y = std::max(0., glm::dot(c, skyLuma)), low = std::min(c.x, std::min(c.y, c.z)), knee = y * soft;
    if (soft > 0)
        return low < knee ? y + (c - y) * ((y - knee * (.4 + .6 * std::exp((low - knee) / std::max(1e-30, .6 * knee)))) / std::max(1e-30, y - low)) : c;
    return low < 0 ? glm::max(glm::dvec3(0), y + (c - y) * (y / std::max(1e-30, y - low))) : c;
}
// Light at the three wavelengths that has a colour of the scene, for a sun or a moon that a game tints.
inline glm::dvec3 skyWaves(glm::dvec3 colour) {
    // GLM takes columns.
    const auto rows = glm::transpose(glm::dmat3(skyRows[0], skyRows[1], skyRows[2]));
    return glm::max(glm::dvec3(0), glm::inverse(rows) * colour);
}
// The same as a scale for light at the three wavelengths. A white one changes no bit.
inline glm::dvec3 tintWaves(glm::vec3 colour) {
    const auto white = skyColour(glm::dvec3(1));
    return skyWaves(glm::dvec3(colour) * white) / skyWaves(white);
}

// How haze scatters: the forwardness of its wide lobe and of its narrow one, how much the narrow one sends back, and
// its share. From the diameter of the droplets in micrometres: .1 to 1 for haze, 5 to 50 for fog. After Jendersie and
// d'Eon, An Approximate Mie Scattering Function for Fog and Cloud Rendering (2023).
inline glm::dvec4 hazeShape(double size) {
    const double d = std::clamp(size, .02, 50.), l = std::log(d);
    if (d <= .1)
        return {13.8 * d * d, 1.1456 * d * std::sin(9.29044 * d), 250, .252977 - 312.983 * std::pow(d, 4.3)};
    if (d < 1.5)
        return {.862 - .143 * l * l,
                .379685 * std::cos(1.19692 * std::cos((l - .238604) * (l + 1.00667) / (.507522 - .15677 * l)) + 1.37932 * l + .0625835) + .344213, 250,
                .146209 * std::cos(3.38707 * l + 2.11193) + .316072 + .0778917 * l};
    if (d < 5)
        return {.0604931 * std::log(l) + .940256, .500411 - .081287 / (-2 * l + std::tan(l) + 1.27551), 7.30354 * l + 6.31675,
                .026914 * (l - std::cos(5.68947 * (std::log(l) - .0292149))) + .376475};
    return {std::exp(-.0990567 / (d - 1.67154)), std::exp(-2.20679 / (d + 3.91029) - .428934), std::exp(3.62489 - 8.29288 / (d + 5.52825)),
            std::exp(-.599085 / (d - .641583) - .665888)};
}
// Henyey and Greenstein's lobe, for each steradian. c: cosine between the way of the light before and after.
inline double phaseWide(double c, double g) {
    const double k = std::max(1e-6, 1 + g * g - 2 * g * c);
    return (1 - g * g) / (4 * skyPi * k * std::sqrt(k));
}
inline double phaseHaze(double c, const glm::dvec4& s) {
    const double narrow = phaseWide(c, s.y) * (1 + s.z * c * c) / (1 + s.z * (1 + 2 * s.y * s.y) / 3);
    return (1 - s.w) * phaseWide(c, s.x) + s.w * narrow;
}
// The mean cosine of that: 0 scatters evenly, 1 straight on. In closed form, from the moments of the lobe.
inline double hazeForward(const glm::dvec4& s) {
    const double g = s.y, a = s.z, cube = .6 * g + .4 * g * g * g; // Mean cosine and mean cube of the cosine.
    return (1 - s.w) * s.x + s.w * (g + a * cube) / (1 + a * (1 + 2 * g * g) / 3);
}
// Extinction of haze for each kilometre at 550 nm, from the distance in kilometres at which a dark hill fades away. The
// air itself takes its part.
inline double hazeLoss(double visibility) { return std::max(0., 3 / std::max(1e-3, visibility) - .0116); }
// The same at the three wavelengths beside 550 nm. `slope`: 1.3 for smoke and haze over land, near 0 for sea and dust.
inline glm::dvec3 hazeWaves(double slope) { return glm::pow(glm::dvec3(610, 540, 450) / 550., glm::dvec3(-slope)); }

// The air of a planet, in kilometres.
struct AirNumbers {
    glm::dvec3 molecules{7.4763e-3, 12.2867e-3, 25.9673e-3}; // What it scatters at the sea.
    double column = 8.515;                                   // Kilometres of air as dense as at the sea.
    glm::dvec3 haze{0}, hazeLoss{0};                         // What haze scatters at the sea, and all that it takes.
    double hazeHeight = 1.2;                                 // Over which it thins to a third.
    double hazeTop = 1e4, hazeEdge = 1;                      // Where it ends, and 1 over the depth of that edge.
    double hazeAbove = 0;                                    // What the free air above has of it.
    double dust = 0;                                         // Scattered by thin dust 20 km up.
    glm::dvec3 ozone{2.314e-3, 1.661e-3, .124e-3};           // Swallowed where it is densest.
    double ozoneHeight = 25, ozoneWidth = 15;
    glm::dvec4 shape{0, 0, 0, 0};                            // See hazeShape.
    glm::dvec3 ground{.2};
    double radius = 6360, top = 100;
};
struct AirAt {
    glm::dvec3 molecules, haze, loss; // Scattered by each, and taken in all.
};
// Air by height as a share of that at the sea: the standard atmosphere within 3 percent up to 80 km. One exponential
// holds three times too much at 40 km, which is where dusk is lit.
inline double airDensity(double h, double column = 8.515) {
    h *= 8.515 / column;
    return std::exp(-h * (.07957132 + h * (.003909027 + h * (-7.667888e-5 + h * 4.64628e-7))));
}
inline double hazeDensity(const AirNumbers& a, double h) {
    const double edge = std::clamp((a.hazeTop - h) * a.hazeEdge + .5, 0., 1.);
    return std::exp(-h / a.hazeHeight) * edge * edge * (3 - 2 * edge) + a.hazeAbove * std::exp(-h / 8);
}
inline AirAt airAt(const AirNumbers& a, double h) {
    h = std::max(0., h);
    const double haze = hazeDensity(a, h), dust = a.dust * std::max(0., 1 - std::abs(h - 20) / 8);
    AirAt r;
    r.molecules = a.molecules * airDensity(h, a.column);
    r.haze = a.haze * haze + dust;
    r.loss = r.molecules + a.hazeLoss * haze + dust + a.ozone * std::max(0., 1 - std::abs(h - a.ozoneHeight) / a.ozoneWidth);
    return r;
}

// The planet as open-sky.slang has it. Never squares the radius, so a height of centimetres stays.
struct SkyBall {
    double radius, top;
    [[nodiscard]] double height(double h, double mu, double along) const {
        const double delta = h * (2 * radius + h) + along * (along + 2 * (radius + h) * mu);
        return delta / (radius + std::sqrt(std::max(0., radius * radius + delta)));
    }
    [[nodiscard]] double toTop(double h, double mu) const {
        const double b = (radius + h) * mu;
        return std::max(0., std::sqrt(std::max(0., b * b + (top - h) * (2 * radius + h + top))) - b);
    }
    // Cosine to the zenith of the horizon.
    [[nodiscard]] double horizon(double h) const { return -std::sqrt(std::max(0., h * (2 * radius + h))) / (radius + h); }
};
// Share of a beam from outside the air that reaches height h with the cosine mu to the zenith, like csThrough. From
// above the air a beam that misses it stays whole.
inline glm::dvec3 airThrough(const AirNumbers& a, double h, double mu) {
    const SkyBall ball{a.radius, a.top};
    double start = 0;
    if (h > a.top) {
        const double b = (a.radius + h) * mu, over = (h - a.top) * (2 * a.radius + h + a.top), room = b * b - over;
        if (b >= 0 || room <= 0)
            return glm::dvec3(1);
        start = over / (-b + std::sqrt(room));
    }
    const double end = std::max(start, ball.toTop(h, mu));
    glm::dvec3 depth(0);
    constexpr int steps = 40;
    for (int i = 0; i < steps; ++i) {
        const double from = double(i) * i / (steps * steps), to = double(i + 1) * (i + 1) / (steps * steps); // Finer where the beam arrives.
        depth += airAt(a, ball.height(h, mu, start + (end - start) * .5 * (from + to))).loss * ((end - start) * (to - from));
    }
    return glm::exp(-depth);
}
// The same for a disc, which the planet hides bit by bit. Mirrors skyBeam.
inline glm::dvec3 airBeam(const AirNumbers& a, double h, double mu, double radius) {
    const double low = SkyBall{a.radius, a.top}.horizon(h), t = std::clamp((mu - low + radius) / (2 * radius), 0., 1.), seen = t * t * (3 - 2 * t);
    return seen > 0 ? seen * airThrough(a, h, std::max(mu, low + 1e-4)) : glm::dvec3(0);
}

// How far the air lifts what stands at a true height above the horizon, in degrees. After Saemundsson. Below, where
// nobody sees it, it fades away without a step.
inline double skyLift(double height) {
    if (height > -1)
        return 1.02 / std::tan((height + 10.3 / (height + 5.11)) * skyPi / 180) / 60;
    return .646 * std::max(0., 1 - (-1 - height) / 4);
}
// Light of the moon beside a full one, by the angle at the moon between sun and earth. After Krisciunas and Schaefer. A
// half moon gives a tenth, not a half, because it hides its light in the shadows of its ground.
inline double moonPhase(double angle) {
    const double a = angle * 180 / skyPi;
    return std::pow(10., -.4 * (.026 * a + 4e-9 * a * a * a * a));
}
// Beside sunlight: a full moon above the air, and its colour at the three wavelengths. A star of magnitude 0, then for
// each steradian the glow of the air at night overhead and the brightest parts of the milky way. Stars have a quarter
// of their light and the milky way half of it: on a screen a point fills a pixel, which stands out more than it does
// to an eye. A camera that looks for a minute shows four times as much.
inline constexpr double moonShare = .314 / sunLux, starShare = .25 * 2.54e-6 / sunLux, glowShare = 1.7e-4 / sunLux, galaxyShare = .5 * 6e-4 / sunLux;
inline constexpr glm::dvec3 moonWaves{1.06, .98, .85};
} // namespace engine::render::detail
