#pragma once
// Atmosphere model of the open sky: scattering and extinction by height, transmittance along a beam, and conversion to
// display colour. raysynapse/device/shaders/open-sky.slang uses the same formulas, so CPU and GPU results agree. Requires
// only GLM. render/open-sky.hpp derives the coefficients from SkyAir.
//
// Light has three spectral channels at 610, 540 and 450 nm, each normalized by the solar spectrum above the atmosphere,
// so sunlight is 1, 1, 1. Three wavelengths and a matrix reproduce full-spectrum colours within visual tolerance. Using
// RGB primaries as wavelengths does not, and shifts twilight toward purple.
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace raysynapse::render::detail {
inline constexpr double skyPi = std::numbers::pi;
// Rows of the matrix from the three wavelengths to linear sRGB, fitted to 41-wavelength references over clean and hazy
// air and all sun elevations. Sunlight has luminance 1.
inline constexpr glm::dvec3 skyMeter[3]{{1.764135, -.728057, .075607}, {-.025007, 1.036933, -.040778}, {-.034611, -.042455, 1.034393}};
// The same with daylight white balance, used for drawing: a white surface in noon sunlight is neutral. Combines two
// Bradford adaptations: from D55 to D65, and from the white point of the three-wavelength approximation to that of real
// daylight with the same colour temperature. The second removes a constant green deficit on sunlit clouds and snow.
inline constexpr glm::dvec3 skyRows[3]{{1.673054, -0.783565, 0.065737}, {-0.017857, 1.065041, -0.043767}, {-0.033052, -0.039250, 1.170304}};
inline constexpr glm::dvec3 skyLuma{.2126, .7152, .0722};
using SkyRows = std::array<glm::dvec3, 3>;
inline constexpr SkyRows skyPlain{skyRows[0], skyRows[1], skyRows[2]};
// Scotopic response per wavelength, within four percent for all sky spectra, and the blue tint of its result after
// Jensen et al., Night Rendering (2000), with chromaticity x = y = 0.25. The luminance of sunlight is preserved.
inline constexpr glm::dvec3 nightEye{0, .59, .41}, nightBlue{.7062, .9899, 1.9657};
// Mean solar illuminance above the atmosphere, lux.
inline constexpr double sunLux = 132600;

// Converts spectral light to linear sRGB with gamut mapping. Out-of-gamut colours are desaturated at constant luminance
// and hue. `soft` is the fraction of the luminance below which the weakest channel is compressed smoothly and stays
// above zero, which avoids flat areas in strongly saturated sunsets. Mirrors skyColour in open-sky.slang.
inline glm::dvec3 skyColour(glm::dvec3 light, const SkyRows& rows = skyPlain, double soft = 0) {
    const glm::dvec3 c{glm::dot(rows[0], light), glm::dot(rows[1], light), glm::dot(rows[2], light)};
    const double y = std::max(0., glm::dot(c, skyLuma)), low = std::min(c.x, std::min(c.y, c.z)), knee = y * soft;
    if (soft > 0)
        return low < knee ? y + (c - y) * ((y - knee * (.4 + .6 * std::exp((low - knee) / std::max(1e-30, .6 * knee)))) / std::max(1e-30, y - low)) : c;
    return low < 0 ? glm::max(glm::dvec3(0), y + (c - y) * (y / std::max(1e-30, y - low))) : c;
}
// Spectral light that yields a given linear sRGB colour, for tinted sun or moon light.
inline glm::dvec3 skyWaves(glm::dvec3 colour) {
    // GLM matrices take columns.
    const auto rows = glm::transpose(glm::dmat3(skyRows[0], skyRows[1], skyRows[2]));
    return glm::max(glm::dvec3(0), glm::inverse(rows) * colour);
}
// The same as a per-wavelength scale. Exactly 1 for white.
inline glm::dvec3 tintWaves(glm::vec3 colour) {
    const auto white = skyColour(glm::dvec3(1));
    return skyWaves(glm::dvec3(colour) * white) / skyWaves(white);
}

// Haze phase function by droplet diameter in micrometres, as a mix of a Henyey-Greenstein and a Draine lobe. x: g of
// the narrow lobe, y: g of the wide Draine lobe, z: its alpha, w: its weight. From 5 micrometres on, monodisperse fog
// after Jendersie and d'Eon, An Approximate Mie Scattering Function for Fog and Cloud Rendering (2023). Dry haze is
// polydisperse: at .4 the values are fitted to Mie theory for the continental size distribution of Shettle and Fenn
// (1979), within 25 percent from 2 to 90 degrees.
inline glm::dvec4 hazeShape(double size) {
    const double d = std::clamp(size, .05, 50.), f = std::max(d, 5.);
    const glm::dvec4 fog{std::exp(-.0990567 / (f - 1.67154)), std::exp(-2.20679 / (f + 3.91029) - .428934), std::exp(3.62489 - 8.29288 / (f + 5.52825)),
                         std::exp(-.599085 / (f - .641583) - .665888)},
        land{.95, .55, 0, .95}, smoke{.95, .25, 0, 1};
    return d >= 5 ? fog : d > .4 ? glm::mix(land, fog, std::log(d / .4) / std::log(12.5)) : glm::mix(smoke, land, std::log(d / .05) / std::log(8.));
}
// Henyey-Greenstein phase function, 1/sr. c: cosine of the scattering angle.
inline double phaseWide(double c, double g) {
    const double k = std::max(1e-6, 1 + g * g - 2 * g * c);
    return (1 - g * g) / (4 * skyPi * k * std::sqrt(k));
}
inline double phaseHaze(double c, const glm::dvec4& s) {
    const double wide = phaseWide(c, s.y) * (1 + s.z * c * c) / (1 + s.z * (1 + 2 * s.y * s.y) / 3);
    return (1 - s.w) * phaseWide(c, s.x) + s.w * wide;
}
// Mean cosine of the scattering angle, in closed form from the moments of both lobes. 0 is isotropic, 1 forward.
inline double hazeForward(const glm::dvec4& s) {
    const double g = s.y, a = s.z, cube = .6 * g + .4 * g * g * g; // First and third moment of the cosine.
    return (1 - s.w) * s.x + s.w * (g + a * cube) / (1 + a * (1 + 2 * g * g) / 3);
}
// Haze extinction at 550 nm in 1/km from the meteorological visibility in kilometres, less the molecular part.
inline double hazeLoss(double visibility) { return std::max(0., 3 / std::max(1e-3, visibility) - .0116); }
// Haze extinction at the three wavelengths relative to 550 nm. `slope` is the Angstrom exponent: 1.3 for smoke and
// continental haze, near 0 for sea spray and dust.
inline glm::dvec3 hazeWaves(double slope) { return glm::pow(glm::dvec3(610, 540, 450) / 550., glm::dvec3(-slope)); }

// Atmosphere coefficients. Lengths in kilometres, coefficients in 1/km.
struct AirNumbers {
    glm::dvec3 molecules{7.4763e-3, 12.2867e-3, 25.9673e-3}; // Molecular scattering at sea level.
    double column = 8.515;                                   // Equivalent height of the atmosphere at sea level density.
    glm::dvec3 haze{0}, hazeLoss{0};                         // Haze scattering and extinction at sea level.
    double hazeHeight = 1.2;                                 // Scale height of the haze.
    double hazeTop = 1e4, hazeEdge = 1;                      // Top of the haze layer, and the inverse thickness of its edge.
    double hazeAbove = 0;                                    // Background haze above the layer, relative to sea level.
    double dust = 0;                                         // Peak scattering of stratospheric aerosol at 20 km.
    glm::dvec3 ozone{2.314e-3, 1.661e-3, .124e-3};           // Peak ozone absorption.
    double ozoneHeight = 25, ozoneWidth = 15;
    glm::dvec4 shape{0, 0, 0, 0};                            // See hazeShape.
    glm::dvec3 ground{.2};
    double radius = 6360, top = 100;
};
struct AirAt {
    glm::dvec3 molecules, haze, loss; // Scattering by each, and total extinction.
};
// Air density relative to sea level, within 3 percent of the standard atmosphere up to 80 km. A single exponential is
// three times too high at 40 km, the height that dominates twilight.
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

// Planet geometry, as in open-sky.slang. Avoids differences of squared radii to keep centimetre precision in the
// height.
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
    // Cosine of the zenith angle of the horizon.
    [[nodiscard]] double horizon(double h) const { return -std::sqrt(std::max(0., h * (2 * radius + h))) / (radius + h); }
};
// Transmittance from outside the atmosphere to height h along a direction with zenith cosine mu, as csThrough. 1 for a
// beam above the atmosphere that misses it.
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
        const double from = double(i) * i / (steps * steps), to = double(i + 1) * (i + 1) / (steps * steps); // Quadratic spacing, denser near h.
        depth += airAt(a, ball.height(h, mu, start + (end - start) * .5 * (from + to))).loss * ((end - start) * (to - from));
    }
    return glm::exp(-depth);
}
// The same for a disc that is partly occluded by the planet. Mirrors skyBeam.
inline glm::dvec3 airBeam(const AirNumbers& a, double h, double mu, double radius) {
    const double low = SkyBall{a.radius, a.top}.horizon(h), t = std::clamp((mu - low + radius) / (2 * radius), 0., 1.), seen = t * t * (3 - 2 * t);
    return seen > 0 ? seen * airThrough(a, h, std::max(mu, low + 1e-4)) : glm::dvec3(0);
}

// Atmospheric refraction in degrees at a true elevation in degrees. After Saemundsson. Fades out continuously below -1
// degree.
inline double skyLift(double height) {
    if (height > -1)
        return 1.02 / std::tan((height + 10.3 / (height + 5.11)) * skyPi / 180) / 60;
    return .646 * std::max(0., 1 - (-1 - height) / 4);
}
// Moonlight relative to a full moon, by phase angle in radians. After Krisciunas and Schaefer. Shadowing by surface
// relief reduces a half moon to about a tenth.
inline double moonPhase(double angle) {
    const double a = angle * 180 / skyPi;
    return std::pow(10., -.4 * (.026 * a + 4e-9 * a * a * a * a));
}
// Illuminance or radiance (per sr) relative to sunlight: the full moon above the atmosphere, a star of magnitude 0,
// airglow at the zenith and the brightest parts of the Milky Way. Stars are scaled by 1/4 and the Milky Way by 1/2,
// because a point source that fills a pixel appears brighter on a display. moonWaves is the spectral tint of moonlight.
inline constexpr double moonShare = .314 / sunLux, starShare = .25 * 2.54e-6 / sunLux, glowShare = 1.7e-4 / sunLux, galaxyShare = .5 * 6e-4 / sunLux;
inline constexpr glm::dvec3 moonWaves{1.06, .98, .85};
} // namespace raysynapse::render::detail
