#pragma once

// Material lobes beyond the stock surface: transmission with an optional volume, sheen,
// glTF anisotropy, specular strength and colour, and the index of refraction. Values follow
// the Khronos KHR_materials_* definitions. A default MaterialLobes draws exactly the stock
// surface. The photometric Pipeline draws the lobes only with Quality::lobes. See
// docs/surfaces.md#glass-cloth-and-brushed-metal.
//
// The double-precision functions below mirror engine/device/shaders/lobes.slang term for
// term. Tests and readback hosts use them as the CPU reference.

#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace engine::render {
#include "sheen-albedo.inl"

struct MaterialLobes {
    // KHR_materials_transmission. Fraction of the dielectric base that lets light through, 0-1.
    // Transmitted light is tinted by the base colour.
    float transmission = 0;
    // KHR_materials_ior. Index of refraction, 1-5. 1.5 gives the stock 4% reflectance.
    float ior = 1.5f;
    // KHR_materials_volume. Thickness in mesh units (0 is thin-walled, up to 1000), scaled by
    // the node transform. Light travelling attenuationDistance metres (world space, > 0,
    // infinite by default) inside turns to attenuationColour (linear, each 0-1).
    float thickness = 0;
    glm::vec3 attenuationColour{1};
    float attenuationDistance = std::numeric_limits<float>::infinity();
    // KHR_materials_sheen. Linear colour, each 0-1, and roughness 0-1.
    glm::vec3 sheenColour{0};
    float sheenRoughness = 0;
    // KHR_materials_specular. Strength 0-1 and linear F0 colour, each 0-1.
    float specular = 1;
    glm::vec3 specularColour{1};
    // KHR_materials_anisotropy. Strength 0-1 and radians counter-clockwise from the tangent.
    // Highlights stretch to alpha mix(roughness^2, 1, strength^2) along the direction.
    float anisotropy = 0, anisotropyRotation = 0;
    // Optional maps, scene texture indices or -1, sampled with the base colour's UVs and
    // multiplied into the factors as glTF does: transmission by red, sheen colour by RGB
    // (sRGB), sheen roughness by alpha, specular by alpha, specular colour by RGB (sRGB), and
    // anisotropy by blue with red and green as a tangent-space direction (linear, 0.5 is 0).
    // Quality::lobes binds four packed or six independent maps. Shadows use the factors.
    int transmissionMap = -1, sheenColourMap = -1, sheenRoughnessMap = -1, anisotropyMap = -1,
        specularMap = -1, specularColourMap = -1;
    // KHR_materials_clearcoat. Material::coat is the strength. A roughness of 0-1 gives the coat a
    // surface of its own: this roughness and the smooth normal of the mesh, so a rough or flaked
    // base keeps a clear reflection on top. At -1 the coat follows the roughness and the normal
    // map of the base, as without Quality::lobes.
    float coatRoughness = -1;
    // Maps of a coat with its own surface: strength by red, roughness by green and a
    // tangent-space normal (linear) scaled by coatNormalScale. One texture can hold the first two.
    int coatMap = -1, coatRoughnessMap = -1, coatNormalMap = -1;
    float coatNormalScale = 1;
    // Light that enters and leaves beside the point where it came in, as in skin, wax and marble.
    // scatter is the share of the diffuse light that does so, 0-1. scatterDistance is how far red,
    // green and blue spread, in metres: half of the light leaves within one and a half times that.
    // With thickness above zero, light behind the surface also shines through it, less the thicker
    // it is. A material scatters light or transmits it, not both.
    float scatter = 0;
    glm::vec3 scatterDistance{.001f};
    // Optional map (linear): scatter by red, thickness by green.
    int scatterMap = -1;

    // True when any lobe differs from the stock surface.
    [[nodiscard]] bool active() const {
        return transmission > 0 || ior != 1.5f || glm::any(glm::notEqual(sheenColour, glm::vec3(0))) ||
               specular != 1 || glm::any(glm::notEqual(specularColour, glm::vec3(1))) || anisotropy > 0 ||
               specularMap >= 0 || specularColourMap >= 0 || coatRoughness >= 0 || scatter > 0;
    }
    static constexpr std::size_t mapCount = 10;
    [[nodiscard]] std::array<int, mapCount> maps() const {
        return {transmissionMap,   sheenColourMap, sheenRoughnessMap, anisotropyMap, specularMap,
                specularColourMap, coatMap,        coatRoughnessMap,  coatNormalMap, scatterMap};
    }
    // The same maps, to rebase them when a scene's textures move, as albedo, normal and orm do.
    [[nodiscard]] std::array<int*, mapCount> mapSlots() {
        return {&transmissionMap,   &sheenColourMap, &sheenRoughnessMap, &anisotropyMap, &specularMap,
                &specularColourMap, &coatMap,        &coatRoughnessMap,  &coatNormalMap, &scatterMap};
    }
    static constexpr std::array<const char*, mapCount> mapNames{
        "transmissionMap",   "sheenColourMap", "sheenRoughnessMap", "anisotropyMap", "specularMap",
        "specularColourMap", "coatMap",        "coatRoughnessMap",  "coatNormalMap", "scatterMap"};
    bool operator==(const MaterialLobes&) const = default;
};

namespace lobes {
inline bool unit(float x) { return x >= 0 && x <= 1; }
inline bool unit(glm::vec3 x) { return unit(x.x) && unit(x.y) && unit(x.z); }

// Throws std::invalid_argument naming the material and the field.
inline void validate(const MaterialLobes& l, const std::string& material) {
    const auto fail = [&](const char* field) {
        throw std::invalid_argument("Material '" + material + "': invalid MaterialLobes::" + field);
    };
    if (!unit(l.transmission))
        fail("transmission (0-1)");
    if (!(l.ior >= 1 && l.ior <= 5))
        fail("ior (1-5)");
    if (!(l.thickness >= 0 && l.thickness <= 1000))
        fail("thickness (0-1000 mesh units)");
    if (!unit(l.attenuationColour))
        fail("attenuationColour (each 0-1)");
    if (!(l.attenuationDistance > 0)) // Infinity is allowed, NaN is not.
        fail("attenuationDistance (> 0 metres)");
    if (!unit(l.sheenColour))
        fail("sheenColour (each 0-1)");
    if (!unit(l.sheenRoughness))
        fail("sheenRoughness (0-1)");
    if (!unit(l.specular))
        fail("specular (0-1)");
    if (!unit(l.specularColour))
        fail("specularColour (each 0-1)");
    if (!unit(l.anisotropy))
        fail("anisotropy (0-1)");
    if (!std::isfinite(l.anisotropyRotation))
        fail("anisotropyRotation (finite radians)");
    if (l.coatRoughness != -1 && !unit(l.coatRoughness))
        fail("coatRoughness (0-1, or -1 to follow the base)");
    if (!(std::abs(l.coatNormalScale) <= 1000))
        fail("coatNormalScale (-1000 to 1000)");
    if (l.coatRoughness < 0 && (l.coatMap >= 0 || l.coatRoughnessMap >= 0 || l.coatNormalMap >= 0))
        fail("coatRoughness (coat maps need a coat with its own roughness, 0-1)");
    if (!unit(l.scatter))
        fail("scatter (0-1)");
    for (int c = 0; c < 3; ++c)
        if (!(l.scatterDistance[c] >= 1e-6f && l.scatterDistance[c] <= 1))
            fail("scatterDistance (each 0.000001 to 1 metre)");
    if (l.scatter > 0 && (l.transmission > 0 || l.transmissionMap >= 0))
        fail("scatter (a material scatters light or transmits it: set scatter or transmission to 0)");
    if (l.scatterMap >= 0 && !(l.scatter > 0))
        fail("scatterMap (needs scatter above 0)");
    const auto maps = l.maps();
    for (size_t i = 0; i < maps.size(); ++i)
        if (maps[i] < -1)
            fail((std::string(MaterialLobes::mapNames[i]) + " (-1 or a texture)").c_str());
}

// The lobes a pixel draws with, given the map texels in MaterialLobes::maps() order as
// linear RGBA (colour maps decoded from sRGB). Mirrors lobeMaps in lobes.slang. The glTF
// anisotropy direction turns the rotation and blue scales the strength. The coat strength (red of
// coatMap) scales Material::coat and the coat normal turns lobes::Frame::coat, so the caller
// applies those two.
inline MaterialLobes sampled(MaterialLobes l, const std::array<glm::vec4, MaterialLobes::mapCount>& texel) {
    l.transmission *= texel[0].r;
    l.sheenColour *= glm::vec3(texel[1]);
    l.sheenRoughness *= texel[2].a;
    glm::vec2 d = glm::vec2(texel[3]) * 2.f - 1.f;
    if (glm::dot(d, d) > 1e-8f)
        l.anisotropyRotation += std::atan2(d.y, d.x);
    l.anisotropy *= texel[3].b;
    l.specular *= texel[4].a;
    l.specularColour *= glm::vec3(texel[5]);
    if (l.coatRoughnessMap >= 0)
        l.coatRoughness *= texel[7].g;
    if (l.scatterMap >= 0) {
        l.scatter *= texel[9].r;
        l.thickness *= texel[9].g;
    }
    for (int* map : l.mapSlots())
        *map = -1;
    return l;
}

// IEEE half, round to nearest even.
inline std::uint16_t half(float value) {
    const auto bits = std::bit_cast<std::uint32_t>(value);
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    const std::uint32_t magnitude = bits & 0x7fffffffu;
    if (magnitude >= 0x7f800000u) // Infinity or NaN
        return static_cast<std::uint16_t>(sign | 0x7c00u | (magnitude > 0x7f800000u ? 0x200u : 0u));
    if (magnitude >= 0x477ff000u) // Rounds above 65504
        return static_cast<std::uint16_t>(sign | 0x7c00u);
    if (magnitude < 0x38800000u) { // Subnormal half or zero
        const float scaled = std::bit_cast<float>(magnitude) * 16777216.f; // 2^24
        return static_cast<std::uint16_t>(sign | static_cast<std::uint32_t>(std::nearbyint(scaled)));
    }
    const std::uint32_t rebased = magnitude - 0x38000000u;
    const std::uint32_t rounded = rebased + 0xfffu + ((rebased >> 13) & 1u);
    return static_cast<std::uint16_t>(sign | (rounded >> 13));
}
inline float fromHalf(std::uint16_t h) {
    const std::uint32_t sign = (h & 0x8000u) << 16;
    const std::uint32_t exponent = (h >> 10) & 31u, mantissa = h & 1023u;
    if (exponent == 0)
        return (sign ? -1.f : 1.f) * float(mantissa) / 16777216.f;
    if (exponent == 31)
        return std::bit_cast<float>(sign | 0x7f800000u | (mantissa << 13));
    return std::bit_cast<float>(sign | ((exponent + 112u) << 23) | (mantissa << 13));
}

// A colour as three 10-bit square roots, so dark tints keep their hue. The word travels as a
// float: bit 30 is the opposite of bit 29, so it is never a NaN, nor a denormal a GPU may flush.
inline std::uint32_t packColour(glm::vec3 c) {
    std::uint32_t word = 0;
    for (int i = 0; i < 3; ++i)
        word |= std::uint32_t(std::lround(std::sqrt(std::clamp(c[i], 0.f, 1.f)) * 1023.f)) << (10 * i);
    return word | (~word & 0x20000000u) << 1;
}
inline glm::dvec3 unpackColour(std::uint32_t word) {
    glm::dvec3 c;
    for (int i = 0; i < 3; ++i)
        c[i] = (word >> (10 * i) & 1023u) / 1023.0;
    return c * c;
}

// What the shader receives: two colours in one word each, then five words of two halves.
struct Packed {
    std::array<std::uint32_t, 7> words{};
};

// Absorption per metre from the glTF attenuation pair. Zero for an infinite distance.
inline glm::vec3 absorption(const MaterialLobes& l) {
    glm::vec3 sigma(0);
    if (std::isinf(l.attenuationDistance))
        return sigma;
    for (int c = 0; c < 3; ++c)
        sigma[c] = -std::log(std::max(l.attenuationColour[c], 1e-6f)) / l.attenuationDistance;
    return glm::min(sigma, glm::vec3(65504));
}

// The blur knows this many different scatterDistance values in one frame.
inline constexpr unsigned scatterProfiles = 16;
// Number of a material's distances in `list`, which grows by them when they are new. Once the list
// is full, a further material is blurred like the closest one.
inline unsigned scatterProfile(std::vector<glm::vec3>& list, const MaterialLobes& l) {
    if (!(l.scatter > 0))
        return 0;
    unsigned best = 0;
    float least = std::numeric_limits<float>::infinity();
    for (unsigned i = 0; i < list.size(); ++i) {
        const auto ratio = glm::abs(glm::log(list[i] / l.scatterDistance));
        if (const float away = ratio.x + ratio.y + ratio.z; away < least)
            least = away, best = i;
    }
    if (least == 0 || list.size() >= scatterProfiles)
        return best;
    list.push_back(l.scatterDistance);
    return unsigned(list.size() - 1);
}

// The blur of scattered light runs along one axis of the picture and then the other. One light in
// the middle of a flat surface leaves scatterThrough's glow around it. Summed along one axis that
// glow has this share beyond `x` on one side, for a distance of one.
inline double scatterBeyond(double x) {
    constexpr double pi = 3.14159265358979323846;
    // The integral of the Bessel function K0 as one of exp(-x cosh u) / cosh u.
    const auto one = [](double rate) {
        constexpr double step = .1;
        double sum = .5 * std::exp(-rate);
        for (int i = 1; i <= 200; ++i) {
            const double c = std::cosh(i * step);
            if (rate * c > 40)
                break;
            sum += std::exp(-rate * c) / c;
        }
        return sum * step / pi;
    };
    return .25 * one(x) + .75 * one(x / 3);
}
// Taps on each side of the centre, as scatter.slang.
inline constexpr unsigned scatterTaps = 6;
// Weights by colour, and the offset in metres in w, of the centre and then of the taps on one side.
// The taps lie where the widest colour needs them. Each stands for the light around it, so the shader
// reads it from a copy of the light that is about as coarse as the space between taps.
inline std::array<glm::vec4, scatterTaps + 1> scatterKernel(glm::vec3 distance) {
    constexpr std::array edges{.1511, .6135, 1.2972, 2.3072, 3.8926, 6.8364};
    constexpr std::array middles{.355, .9196, 1.7453, 2.9913, 5.0601, 9.4991};
    const double widest = std::max({distance.r, distance.g, distance.b});
    std::array<glm::vec4, scatterTaps + 1> kernel{};
    for (unsigned i = 0; i < scatterTaps; ++i)
        kernel[i + 1].w = float(middles[i] * widest);
    for (int c = 0; c < 3; ++c) {
        const double ratio = widest / distance[c];
        double outside = scatterBeyond(edges[0] * ratio);
        kernel[0][c] = float(1 - 2 * outside);
        for (unsigned i = 0; i < scatterTaps; ++i) {
            const double next = i + 1 < scatterTaps ? scatterBeyond(edges[i + 1] * ratio) : 0;
            kernel[i + 1][c] = float(outside - next);
            outside = next;
        }
    }
    return kernel;
}

inline Packed pack(const MaterialLobes& l, unsigned profile = 0) {
    const auto two = [](float a, float b) { return std::uint32_t(half(a)) | (std::uint32_t(half(b)) << 16); };
    // Scattering takes the place of transmission: distances instead of absorption, and a negative
    // number that holds the profile and, as its fraction, the share. A half keeps both apart.
    const bool scatters = l.scatter > 0;
    const float share = float(profile) + l.scatter * (127.f / 128);
    const auto sigma = scatters ? l.scatterDistance : absorption(l);
    // The sign of the index selects glTF anisotropy for Instance::detail.xy. The signs of the
    // sheen roughness, the specular strength and the last absorption say which coat maps are
    // there: strength, roughness and normal. A texture that holds only one of the first two may
    // carry anything in the other channel.
    const float ior = l.anisotropy > 0 ? -l.ior : l.ior;
    const float sheen = std::copysign(l.sheenRoughness, l.coatMap >= 0 ? -1.f : 1.f);
    const float specular = std::copysign(l.specular, l.coatRoughnessMap >= 0 ? -1.f : 1.f);
    const float blue = std::copysign(sigma.b, l.coatNormalMap >= 0 ? -1.f : 1.f);
    // The shader draws every roughness below 0.072 alike. Keep zero out of the high half.
    const float coat = l.coatRoughness < 0 ? -1.f : std::max(l.coatRoughness, .001f);
    return {{packColour(l.sheenColour), two(sheen, coat), two(scatters ? -share : l.transmission, ior),
             two(l.thickness, specular), two(sigma.r, sigma.g), two(blue, l.coatNormalScale),
             packColour(l.specularColour)}};
}

// Instance lanes the stock programs never read: the affine column and the projective row
// of the normal transform. Host shaders own the column, so a host shader cannot use lobes.
template <class Matrix> void store(const Packed& p, Matrix& inverseTranspose) {
    for (int i = 0; i < 4; ++i)
        inverseTranspose[3][i] = std::bit_cast<float>(p.words[size_t(i)]);
    for (int i = 0; i < 3; ++i)
        inverseTranspose[i][3] = std::bit_cast<float>(p.words[size_t(4 + i)]);
}

// The values the shader decodes, as doubles.
struct Decoded {
    glm::dvec3 sheen{0}, sigma{0}, specularColour{1};
    glm::dvec3 scatterDistance{0}; // Metres. Zero without scattering.
    double scatter = 0;
    unsigned scatterProfile = 0;
    double sheenRoughness = 0, transmission = 0, ior = 1.5, thickness = 0, specular = 1;
    double coatRoughness = -1, coatNormalScale = 1; // Below zero the coat follows the base.
    bool gltfAnisotropy = false, coatMapped = false, coatRoughnessMapped = false, coatNormalMapped = false;
};
inline Decoded decode(const Packed& p) {
    const auto lo = [&](int i) { return double(fromHalf(std::uint16_t(p.words[size_t(i)] & 0xffffu))); };
    const auto hi = [&](int i) { return double(fromHalf(std::uint16_t(p.words[size_t(i)] >> 16))); };
    Decoded d;
    d.sheen = unpackColour(p.words[0]);
    d.sheenRoughness = std::abs(lo(1));
    d.coatMapped = std::signbit(lo(1));
    d.coatRoughness = hi(1);
    d.transmission = std::max(0.0, lo(2));
    d.scatterProfile = unsigned(std::max(0.0, -lo(2)));
    d.scatter = std::max(0.0, (-lo(2) - d.scatterProfile) * (128.0 / 127));
    d.ior = std::abs(hi(2));
    d.gltfAnisotropy = hi(2) < 0;
    d.thickness = lo(3);
    d.specular = std::abs(hi(3));
    d.coatRoughnessMapped = std::signbit(hi(3));
    (d.scatter > 0 ? d.scatterDistance : d.sigma) = glm::dvec3(lo(4), hi(4), std::abs(lo(5)));
    d.coatNormalMapped = std::signbit(lo(5));
    d.coatNormalScale = hi(5);
    d.specularColour = unpackColour(p.words[6]);
    return d;
}

constexpr double pi = 3.14159265358979323846;
inline double square(double x) { return x * x; }
inline double pow5(double x) { return x * x * x * x * x; }
inline double max3(glm::dvec3 v) { return std::max(v.x, std::max(v.y, v.z)); }
inline double saturate(double x) { return std::clamp(x, 0.0, 1.0); }

// Dielectric F0 from KHR_materials_ior and _specular. F90 is the specular strength.
inline glm::dvec3 dielectricF0(const Decoded& l) {
    return glm::min(square((l.ior - 1) / (l.ior + 1)) * l.specularColour, glm::dvec3(1)) * l.specular;
}

// Dielectric Fresnel at the cosine lh between light and half vector: Schlick from F0 to the
// specular strength, the KHR_materials_specular definition.
inline glm::dvec3 dielectricFresnel(const Decoded& l, double lh) {
    const auto f0 = dielectricF0(l);
    return f0 + (l.specular - f0) * pow5(1 - saturate(lh));
}

// Sheen directional albedo, bilinear in (sqrt(cos), roughness) like the shader.
inline double sheenAlbedoAt(double cosine, double roughness) {
    const double x = std::sqrt(saturate(cosine)) * 31, y = saturate(roughness) * 31;
    const int i = std::min(int(x), 30), j = std::min(int(y), 30);
    const double fx = x - i, fy = y - j;
    const auto at = [](int a, int b) { return double(sheenAlbedo[b * 32 + a]); };
    return (at(i, j) * (1 - fx) + at(i + 1, j) * fx) * (1 - fy) + (at(i, j + 1) * (1 - fx) + at(i + 1, j + 1) * fx) * fy;
}
inline double charlieDistribution(double nh, double roughness) {
    const double alpha = square(std::max(roughness, .072)), inverse = 1 / alpha;
    return (2 + inverse) * std::pow(std::max(0.0, 1 - nh * nh), inverse * .5) / (2 * pi);
}
inline double charlieL(double x, double alpha) {
    const double t = square(1 - alpha);
    const auto mix = [&](double a, double b) { return a + (b - a) * t; };
    return mix(21.5473, 25.3245) / (1 + mix(3.82987, 3.32435) * std::pow(x, mix(0.19823, 0.16801))) +
           mix(-1.97760, -1.27393) * x + mix(-4.32054, -4.85967);
}
inline double charlieLambda(double cosine, double alpha) {
    return std::abs(cosine) < .5 ? std::exp(charlieL(cosine, alpha))
                                 : std::exp(2 * charlieL(.5, alpha) - charlieL(1 - cosine, alpha));
}
// Light-side terminator softening, Estevez and Kulla 2017 eq. 4: Lambda(cos)^(1 + 2(1 - cos)^8).
// It is the one non-reciprocal step. Pass soften = false for the reciprocal core term.
inline double charlieLightLambda(double nl, double alpha, bool soften = true) {
    const double lambda = charlieLambda(nl, alpha);
    return soften ? std::pow(lambda, 1 + 2 * std::pow(1 - nl, 8)) : lambda;
}
// Charlie sheen BRDF times the cosine nl. nv and nl are already clamped like the shader.
inline double sheenTerm(double nv, double nl, double nh, double roughness, bool soften = true) {
    const double alpha = square(std::max(roughness, .072));
    const double visibility =
        1 / ((1 + charlieLambda(nv, alpha) + charlieLightLambda(nl, alpha, soften)) * 4 * nv);
    // Keep the sheen albedo at or below one where the fitted visibility exceeds it, the same
    // way for both directions so the core term stays reciprocal.
    const double peak = std::max({1.0, sheenAlbedoAt(nv, roughness), sheenAlbedoAt(nl, roughness)});
    return charlieDistribution(nh, roughness) * visibility / peak;
}
inline double sheenScale(const Decoded& l, double nv, double nl) {
    const double peak = max3(l.sheen);
    return std::max(0.0, std::min(1 - peak * sheenAlbedoAt(nv, l.sheenRoughness),
                                  1 - peak * sheenAlbedoAt(nl, l.sheenRoughness)));
}

// Directional albedo fit of the 4% GGX dielectric from surface.slang, as a weight on F90 - F0.
inline double fresnelFit(double cosine, double alpha) {
    const double a2 = alpha * alpha, edge = pow5(1 - cosine), span = cosine + 3.5 * alpha;
    return edge * span / (span + a2 * (12 + 38 * (edge + alpha)));
}
// Share of the dielectric base left for diffuse and transmission after the specular layer.
inline double dielectricRemainder(const Decoded& l, double cosine, double alpha) {
    const double peak = max3(dielectricF0(l));
    return (1 - peak) - (l.specular - peak) * fresnelFit(cosine, alpha);
}

// glTF anisotropy as the stock brush: geometric-mean alpha and a stretch along the axis.
struct Brush {
    double alpha, stretch;
};
inline Brush gltfBrush(double roughness, double strength) {
    const double alpha = square(std::max(.072, roughness));
    const double along = alpha + (1 - alpha) * square(strength);
    return {std::sqrt(along * alpha), std::sqrt(along / alpha)};
}

// Scattering after Christensen and Burley, "Approximate Reflectance Profiles for Efficient
// Subsurface Scattering" (2015). Light that enters at a point leaves at distance r with the density
// (exp(-r/d) + exp(-r/3d)) / (8 pi d r), which adds up to one.
//
// Share of the light that crosses `metres` of the material, for each colour. The part that a thin
// ear or leaf lets through.
inline glm::dvec3 scatterThrough(glm::dvec3 distance, double metres) {
    return .25 * glm::exp(-metres / distance) + .75 * glm::exp(-metres / (3.0 * distance));
}
// Share of the diffuse reflection that such a thin body keeps. The rest has left on the far side. Both
// are within about a tenth of light traced through a sheet, for every colour up to two distances thick.
inline glm::dvec3 scatterKept(glm::dvec3 distance, double metres, glm::dvec3 pigment) {
    return 1.0 - glm::mix(scatterThrough(distance, 2 * metres), scatterThrough(distance, metres),
                          glm::pow(pigment, glm::dvec3(4)));
}
// Lambert's cosine with its shadow edge spread over -width to width, which keeps the light. It
// stands in for the blur where that does not run. width = 0 is the cosine itself.
inline double scatterCosine(double cosine, double width) {
    if (cosine >= width)
        return std::max(cosine, 0.0);
    return cosine <= -width ? 0 : square(cosine + width) / (4 * width);
}
// Width of that edge on a surface that turns by `curvature` radians a metre. It stops at half for the
// widest colour: in a tighter bend the triangles of the mesh would show.
inline glm::dvec3 scatterWidth(glm::dvec3 distance, double curvature) {
    return distance * std::min(2.5 * curvature, .5 / std::max(max3(distance), 1e-9));
}

struct Frame {
    glm::dvec3 n, t, b;    // Shading normal and the brush axis pair. Ignored when stretch is 0.
    glm::dvec3 coat{0};    // Normal of a coat with its own surface. Zero: the shading normal.
    glm::dvec3 spread{0};  // scatterWidth of a scattering surface that is not blurred.
    double depth = 0;      // Metres of a scattering body that light from behind crosses. Zero: none.
};
// GGX alpha squared of the coat: its own roughness, or sharper than the base it follows.
inline double coatAlpha2(const Decoded& l, double roughness) {
    if (l.coatRoughness >= 0)
        return square(square(std::max(.072, l.coatRoughness)));
    const double alpha = square(std::max(.072, roughness));
    return std::max(.00042, .35 * alpha * alpha);
}
// Share of the light that a rough mirror loses because one bounce of it hits the surface again. A
// fit of the GGX albedo, at most 1.2% too bright and 6% too dark, as lobes.slang.
inline double mirrorLoss(double cosine, double alpha) {
    const double t = alpha / (alpha + cosine);
    return std::clamp(alpha * (alpha * (1.917 - .8962 * alpha) - .1391 * cosine) +
                          t * (.1714 - 1.171 * alpha * t),
                      0.0, .75);
}
// Share of light the coat passes at a cosine. Its reflectance at normal incidence is 4%.
inline double coatTransmission(double cosine, double filmA2) {
    return .96 * (1 - fresnelFit(cosine, std::sqrt(filmA2)));
}
// Mirror of lobeBrdf in lobes.slang, times the cosine. With glTF anisotropy pass
// roughness = sqrt(gltfBrush().alpha) and its stretch.
inline glm::dvec3 brdf(glm::dvec3 pigment, double roughness, double metal, const Frame& frame, glm::dvec3 v,
                       glm::dvec3 l, double coat, double stretch, const Decoded& lobe, bool soften = true) {
    const auto sum = l + v; // Zero with the light right behind a thin body.
    const auto h = sum / std::sqrt(std::max(glm::dot(sum, sum), 1e-16));
    const double nl = saturate(glm::dot(frame.n, l)), nv = std::max(glm::dot(frame.n, v), .001);
    const double nh = saturate(glm::dot(frame.n, h));
    const double alpha = square(std::max(.072, roughness)), a2 = alpha * alpha;
    const double nh2 = nh * nh, lh = saturate(glm::dot(h, l));
    double d = a2 / (pi * square((1 - nh2) + nh2 * a2));
    double masking =
        .5 / std::max(.00001, nl * std::sqrt(nv * nv * (1 - a2) + a2) + nv * std::sqrt(nl * nl * (1 - a2) + a2));
    if (stretch > 0) {
        const auto axes = [&](glm::dvec3 x) { return glm::dvec2(glm::dot(x, frame.t), glm::dot(x, frame.b)); };
        const glm::dvec2 s = axes(h) / glm::dvec2(stretch, 1 / stretch);
        d = square(alpha) / (pi * std::max(1e-12, square(glm::dot(s, s) + square(nh * alpha))));
        const auto projected = [&](glm::dvec3 x, double nx) {
            const glm::dvec2 q = axes(x) * glm::dvec2(stretch, 1 / stretch) * alpha;
            return std::sqrt(glm::dot(q, q) + nx * nx);
        };
        masking = .5 / std::max(.00001, nl * projected(v, nv) + nv * projected(l, nl));
    }
    const auto f0 = dielectricF0(lobe);
    const double w = pow5(1 - lh);
    glm::dvec3 f = glm::mix(dielectricFresnel(lobe, lh), pigment + (1.0 - pigment) * w, metal);
    if (coat > 0 && lobe.coatRoughness >= 0 && metal > 0) {
        // The bounces after the first give a rough metal its lost light back, tinted once more.
        // A brushed one loses less: count its smoother direction.
        const double lost = mirrorLoss(nv, alpha / std::max(stretch, 1.0));
        f *= 1.0 + pigment * (saturate(4 * coat) * metal * lost / (1 - lost));
    }
    const double cosine = std::min(nl, nv);
    const double remainder = (1 - max3(f0)) - (lobe.specular - max3(f0)) * fresnelFit(cosine, alpha);
    // A thin body sends back less: part of the light leaves on the far side.
    glm::dvec3 kept((1 - metal) * (1 - lobe.transmission) * remainder / pi);
    if (lobe.scatter > 0 && frame.depth > 0)
        kept *= glm::mix(glm::dvec3(1), scatterKept(lobe.scatterDistance, frame.depth, pigment), lobe.scatter);
    glm::dvec3 base = pigment * kept + f * (masking * d);
    glm::dvec3 soft(0), back(0);
    if (lobe.scatter > 0) {
        // Light past the shadow edge came in where the surface still faced the lamp.
        const double x = glm::dot(frame.n, l), share = (1 - metal) * lobe.scatter / pi;
        if (frame.spread.x > 0)
            for (int c = 0; c < 3; ++c)
                soft[c] = scatterCosine(x, frame.spread[c]) - nl;
        soft *= pigment * (share * ((1 - max3(f0)) -
                                    (lobe.specular - max3(f0)) * fresnelFit(std::min(std::max(nl, .25), nv), alpha)));
        // Light behind a thin body shines through it. Such a body is round, so some of its far side is
        // lit when this side stands edge on.
        if (frame.depth > 0)
            back = scatterThrough(lobe.scatterDistance, frame.depth) * (share * scatterCosine(-x, .5));
    }
    if (max3(lobe.sheen) > 0) {
        const double sheen =
            sheenTerm(nv, std::max(nl, 1e-5), nh, lobe.sheenRoughness, soften) / std::max(nl, 1e-5);
        base = lobe.sheen * sheen + base * sheenScale(lobe, nv, nl);
        soft *= sheenScale(lobe, nv, nl);
    }
    base = base * nl + soft;
    if (coat > 0) {
        // The coat reflects at its own normal and passes what is left to the base below.
        const bool own = lobe.coatRoughness >= 0 && glm::dot(frame.coat, frame.coat) > 0;
        const glm::dvec3 c = own ? frame.coat : frame.n;
        const double cl = saturate(glm::dot(c, l)), cv = std::max(glm::dot(c, v), .001);
        const double ch = saturate(glm::dot(c, h));
        const double filmA2 = coatAlpha2(lobe, roughness);
        const double filmD = filmA2 / (pi * square((1 - ch * ch) + ch * ch * filmA2));
        const double filmV = .5 / std::max(.00001, cl * std::sqrt(cv * cv * (1 - filmA2) + filmA2) +
                                                       cv * std::sqrt(cl * cl * (1 - filmA2) + filmA2));
        const double filmF = .04 + .96 * pow5(1 - lh);
        // A coat with its own roughness passes what its reflection leaves at the view.
        const double passing = lobe.coatRoughness >= 0 ? cv : std::min(cl, cv);
        base = glm::mix(base, base * coatTransmission(passing, filmA2) + filmF * filmD * filmV * cl,
                        saturate(coat));
        back *= 1 - saturate(coat) + saturate(coat) * coatTransmission(cv, filmA2);
    }
    return base + back;
}

// Refraction from air into a medium with eta = 1 / ior. Zero on total internal reflection.
inline glm::dvec3 refract(glm::dvec3 incident, glm::dvec3 n, double eta) {
    const double c = glm::dot(n, incident), k = 1 - eta * eta * (1 - c * c);
    return k < 0 ? glm::dvec3(0) : eta * incident - (eta * c + std::sqrt(k)) * n;
}
// The shader moves the scene-colour lookup at most this fraction of the shorter view side, and
// keeps the unrefracted pixel when the lookup leaves the view or lands on a nearer surface.
constexpr double maxScreenOffset = .125;
// Offset from the surface to the point seen through a volume: the refracted view ray, long
// enough to cross `thickness` (world units) along the normal, as lobes.slang.
inline glm::dvec3 volumePath(glm::dvec3 v, glm::dvec3 n, double ior, double thickness) {
    const auto into = glm::normalize(refract(-v, n, 1 / ior));
    return into * (thickness / std::max(glm::dot(-n, into), .2));
}
// Beer-Lambert transmittance after travelling `metres` through the medium.
inline glm::dvec3 transmittance(glm::dvec3 sigma, double metres) { return glm::exp(-sigma * metres); }
// Share of light the clear coat passes at the view. `cv` is the cosine at the coat's own normal.
inline double coatPassed(const Decoded& l, double cv, double roughness, double coat) {
    if (!(coat > 0))
        return 1;
    return 1 - saturate(coat) + saturate(coat) * coatTransmission(std::max(cv, .001), coatAlpha2(l, roughness));
}
// Weight of the scene colour seen through the surface, before the base colour tint.
// `cv` is the view cosine at the normal of a coat with its own surface, below zero for nv.
inline double transmittedWeight(const Decoded& l, double nv, double roughness, double metal, double coat = 0,
                                double cv = -1) {
    const double alpha = square(std::max(.072, roughness));
    nv = std::max(nv, .001);
    const double sheen = std::max(0.0, 1 - max3(l.sheen) * sheenAlbedoAt(nv, l.sheenRoughness));
    return l.transmission * (1 - metal) * dielectricRemainder(l, nv, alpha) * sheen *
           coatPassed(l, cv < 0 ? nv : cv, roughness, coat);
}
// Share of the sun, page and local shadow a transmissive lobed surface casts with
// Quality::lobes. Its strength is 1 - transmission x (1 - metallic), from the factors (no maps);
// below 0.5 it casts none, otherwise a full shadow. Grey only: no coloured or partial shadows.
inline double shadowStrength(double transmission, double metallic) {
    return 1 - saturate(transmission) * (1 - saturate(metallic)) < .5 ? 0 : 1;
}
// Blur level of the transmitted scene colour, from the glTF sample viewer.
inline double transmissionLevel(double width, double roughness, double ior) {
    return std::log2(width) * roughness * std::clamp(ior * 2 - 2, 0.0, 1.0);
}
} // namespace lobes
} // namespace engine::render
