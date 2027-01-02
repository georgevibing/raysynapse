// SPDX-License-Identifier: MIT
// Night Shift exterior. A moonlit deco city, a wet platform and one railway
// track around the station hall, in metres with Y up. Everything is generated
// here from a fixed seed, so each run and each backend gets the same city.
//
// Call it once on the builder that collects the static props
//
//     props::Builder b;
//     shift::skyline::build(b);
//     auto scene = b.finish();
//
// City surfaces are unlit. Moonlight, street glow and distance haze are baked
// into vertex colours, because the hall's key light would shine through walls.
// Only paving, stone, iron and the gold edge respond to the scene lights.
//
// Errors. All geometry and texels are finished before the builder is touched.
// A std::invalid_argument or std::bad_alloc from that stage leaves the builder
// as it was, and the host can report it and continue without an exterior.
//
// Limits. Building backs are omitted, so cameras must stay inside the hall. The
// sky shell reaches 38 m from the farthest walkable corner and needs a far
// plane beyond that. Lamp pools and wet reflections are painted, not traced.
#pragma once

#include "props.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace shift::skyline {
namespace render = raysynapse::render;

// The track runs along X. Keep |z - trackCentre| < trackClearance free below
// trackHeadroom. A train is hidden once it is beyond |x| = tunnelMouth + 1.
inline constexpr float trackCentre = 11.5f, railTop = -.38f, trackClearance = 1.4f, trackHeadroom = 3.75f,
                       tunnelMouth = 24.f;

namespace detail {
using glm::vec2;
using glm::vec3;
using glm::vec4;

inline constexpr float tau = 2 * props::pi;
inline constexpr vec3 up{0, 1, 0}, centre{0, 0, 3.5f}, viewer{0, 1.62f, 3.5f};
inline constexpr float domeRadius = 29.5f, groundRadius = 29.2f, moonDistance = 28.6f;
inline constexpr float domeLow = -.21f, domeHigh = props::pi / 2; // Elevation in radians.
inline constexpr float roadLevel = -.14f, bedLevel = -.56f;
inline constexpr std::size_t paneLimit = 9000; // Two triangles each. Later windows are left out.
inline const vec3 moonDirection = glm::normalize(vec3(.945f, .325f, -.03f));
inline const vec3 moonlight = glm::normalize(vec3(.86f, .48f, -.16f)); // Raised to catch the roofs.

// Integer hashing keeps the layout identical across compilers.
[[nodiscard]] constexpr std::uint32_t scramble(std::uint32_t v) {
    v ^= v >> 16;
    v *= 0x7feb352du;
    v ^= v >> 15;
    v *= 0x846ca68bu;
    return v ^ (v >> 16);
}
[[nodiscard]] constexpr float fraction(std::uint32_t v) {
    return float(scramble(v) >> 8) / 16777216.f;
}
[[nodiscard]] inline float lattice(int x, int y) {
    return fraction(static_cast<std::uint32_t>(x) * 0x9e3779b1u +
                    static_cast<std::uint32_t>(y) * 0x85ebca77u + 0x3c6ef35fu);
}

// Value noise in [0, 1). A positive period tiles the result.
[[nodiscard]] inline float noise(vec2 p, int period = 0) {
    const vec2 whole = glm::floor(p);
    vec2 t = p - whole;
    t = t * t * (3.f - 2.f * t);
    const auto wrap = [&](int i) { return period > 0 ? ((i % period) + period) % period : i; };
    const int x = int(whole.x), y = int(whole.y);
    const int x0 = wrap(x), x1 = wrap(x + 1), y0 = wrap(y), y1 = wrap(y + 1);
    return glm::mix(glm::mix(lattice(x0, y0), lattice(x1, y0), t.x),
                    glm::mix(lattice(x0, y1), lattice(x1, y1), t.x), t.y);
}
[[nodiscard]] inline float fractal(vec2 p, int octaves, int period = 0) {
    float sum = 0, weight = .5f, total = 0;
    for (int i = 0; i < octaves; ++i) {
        sum += weight * noise(p, period);
        total += weight;
        weight *= .5f;
        p *= 2.f;
        period *= 2;
    }
    return sum / total;
}

class Dice {
    std::uint32_t state;

  public:
    explicit Dice(std::uint32_t seed) : state(seed) {}
    float next() {
        state += 0x9e3779b9u;
        return fraction(state);
    }
    float range(float lo, float hi) { return lo + (hi - lo) * next(); }
    bool chance(float p) { return next() < p; }
    std::size_t pick(std::size_t count) {
        return std::min(count - 1, static_cast<std::size_t>(next() * float(count)));
    }
};

// Textures ------------------------------------------------------------------

[[nodiscard]] inline float encoded(float c) {
    c = std::clamp(c, 0.f, 1.f);
    return c <= .0031308f ? 12.92f * c : 1.055f * std::pow(c, 1 / 2.4f) - .055f;
}

// Linear texels to a texture. Mips average in linear light. dither hides the
// steps of a dark gradient by adding up to half a code value either way.
[[nodiscard]] inline render::Texture texture(std::string name, unsigned width, unsigned height,
                                             std::vector<vec4> texels, render::Format format, bool mips,
                                             bool dither = false) {
    render::Texture t{std::move(name), width, height, 0, format, {}};
    t.bytes.reserve(texels.size() * (mips ? 6 : 4));
    const bool colour = format == render::Format::srgb8;
    for (;;) {
        ++t.levels;
        for (std::size_t i = 0; i < texels.size(); ++i) {
            const float offset = dither ? fraction(static_cast<std::uint32_t>(i) + 77u) : .5f;
            for (int c = 0; c < 4; ++c) {
                const float value = std::clamp(texels[i][c], 0.f, 1.f);
                const float stored = colour && c < 3 ? encoded(value) : value;
                t.bytes.push_back(
                    static_cast<std::uint8_t>(std::min(255.f, stored * 255 + (c < 3 ? offset : .5f))));
            }
        }
        if (!mips || (width == 1 && height == 1))
            return t;
        const unsigned w = std::max(1u, width / 2), h = std::max(1u, height / 2);
        std::vector<vec4> next(std::size_t{w} * h);
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x) {
                const unsigned x0 = std::min(2 * x, width - 1), x1 = std::min(2 * x + 1, width - 1);
                const std::size_t y0 = std::size_t{std::min(2 * y, height - 1)} * width,
                                  y1 = std::size_t{std::min(2 * y + 1, height - 1)} * width;
                next[std::size_t{y} * w + x] =
                    .25f * (texels[y0 + x0] + texels[y0 + x1] + texels[y1 + x0] + texels[y1 + x1]);
            }
        texels = std::move(next);
        width = w;
        height = h;
    }
}

[[nodiscard]] inline vec3 skyDirection(float azimuth, float elevation) {
    return {std::cos(elevation) * std::cos(azimuth), std::sin(elevation),
            std::cos(elevation) * std::sin(azimuth)};
}

// Wisps on a flat ceiling, so they stretch toward the horizon and have no seam.
[[nodiscard]] inline float cloud(vec3 d) {
    if (d.y <= 0)
        return 0;
    const vec2 p = vec2(d.x, d.z) / (d.y + .22f);
    const float drift = fractal(p * .9f + vec2(17, 5), 2);
    const float wisp = fractal(vec2(p.x * 1.15f + 1.6f * drift, p.y * 3.1f + 2.2f * drift) + vec2(41, 23), 5);
    return glm::smoothstep(.49f, .80f, wisp) * glm::smoothstep(.0f, .16f, d.y);
}

inline constexpr unsigned skyWidth = 1024, skyHeight = 320;

// Azimuth across and elevation down, from the zenith to just below the horizon.
[[nodiscard]] inline render::Texture sky() {
    std::vector<vec4> texels(std::size_t{skyWidth} * skyHeight);
    for (unsigned y = 0; y < skyHeight; ++y) {
        const float elevation = glm::mix(domeHigh, domeLow, float(y) / float(skyHeight - 1));
        const float height = std::max(0.f, std::sin(elevation));
        vec3 gradient = glm::mix(vec3(.040f, .112f, .150f), vec3(.017f, .038f, .098f),
                                 glm::smoothstep(0.f, .42f, height));
        gradient = glm::mix(gradient, vec3(.007f, .011f, .042f), glm::smoothstep(.3f, 1.f, height));
        gradient += vec3(.060f, .030f, .014f) * std::exp(-height * 13); // Light from the streets.
        for (unsigned x = 0; x < skyWidth; ++x) {
            const vec3 d = skyDirection(tau * (float(x) + .5f) / float(skyWidth), elevation);
            const float angle = std::acos(std::clamp(glm::dot(d, moonDirection), -1.f, 1.f));
            const float corona = std::exp(-angle * 8), bloom = std::exp(-angle * 2.1f);
            vec3 c = gradient + corona * vec3(.17f, .21f, .23f) + bloom * vec3(.026f, .050f, .066f);
            const vec3 lit = vec3(.050f, .088f, .125f) + corona * vec3(.50f, .52f, .48f) +
                             bloom * vec3(.075f, .100f, .110f);
            c = glm::mix(c, lit, .72f * cloud(d));
            texels[std::size_t{y} * skyWidth + x] = vec4(c, 1);
        }
    }
    return texture("Night Shift sky", skyWidth, skyHeight, std::move(texels), render::Format::srgb8, false,
                   true);
}

inline constexpr float moonDisc = .40f; // Disc radius relative to half the quad.

// Full moon with maria and a few rayed craters, inside a glow that reaches
// zero before the border.
[[nodiscard]] inline render::Texture moon(unsigned size = 512) {
    constexpr std::array craters{vec3(-.22f, -.62f, .085f), vec3(.30f, -.12f, .06f), vec3(-.48f, .02f, .05f),
                                 vec3(.52f, .42f, .055f), vec3(.05f, .58f, .05f)};
    std::vector<vec4> texels(std::size_t{size} * size);
    const float edge = 3.f / (float(size) * moonDisc);
    for (unsigned y = 0; y < size; ++y)
        for (unsigned x = 0; x < size; ++x) {
            const vec2 p = (vec2(float(x), float(y)) + .5f) / float(size) * 2.f - 1.f;
            const float r = glm::length(p);
            const vec2 q = p / moonDisc;
            const float disc = 1 - glm::smoothstep(1 - edge, 1.f, r / moonDisc);
            const float fall = std::clamp((.98f - r) / (.98f - moonDisc), 0.f, 1.f);
            const float glow = .40f * fall * fall * fall;
            vec3 c(.82f, .86f, .84f);
            if (disc > 0) {
                const float maria = glm::smoothstep(.46f, .66f, fractal(q * 1.7f + vec2(9, 31), 4));
                float tone = .98f - .62f * maria + .16f * (fractal(q * 9.f + 60.f, 3) - .5f);
                for (const auto& k : craters) {
                    const float d = glm::distance(q, vec2(k)) / k.z;
                    tone += .30f * std::exp(-(d - 1) * (d - 1) * 9) - .12f * std::exp(-d * d * 2);
                    tone += .10f * std::exp(-d * .55f);
                }
                const float limb = std::sqrt(std::max(0.f, 1 - std::min(1.f, glm::dot(q, q))));
                tone *= .74f + .26f * limb;
                c = glm::mix(c, glm::clamp(tone * vec3(1, .965f, .86f), 0.f, 1.f), disc);
            }
            texels[std::size_t{y} * size + x] = vec4(c, std::max(disc, glow));
        }
    return texture("Night Shift moon", size, size, std::move(texels), render::Format::srgb8, true);
}

[[nodiscard]] inline render::Texture softGlow(unsigned size = 64) {
    std::vector<vec4> texels(std::size_t{size} * size);
    for (unsigned y = 0; y < size; ++y)
        for (unsigned x = 0; x < size; ++x) {
            const vec2 p = ((vec2(float(x), float(y)) + .5f) / float(size) * 2.f - 1.f) * 1.05f;
            const float a = std::max(0.f, 1 - glm::dot(p, p));
            texels[std::size_t{y} * size + x] = vec4(1, 1, 1, a * a * a);
        }
    return texture("Night Shift soft glow", size, size, std::move(texels), render::Format::srgb8, true);
}

inline constexpr float pavingTile = 2.4f; // Metres covered by one repeat.
struct Paving {
    render::Texture albedo, surface;
};

// Four courses of staggered flags. Water collects in low patches, which are
// darker and much smoother than the damp stone around them.
[[nodiscard]] inline Paving paving(unsigned size = 256) {
    std::vector<vec4> albedo(std::size_t{size} * size), surface(albedo.size());
    for (unsigned y = 0; y < size; ++y)
        for (unsigned x = 0; x < size; ++x) {
            const vec2 p = (vec2(float(x), float(y)) + .5f) / float(size);
            const float row = std::floor(p.y * 4);
            const float shifted = p.x * 4 + (int(row) % 2 ? .5f : 0.f);
            const float column = std::floor(shifted);
            const float u = shifted - column, v = p.y * 4 - row;
            const float border = std::min(std::min(u, 1 - u), std::min(v, 1 - v));
            const float stone = glm::smoothstep(.008f, .035f, border);
            const float flag = lattice(int(column) % 4 + 90, int(row) + 70);
            const float water = glm::smoothstep(.47f, .66f, fractal(p * 3.f, 3, 3));
            const float grain = fractal(p * 32.f, 2, 32);
            const float tone = (.52f + .26f * flag + .20f * grain) * glm::mix(.34f, 1.f, stone);
            albedo[std::size_t{y} * size + x] =
                vec4(tone * glm::mix(vec3(1), vec3(.52f, .60f, .70f), water), 1);
            surface[std::size_t{y} * size + x] =
                vec4(glm::mix(.6f, 1.f, stone), glm::mix(.60f + .4f * grain, .22f, water * stone), 0, 1);
        }
    return {texture("Night Shift wet paving", size, size, std::move(albedo), render::Format::srgb8, true),
            texture("Night Shift wet paving surface", size, size, std::move(surface), render::Format::rgba8,
                    true)};
}

// Geometry ------------------------------------------------------------------

// Faces sharing one material. Growth is amortised, so thousands of parts cost
// linear time. Corners run counterclockwise from the lower left.
class Batch {
    render::Geometry data;

  public:
    static constexpr std::array<vec2, 4> unitUv{vec2(0, 1), vec2(1, 1), vec2(1, 0), vec2(0, 0)};

    template <std::size_t N>
    void face(const std::array<vec3, N>& p, const std::array<vec4, N>& colour,
              const std::array<vec2, N>& uv) {
        static_assert(N == 3 || N == 4);
        const vec3 edge = p[1] - p[0], normal = glm::cross(edge, p[N - 1] - p[0]);
        const float area = glm::length(normal);
        if (!std::isfinite(area) || area < 1e-9f)
            throw std::invalid_argument("Night Shift skyline produced a collapsed or nonfinite face");
        const vec3 n = normal / area;
        const vec4 tangent(glm::normalize(edge), -1);
        const auto base = static_cast<std::uint32_t>(data.vertices.size());
        for (std::size_t i = 0; i < N; ++i)
            data.vertices.push_back({p[i], n, uv[i], tangent, glm::clamp(colour[i], 0.f, 1.f)});
        for (std::uint32_t i = 2; i < N; ++i)
            data.indices.insert(data.indices.end(), {base, base + i - 1, base + i});
    }
    void quad(const std::array<vec3, 4>& p, const std::array<vec4, 4>& colour) { face(p, colour, unitUv); }
    // A separate name, since a braced colour list would also match a vec4.
    void fill(const std::array<vec3, 4>& p, vec4 c) { face(p, std::array{c, c, c, c}, unitUv); }
    void triangle(const std::array<vec3, 3>& p, const std::array<vec4, 3>& colour) {
        face(p, colour, std::array{vec2(0, 1), vec2(1, 1), vec2(.5f, 0)});
    }
    [[nodiscard]] bool empty() const { return data.indices.empty(); }
    [[nodiscard]] render::Geometry take() { return std::exchange(data, {}); }
};

// Local axes of a facade. a runs to the viewer's right, y up and b toward the
// viewer, so cross(right, up) equals front.
struct Frame {
    vec3 origin, right, front;
    [[nodiscard]] vec3 at(float a, float y, float b) const { return origin + a * right + y * up + b * front; }
};
[[nodiscard]] inline Frame looking(vec3 origin, vec3 front) {
    return {origin, glm::cross(up, front), front};
}
[[nodiscard]] inline Frame toward(vec3 origin, vec3 target) {
    return looking(origin, glm::normalize(vec3(target.x - origin.x, 0, target.z - origin.z)));
}

[[nodiscard]] inline float hazeAt(vec3 p) {
    const float distance = glm::length(vec2(p.x - centre.x, p.z - centre.z));
    const float amount = 1 - std::exp(-std::max(0.f, distance - 12) / 17);
    return std::min(amount, .62f) * (1 - .35f * std::clamp(p.y / 14, 0.f, 1.f));
}
inline constexpr vec3 hazeTint{.027f, .064f, .092f};

// Either baked night light on an albedo, or the plain colour.
struct Paint {
    vec3 colour;
    bool baked = true;
    [[nodiscard]] vec4 at(vec3 p, vec3 n) const {
        if (!baked)
            return vec4(colour, 1);
        vec3 light = vec3(.085f, .125f, .20f) * (.72f + .28f * n.y);
        light += vec3(.30f, .37f, .47f) * std::max(0.f, glm::dot(n, moonlight));
        light += vec3(.85f, .40f, .13f) * std::exp(-std::max(0.f, p.y) / 1.25f) * (1 - .6f * std::abs(n.y));
        return vec4(glm::mix(colour * light, hazeTint, hazeAt(p)), 1);
    }
};
[[nodiscard]] inline Paint plain(vec3 colour) {
    return {colour, false};
}

inline void shaded(Batch& out, const std::array<vec3, 4>& p, const Paint& paint) {
    const vec3 n = glm::normalize(glm::cross(p[1] - p[0], p[3] - p[0]));
    out.quad(p, std::array{paint.at(p[0], n), paint.at(p[1], n), paint.at(p[2], n), paint.at(p[3], n)});
}
inline void shaded(Batch& out, const std::array<vec3, 3>& p, const Paint& paint) {
    const vec3 n = glm::normalize(glm::cross(p[1] - p[0], p[2] - p[0]));
    out.triangle(p, std::array{paint.at(p[0], n), paint.at(p[1], n), paint.at(p[2], n)});
}

// Axis aligned in its frame, with corners given as (a, y, b). The back is never
// seen. Request the underside for parts above eye level.
inline void block(Batch& out, const Frame& f, vec3 lo, vec3 hi, const Paint& paint, bool under = false) {
    const auto p = [&](bool a, bool y, bool b) {
        return f.at(a ? hi.x : lo.x, y ? hi.y : lo.y, b ? hi.z : lo.z);
    };
    shaded(out, std::array{p(0, 0, 1), p(1, 0, 1), p(1, 1, 1), p(0, 1, 1)}, paint);
    shaded(out, std::array{p(1, 0, 1), p(1, 0, 0), p(1, 1, 0), p(1, 1, 1)}, paint);
    shaded(out, std::array{p(0, 0, 0), p(0, 0, 1), p(0, 1, 1), p(0, 1, 0)}, paint);
    shaded(out, std::array{p(0, 1, 1), p(1, 1, 1), p(1, 1, 0), p(0, 1, 0)}, paint);
    if (under)
        shaded(out, std::array{p(0, 0, 0), p(1, 0, 0), p(1, 0, 1), p(0, 0, 1)}, paint);
}

// A prism, frustum or cone standing on c. Four sides from pi / 4 give a pyramid
// square to the frame.
inline void drum(Batch& out, const Frame& f, vec3 c, float bottom, float top, float height, int sides,
                 const Paint& paint, float start = 0) {
    const auto p = [&](int i, float radius, float y) {
        const float t = start + tau * float(i % sides) / float(sides);
        return f.at(c.x + radius * std::cos(t), y, c.z + radius * std::sin(t));
    };
    const float y0 = c.y, y1 = c.y + height;
    const vec3 tip = f.at(c.x, y1, c.z);
    for (int i = 0; i < sides; ++i) {
        if (top > 0) {
            shaded(out, std::array{p(i + 1, bottom, y0), p(i, bottom, y0), p(i, top, y1), p(i + 1, top, y1)},
                   paint);
            shaded(out, std::array{tip, p(i + 1, top, y1), p(i, top, y1)}, paint);
        } else
            shaded(out, std::array{p(i + 1, bottom, y0), p(i, bottom, y0), tip}, paint);
    }
}

// Flat shapes in a facade plane.
inline void disc(Batch& out, const Frame& f, vec3 c, float radius, int sides, vec4 colour) {
    const auto p = [&](int i) {
        const float t = tau * float(i % sides) / float(sides);
        return f.at(c.x + radius * std::cos(t), c.y + radius * std::sin(t), c.z);
    };
    for (int i = 0; i < sides; ++i)
        out.triangle({f.at(c.x, c.y, c.z), p(i), p(i + 1)}, {colour, colour, colour});
}
inline void stroke(Batch& out, const Frame& f, vec2 from, vec2 to, float width, float b, vec4 colour) {
    const vec2 along = glm::normalize(to - from), side = .5f * width * vec2(-along.y, along.x);
    const auto p = [&](vec2 v) { return f.at(v.x, v.y, b); };
    out.fill({p(from - side), p(to - side), p(to + side), p(from + side)}, colour);
}

// Lit dots of the HUD face, with each horizontal run merged into one quad.
// topLeft is (a, y, b). Stacked text reads downward.
inline void lettering(Batch& out, const Frame& f, std::string_view text, vec3 topLeft, float cell,
                      vec3 colour, bool stacked = false) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto& glyph = font::glyph(text[i]);
        const float start = topLeft.x + (stacked ? 0.f : float(i) * 6 * cell);
        const float top = topLeft.y - (stacked ? float(i) * 8 * cell : 0.f);
        for (unsigned y = 0; y < 7; ++y)
            for (unsigned x = 0; x < 5;) {
                unsigned end = x;
                while (font::lit(glyph, end, y))
                    ++end;
                if (end > x) {
                    const float a0 = start + float(x) * cell, a1 = start + float(end) * cell;
                    const float y1 = top - float(y) * cell, y0 = top - float(y + 1) * cell;
                    out.fill({f.at(a0, y0, topLeft.z), f.at(a1, y0, topLeft.z), f.at(a1, y1, topLeft.z),
                              f.at(a0, y1, topLeft.z)},
                             vec4(colour, 1));
                }
                x = end + 1;
            }
    }
}

// City ----------------------------------------------------------------------

inline constexpr Paint limestone{{.200f, .190f, .180f}}, brick{{.165f, .088f, .070f}},
    sandstone{{.195f, .148f, .102f}}, slate{{.070f, .088f, .118f}}, bluestone{{.105f, .125f, .155f}},
    verdigris{{.070f, .165f, .145f}}, soot{{.040f, .044f, .054f}};
inline constexpr vec3 amber{1, .50f, .11f}, teal{.10f, .92f, .74f}, ruby{1, .10f, .055f};

enum class Crown { plain, tank, spire, lantern, dome };
enum Side : std::size_t { rear, right, left, back, sideCount };

[[nodiscard]] inline Side sideOf(vec3 p) {
    if (p.z > 8.5f)
        return rear;
    if (p.z < -5 && std::abs(p.x) < 11)
        return back;
    return p.x > 0 ? right : left;
}

struct Windows {
    vec2 pane, pitch;
    float lit;         // Chance that a window is lit.
    bool unlit = true; // Also draw the dark ones.
    bool sides = true; // Continue around the corners, lit windows only.
};

struct Exterior {
    Dice dice{2307};
    std::array<Batch, sideCount> walls, halos;
    Batch glow, lamps, iron, stone, paved, gold, stars, sky, moon;
    std::vector<vec3> lots; // Occupied circles as (x, z, radius).
    std::size_t panes = 0;

    struct Grid {
        float first, pitch;
        int count;
        [[nodiscard]] float at(int i) const { return first + pitch * float(i); }
    };
    [[nodiscard]] static Grid fit(float lo, float hi, float pitch, float size) {
        const float spare = hi - lo - .12f - size;
        const int count = spare < 0 ? 0 : 1 + int(spare / pitch);
        return {.5f * (lo + hi) - .5f * pitch * float(count - 1), pitch, count};
    }

    void pane(Batch& wall, const Frame& f, vec2 lo, vec2 hi, float b, bool on) {
        const std::array p{f.at(lo.x, lo.y, b), f.at(hi.x, lo.y, b), f.at(hi.x, hi.y, b),
                           f.at(lo.x, hi.y, b)};
        const float haze = hazeAt(p[0]);
        ++panes;
        if (!on) {
            const vec4 low(glm::mix(vec3(.007f, .012f, .021f), hazeTint, .7f * haze), 1);
            const vec4 high(glm::mix(vec3(.020f, .038f, .056f), hazeTint, .7f * haze), 1);
            wall.quad(p, std::array{low, low, high, high});
            return;
        }
        static constexpr std::array tints{vec3(1, .50f, .11f), vec3(1, .40f, .07f), vec3(1, .62f, .24f),
                                          vec3(.92f, .34f, .05f)};
        const vec3 tint = dice.chance(.04f) ? vec3(.42f, .68f, .60f) : tints[dice.pick(tints.size())];
        const float strength = dice.range(.30f, 1.f);
        const float upper = dice.chance(.28f) ? .30f : dice.range(.65f, .95f); // A blind or a lit ceiling.
        const vec3 seen = glm::mix(tint * strength, hazeTint, .4f * haze);
        const vec4 low(seen, 1), high(seen * upper, 1);
        (strength > .62f && dice.chance(.35f) ? glow : wall).quad(p, std::array{low, low, high, high});
    }

    // Returns the column grid so that piers can stand between the windows.
    Grid facade(Batch& wall, const Frame& f, vec2 a, vec2 y, float b, const Windows& w, bool unlit) {
        const Grid columns = fit(a.x, a.y, w.pitch.x, w.pane.x), rows = fit(y.x, y.y, w.pitch.y, w.pane.y);
        for (int j = 0; j < rows.count; ++j) {
            // Whole floors work late or go home together.
            const float mood = dice.chance(.12f) ? 1.9f : dice.chance(.2f) ? .25f : 1.f;
            for (int i = 0; i < columns.count; ++i) {
                const bool on = dice.chance(std::min(.92f, w.lit * mood));
                if ((!on && !unlit) || panes >= paneLimit)
                    continue;
                const vec2 c(columns.at(i), rows.at(j));
                pane(wall, f, c - .5f * w.pane, c + .5f * w.pane, b, on);
            }
        }
        return columns;
    }
    void flanks(Batch& wall, const Frame& f, float halfWidth, float halfDepth, vec2 y, const Windows& w,
                bool unlit) {
        const vec2 span(-halfDepth, halfDepth);
        facade(wall, {f.at(halfWidth, 0, 0), -f.front, f.right}, span, y, .018f, w, unlit);
        facade(wall, {f.at(-halfWidth, 0, 0), f.front, -f.right}, span, y, .018f, w, unlit);
    }

    void halo(vec3 p, float radius, vec3 colour, float alpha) {
        const vec3 n = glm::normalize(viewer - p), r = glm::normalize(glm::cross(up, n)),
                   u = glm::cross(n, r);
        const vec3 c = p + .3f * n; // In front of the source, so it does not cut through it.
        halos[sideOf(p)].fill(
            {c + radius * (-r - u), c + radius * (r - u), c + radius * (r + u), c + radius * (u - r)},
            vec4(colour, alpha));
    }
    void pool(vec3 p, vec2 radius, vec3 colour, float alpha) {
        const float y = p.y + .012f;
        halos[sideOf(p)].fill(
            {vec3(p.x - radius.x, y, p.z + radius.y), vec3(p.x + radius.x, y, p.z + radius.y),
             vec3(p.x + radius.x, y, p.z - radius.y), vec3(p.x - radius.x, y, p.z - radius.y)},
            vec4(colour, alpha));
    }

    void crown(Batch& wall, const Frame& f, Crown kind, float half, float y, const Paint& paint) {
        constexpr float square = props::pi / 4;
        switch (kind) {
        case Crown::plain:
            block(wall, f, {-.6f * half, y, -.5f * half}, {.1f * half, y + .26f, .2f * half}, paint);
            block(wall, f, {.45f * half, y, -.2f * half}, {.45f * half + .13f, y + .36f, -.2f * half + .13f},
                  brick);
            break;
        case Crown::tank: {
            const float r = std::min(.36f, .6f * half);
            for (float a : {-.6f * r, .6f * r})
                block(wall, f, {a - .02f, y, -.02f}, {a + .02f, y + .32f, .02f}, soot);
            drum(wall, f, {0, y + .3f, 0}, r, r, .5f, 8, sandstone);
            drum(wall, f, {0, y + .8f, 0}, 1.1f * r, 0, .26f, 8, slate);
            break;
        }
        case Crown::spire:
            drum(wall, f, {0, y, 0}, 1.2f * half, .28f * half, .8f, 4, verdigris, square);
            drum(wall, f, {0, y + .8f, 0}, .2f * half, 0, 1.25f, 4, limestone, square);
            block(wall, f, {-.035f, y + 2.02f, -.035f}, {.035f, y + 2.09f, .035f}, plain(ruby));
            break;
        case Crown::lantern:
            block(glow, f, {-.55f * half, y, -.55f * half}, {.55f * half, y + .62f, .55f * half},
                  plain({1, .56f, .16f}));
            for (int i = 0; i < 5; ++i) {
                const float a = half * (-.6f + .3f * float(i));
                block(wall, f, {a - .025f, y, .55f * half}, {a + .025f, y + .74f, .55f * half + .05f}, paint);
            }
            drum(wall, f, {0, y + .62f, 0}, .95f * half, .4f * half, .22f, 4, verdigris, square);
            drum(wall, f, {0, y + .84f, 0}, .4f * half, 0, .7f, 4, verdigris, square);
            break;
        case Crown::dome: {
            block(wall, f, {-.92f * half, y, -.92f * half}, {.92f * half, y + .16f, .92f * half}, paint);
            constexpr std::array profile{vec2(.86f, 0), vec2(.80f, .34f), vec2(.58f, .64f), vec2(.24f, .84f)};
            for (std::size_t i = 0; i + 1 < profile.size(); ++i)
                drum(wall, f, {0, y + .16f + half * profile[i].y, 0}, half * profile[i].x,
                     half * profile[i + 1].x, half * (profile[i + 1].y - profile[i].y), 12, verdigris);
            const float top = y + .16f + .84f * half;
            drum(glow, f, {0, top, 0}, .17f * half, .17f * half, .24f * half, 6, plain({1, .6f, .2f}));
            drum(wall, f, {0, top + .24f * half, 0}, .25f * half, 0, .42f * half, 6, verdigris);
            break;
        }
        }
    }

    // Stepped office block. size is (width, height, depth).
    void tower(const Frame& f, vec3 size, std::size_t tiers, const Paint& paint, const Windows& w, Crown top,
               bool finials) {
        static constexpr std::array<std::array<float, 4>, 4> cuts{
            {{1, 1, 1, 1}, {.66f, 1, 1, 1}, {.50f, .80f, 1, 1}, {.42f, .70f, .88f, 1}}};
        static constexpr std::array widths{1.f, .76f, .55f, .37f};
        tiers = std::clamp<std::size_t>(tiers, 1, 4);
        auto& wall = walls[sideOf(f.origin)];
        const Paint trim{paint.colour * 1.28f};
        float y0 = roadLevel - .06f, hw = 0;
        for (std::size_t t = 0; t < tiers; ++t) {
            hw = .5f * size.x * widths[t];
            const float hd = .5f * size.z * widths[t], y1 = size.y * cuts[tiers - 1][t];
            block(wall, f, {-hw, y0, -hd}, {hw, y1, hd}, paint);
            const vec2 storeys(y0 + (t ? .12f : .75f), y1 - .12f);
            const Grid columns = facade(wall, f, {-hw, hw}, storeys, hd + .018f, w, w.unlit);
            if (w.sides)
                flanks(wall, f, hw, hd, storeys, w, false);
            for (int i = 0; i <= columns.count; i += finials ? 2 : 3) {
                const float a = columns.at(i) - .5f * columns.pitch;
                if (std::abs(a) < hw - .03f)
                    block(wall, f, {a - .032f, y0, hd}, {a + .032f, y1 + .07f, hd + .05f}, trim);
            }
            block(wall, f, {-hw - .05f, y1 - .08f, -hd - .05f}, {hw + .05f, y1 + .02f, hd + .04f}, trim,
                  true);
            if (finials)
                for (float s : {-1.f, 1.f})
                    block(wall, f, {s * (hw - .09f) - .07f, y1, hd - .16f},
                          {s * (hw - .09f) + .07f, y1 + .2f, hd - .02f}, trim);
            y0 = y1;
        }
        crown(wall, f, top, hw, y0 + .02f, paint);
    }

    // Street house with a shop, a pitched roof, dormers and chimneys.
    void house(const Frame& f, vec3 size, const Paint& paint) {
        auto& wall = walls[sideOf(f.origin)];
        const float hw = .5f * size.x, hd = .5f * size.z, eave = .72f * size.y, reach = hd + .08f;
        block(wall, f, {-hw, roadLevel - .06f, -hd}, {hw, eave, hd}, paint);
        const Windows w{{.22f, .34f}, {.46f, .60f}, .42f};
        const vec2 storeys(.80f, eave - .06f);
        facade(wall, f, {-hw, hw}, storeys, hd + .018f, w, true);
        flanks(wall, f, hw, hd, storeys, w, false);

        for (float a : {-.46f * hw, .46f * hw})
            if (dice.chance(.75f))
                pane(wall, f, {a - .36f * hw, .04f}, {a + .36f * hw, .50f}, hd + .018f, true);
        const Paint awning = dice.chance(.5f) ? Paint{{.22f, .05f, .04f}} : Paint{{.04f, .13f, .13f}};
        shaded(wall,
               std::array{f.at(-.9f * hw, .52f, hd + .3f), f.at(.9f * hw, .52f, hd + .3f),
                          f.at(.9f * hw, .70f, hd), f.at(-.9f * hw, .70f, hd)},
               awning);

        const float over = hw + .05f;
        block(wall, f, {-over, eave - .07f, -hd}, {over, eave, reach}, Paint{paint.colour * 1.3f}, true);
        shaded(wall,
               std::array{f.at(-over, eave, reach), f.at(over, eave, reach), f.at(over, size.y, 0),
                          f.at(-over, size.y, 0)},
               slate);
        shaded(wall, std::array{f.at(hw, eave, hd), f.at(hw, eave, -hd), f.at(hw, size.y - .02f, 0)}, paint);
        shaded(wall, std::array{f.at(-hw, eave, -hd), f.at(-hw, eave, hd), f.at(-hw, size.y - .02f, 0)},
               paint);

        const float rise = size.y - eave, dormer = std::min(.44f, .6f * rise), sill = eave + .12f * rise;
        const float b = reach * .88f; // Where the roof passes the dormer sill.
        for (float a : {-.46f * hw, .46f * hw}) {
            block(wall, f, {a - .17f, sill, 0}, {a + .17f, sill + dormer, b}, paint);
            block(wall, f, {a - .21f, sill + dormer, 0}, {a + .21f, sill + dormer + .05f, b + .04f}, slate,
                  true);
            pane(wall, f, {a - .11f, sill + .07f}, {a + .11f, sill + dormer - .05f}, b + .018f,
                 dice.chance(.6f));
        }
        for (float a : {-.8f * hw, .8f * hw}) {
            const float stack = size.y + dice.range(.14f, .34f);
            block(wall, f, {a - .13f, eave, -.12f}, {a + .13f, stack, .1f}, brick);
            for (float pot : {-.07f, .07f})
                block(wall, f, {a + pot - .035f, stack, -.05f}, {a + pot + .035f, stack + .13f, .02f},
                      sandstone);
        }
    }

    // Eight minutes to midnight.
    void dial(Batch& wall, const Frame& f, vec3 c, float radius) {
        const vec4 ink(.012f, .014f, .018f, 1);
        disc(wall, f, c, 1.14f * radius, 24, ink);
        disc(glow, f, c + vec3(0, 0, .014f), radius, 24, {.80f, .74f, .46f, 1});
        const auto mark = [&](float turn, float from, float to, float width, float b) {
            const vec2 d(std::sin(tau * turn), std::cos(tau * turn));
            stroke(wall, f, vec2(c) + from * radius * d, vec2(c) + to * radius * d, width * radius, c.z + b,
                   ink);
        };
        for (int i = 0; i < 12; ++i)
            mark(float(i) / 12, i % 3 ? .80f : .68f, .92f, .07f, .028f);
        mark(52.f / 60, -.14f, .80f, .06f, .042f);
        mark((11 + 52.f / 60) / 12, -.12f, .52f, .10f, .042f);
        halo(f.at(c.x, c.y, c.z), 2.6f * radius, {1, .72f, .34f}, .26f);
    }

    void clockTower(const Frame& f, float width, float height, const Paint& paint) {
        auto& wall = walls[sideOf(f.origin)];
        const float h = .5f * width, belfry = height - 1.25f * width;
        const Paint trim{paint.colour * 1.3f};
        block(wall, f, {-h, roadLevel - .06f, -h}, {h, belfry, h}, paint);
        for (float s : {-1.f, 1.f})
            block(wall, f, {s * h - .11f, roadLevel - .06f, h - .12f}, {s * h + .11f, belfry + .25f, h + .1f},
                  trim);
        const Windows slits{{.13f, .46f}, {.40f, .82f}, .45f};
        facade(wall, f, {-.8f * h, .8f * h}, {.8f, belfry - .1f}, h + .018f, slits, true);
        flanks(wall, f, h, .8f * h, {.8f, belfry - .1f}, slits, true);
        block(wall, f, {-1.14f * h, belfry - .1f, -1.14f * h}, {1.14f * h, belfry + .06f, 1.14f * h}, trim,
              true);
        const float top = belfry + 1.02f * width;
        block(wall, f, {-1.04f * h, belfry, -1.04f * h}, {1.04f * h, top, 1.04f * h}, paint);
        block(wall, f, {-1.18f * h, top, -1.18f * h}, {1.18f * h, top + .12f, 1.18f * h}, trim, true);
        const float middle = .5f * (belfry + top) + .03f, face = .74f * h, skin = 1.04f * h;
        dial(wall, f, {0, middle, skin + .02f}, face);
        dial(wall, {f.at(skin, 0, 0), -f.front, f.right}, {0, middle, .02f}, face);
        dial(wall, {f.at(-skin, 0, 0), f.front, -f.right}, {0, middle, .02f}, face);
        drum(wall, f, {0, top + .12f, 0}, 1.5f * h, .42f * h, .62f * width, 4, verdigris, props::pi / 4);
        drum(glow, f, {0, top + .12f + .62f * width, 0}, .28f * h, .28f * h, .2f * width, 6,
             plain({1, .58f, .18f}));
        drum(wall, f, {0, top + .12f + .82f * width, 0}, .46f * h, 0, .62f * width, 4, verdigris,
             props::pi / 4);
    }

    // Keep the station yard, the railway and occupied lots free.
    [[nodiscard]] bool claim(vec3 p, float radius) {
        if (p.z + radius > 9.1f && p.z - radius < 15.6f)
            return false;
        if (std::abs(p.x) < 12.7f + radius && p.z > -4 - radius && p.z < 9.2f)
            return false;
        for (const auto& lot : lots)
            if (glm::distance(vec2(lot), vec2(p.x, p.z)) < .8f * (lot.z + radius))
                return false;
        lots.emplace_back(p.x, p.z, radius);
        return true;
    }
    // Rooftops stay under the moon as seen from the floor by the right windows.
    // Lowers height where needed and reports whether the lot lies in that view.
    static bool underMoon(vec3 p, float radius, float& height) {
        if (p.x < 12 || std::abs(p.z - 2.6f) > radius + 1.8f)
            return false;
        height = std::min(height, 1.45f + .285f * (p.x - 5.6f));
        return true;
    }
    [[nodiscard]] const Paint& masonry() {
        static constexpr std::array choices{&limestone, &brick, &sandstone, &bluestone, &limestone};
        return *choices[dice.pick(choices.size())];
    }

    void street(vec3 p) {
        // Braces fix the order of the rolls. Parentheses would leave it to the compiler.
        const vec3 size{dice.range(2.6f, 3.3f), dice.range(3.2f, 4.6f), dice.range(1.9f, 2.4f)};
        const float radius = .5f * glm::length(vec2(size.x, size.z));
        if (!claim(p, radius))
            return;
        float height = size.y;
        underMoon(p, radius, height);
        house(toward(p, centre), {size.x, height, size.z}, masonry());
    }

    void ring(float radius, int count, bool distant) {
        static constexpr std::array crowns{Crown::tank, Crown::spire, Crown::lantern, Crown::dome,
                                           Crown::plain};
        const float phase = dice.next();
        for (int i = 0; i < count; ++i) {
            const float angle = tau * (float(i) + phase + dice.range(-.16f, .16f)) / float(count);
            const vec3 p =
                centre + (radius + dice.range(-.6f, .6f)) * vec3(std::cos(angle), 0, std::sin(angle));
            const vec3 size{dice.range(2.3f, 3.2f),
                            distant ? dice.range(7.6f, 11.8f) : dice.range(5.2f, 8.2f),
                            dice.range(2.f, 2.6f)};
            const float lot = .5f * glm::length(vec2(size.x, size.z));
            const auto& paint = masonry();
            const Crown top = crowns[dice.pick(crowns.size())];
            if (!claim(p, lot))
                continue;
            float height = size.y;
            const bool low = underMoon(p, lot, height);
            const Windows w = distant ? Windows{{.15f, .20f}, {.34f, .46f}, .40f, false, false}
                                      : Windows{{.17f, .24f}, {.34f, .46f}, .38f};
            tower(toward(p, centre), {size.x, height, size.z},
                  low       ? 2
                  : distant ? 3 + dice.pick(2)
                            : 2,
                  paint, w, low ? Crown::plain : top, !distant);
        }
    }

    // Closed low silhouettes behind every gap, so the horizon never opens.
    void horizon() {
        constexpr int count = 44;
        for (int i = 0; i < count; ++i) {
            const float angle = tau * float(i) / float(count);
            const vec3 p = centre + 27.1f * vec3(std::cos(angle), 0, std::sin(angle));
            float height = dice.range(3.8f, 7.4f);
            underMoon(p, 2.f, height);
            const Frame f = toward(p, centre);
            auto& wall = walls[sideOf(p)];
            const float step = dice.range(-.9f, .9f);
            block(wall, f, {-2.05f, roadLevel - .06f, -.5f}, {2.05f, .78f * height, .4f}, slate);
            block(wall, f, {step - .8f, .78f * height, -.5f}, {step + .8f, height, .3f}, slate);
            facade(wall, f, {-1.95f, 1.95f}, {2.2f, .76f * height}, .42f, {{.13f, .17f}, {.40f, .50f}, .16f},
                   false);
        }
    }

    void roofSign(const Frame& f, std::string_view text, float y, float b, float cell, vec3 colour) {
        auto& wall = walls[sideOf(f.origin)];
        const float half = .5f * font::width(text, cell), rise = 7 * cell;
        for (float a = -half; a <= half + .01f; a += std::max(.4f, half / 3))
            block(wall, f, {a - .02f, y - .4f, b - .08f}, {a + .02f, y + rise + .05f, b - .04f}, soot);
        for (float bar : {y - .07f, y + rise + .03f})
            block(wall, f, {-half - .06f, bar - .02f, b - .05f}, {half + .06f, bar + .02f, b - .01f}, soot,
                  true);
        lettering(wall, f, text, {-half, y + rise, b}, cell, colour);
        halo(f.at(-.5f * half, y + .5f * rise, b), 1.7f * rise, colour, .20f);
        halo(f.at(.5f * half, y + .5f * rise, b), 1.7f * rise, colour, .20f);
    }
    void bladeSign(const Frame& f, std::string_view text, vec3 topLeft, float cell, vec3 colour) {
        auto& wall = walls[sideOf(f.origin)];
        const float tall = 8 * cell * float(text.size());
        block(wall, f, {topLeft.x - cell, topLeft.y - tall, topLeft.z - .12f},
              {topLeft.x + 6 * cell, topLeft.y + cell, topLeft.z - .015f}, soot, true);
        lettering(wall, f, text, topLeft, cell, colour, true);
        halo(f.at(topLeft.x + 2.5f * cell, topLeft.y - .5f * tall, topLeft.z), .62f * tall, colour, .20f);
    }

    void city() {
        const Windows office{{.17f, .24f}, {.34f, .46f}, .44f};
        const auto landmark = [&](vec3 p, float radius) {
            lots.emplace_back(p.x, p.z, radius);
            return toward(p, centre);
        };
        // Rear, behind the train. A tall setback tower, a clock and the roof sign.
        tower(landmark({3.8f, 0, 26.6f}, 2.2f), {3.4f, 11.6f, 2.8f}, 4, limestone, office, Crown::spire,
              true);
        clockTower(landmark({-6.4f, 0, 22.2f}, 1.5f), 1.8f, 8.2f, sandstone);
        lots.emplace_back(-1.f, 18.4f, 2.7f);
        const Frame depot = looking({-1.f, 0, 18.4f}, {0, 0, -1});
        tower(depot, {5.4f, 4.9f, 2.1f}, 1, brick, {{.26f, .36f}, {.46f, .62f}, .5f}, Crown::plain, true);
        roofSign(depot, "NIGHT LINE", 5.35f, .9f, .084f, amber);

        // Right, with the moon left open between a domed library and a hotel.
        tower(landmark({21.3f, 0, -2.9f}, 1.9f), {3.f, 6.9f, 2.6f}, 2, limestone, office, Crown::dome, true);
        const Frame hotel = landmark({22.6f, 0, 7.1f}, 1.8f);
        tower(hotel, {2.5f, 8.4f, 2.2f}, 3, brick, office, Crown::lantern, true);
        bladeSign(hotel, "HOTEL", {-1.18f, 7.4f, 1.32f}, .062f, ruby); // Above the nearer roofs.

        // Left, where facades face the moon.
        tower(landmark({-20.2f, 0, 2.9f}, 1.6f), {2.f, 8.6f, 2.f}, 3, limestone, office, Crown::spire, true);
        tower(landmark({-24.f, 0, -2.2f}, 2.1f), {3.2f, 10.6f, 2.6f}, 4, bluestone, office, Crown::lantern,
              true);
        const Frame tea = landmark({-15.6f, 0, 6.4f}, 1.9f);
        house(tea, {3.f, 4.5f, 2.2f}, brick);
        bladeSign(tea, "TEA", {-1.42f, 2.75f, 1.32f}, .07f, teal);

        for (int i = -5; i <= 5; ++i)
            street({3.45f * float(i) + dice.range(-.2f, .2f), 0, 18.3f + dice.range(-.2f, .4f)});
        for (int i = 0; i < 26; ++i) {
            const float angle = tau * (float(i) + .5f) / 26;
            street(centre + (15.5f + dice.range(-.1f, .5f)) * vec3(std::cos(angle), 0, std::sin(angle)));
        }
        ring(19.8f, 32, false);
        ring(24.3f, 36, true);
        horizon();
    }

    // Platform and railway ---------------------------------------------------

    void pave(vec2 lo, vec2 hi, float y, vec3 colour) {
        paveQuad({vec3(lo.x, y, hi.y), vec3(hi.x, y, hi.y), vec3(hi.x, y, lo.y), vec3(lo.x, y, lo.y)},
                 colour);
    }
    void paveQuad(const std::array<vec3, 4>& p, vec3 colour) {
        std::array<vec2, 4> uv;
        for (std::size_t i = 0; i < 4; ++i)
            uv[i] = vec2(p[i].x, p[i].z) / pavingTile;
        const vec4 c(colour, 1);
        paved.face(p, std::array{c, c, c, c}, uv);
    }

    // Solid ground below everything, including the hall, so that no gap at a
    // sill or a corner can show the void.
    void ground() {
        constexpr int slices = 24;
        constexpr float r = groundRadius;
        for (int i = 0; i < 48; ++i) {
            const float t0 = tau * float(i) / 48, t1 = tau * float((i + 1) % 48) / 48;
            const vec4 dark(.022f, .025f, .030f, 1);
            stone.triangle({vec3(centre.x, -.62f, centre.z),
                            vec3(r * std::cos(t1), -.62f, centre.z + r * std::sin(t1)),
                            vec3(r * std::cos(t0), -.62f, centre.z + r * std::sin(t0))},
                           {dark, dark, dark});
        }
        // Roads on either side of the cutting, trimmed to the sky shell.
        const auto road = [&](float edge, bool beyond) {
            const float offset = edge - centre.z, reach = .995f * std::sqrt(r * r - offset * offset);
            for (int i = 0; i < slices; ++i) {
                const float x0 = reach * (2 * float(i) / float(slices) - 1),
                            x1 = reach * (2 * float(i + 1) / float(slices) - 1);
                const float s0 = std::sqrt(r * r - x0 * x0), s1 = std::sqrt(r * r - x1 * x1);
                const vec3 tone(.050f, .060f, .076f);
                if (beyond)
                    paveQuad({vec3(x0, roadLevel, centre.z + s0), vec3(x1, roadLevel, centre.z + s1),
                              vec3(x1, roadLevel, edge), vec3(x0, roadLevel, edge)},
                             tone);
                else
                    paveQuad({vec3(x0, roadLevel, edge), vec3(x1, roadLevel, edge),
                              vec3(x1, roadLevel, centre.z - s1), vec3(x0, roadLevel, centre.z - s0)},
                             tone);
            }
        };
        road(9.9f, false);
        road(15.4f, true);
    }

    // Deco standard with a flared glass, 3.5 m tall at scale 1. The light on the
    // ground follows X on the forecourts and Z on the much narrower platforms.
    void lamp(vec3 p, float scale, bool forecourt) {
        const Frame f = toward(p, centre);
        const Paint metal = plain({.030f, .042f, .046f}), brass = plain({.42f, .25f, .085f});
        const auto part = [&](Batch& out, float y, float r0, float r1, float h, const Paint& paint) {
            drum(out, f, {0, scale * y, 0}, scale * r0, scale * r1, scale * h, 6, paint);
        };
        part(iron, 0, .17f, .12f, .20f, metal);
        part(iron, .20f, .075f, .042f, 2.45f, metal);
        part(iron, 2.62f, .07f, .11f, .08f, brass);
        part(lamps, 2.70f, .10f, .17f, .44f, plain({1, .72f, .34f}));
        part(iron, 3.14f, .22f, .19f, .05f, brass);
        part(iron, 3.19f, .13f, .06f, .12f, metal);
        part(iron, 3.31f, .035f, 0, .20f, brass);
        const vec3 warm(1, .56f, .18f);
        halo(p + vec3(0, 2.92f * scale, 0), scale, warm, .42f);
        pool(p, (forecourt ? vec2(.85f, 1.75f) : vec2(1.75f, .85f)) * scale, warm, .26f);
        // The wet flags stretch the reflection toward the station. On the near
        // platform it has to end before the outer face of the hall at z 8.10.
        const vec3 shine = p + vec3(forecourt ? (p.x > 0 ? -.8f : .8f) : 0.f, .004f, forecourt ? 0.f : -.45f);
        pool(shine, forecourt ? vec2(1.05f, .17f) : vec2(.17f, .42f), {1, .70f, .34f}, .42f);
    }

    void platform() {
        constexpr float x = tunnelMouth, edge = 10.05f, opposite = 12.95f, farWall = 15.3f;
        const vec3 flags(.135f, .155f, .185f);
        pave({-x, 8.10f}, {x, edge}, 0, flags);
        pave({-x, opposite}, {x, farWall}, 0, flags);
        pave({8.12f, -9.f}, {12.6f, 8.10f}, 0, flags);
        pave({-12.6f, -9.f}, {-8.12f, 8.10f}, 0, flags);

        // Everything here is seen from the hall, so one frame facing it serves.
        // slab takes world corners and converts them to that frame.
        const Frame f = looking({0, 0, 0}, {0, 0, -1});
        const auto slab = [&](Batch& out, vec3 lo, vec3 hi, const Paint& paint, bool under = false) {
            block(out, f, {-hi.x, lo.y, -hi.z}, {-lo.x, hi.y, -lo.z}, paint, under);
        };
        const Paint coping = plain({.36f, .36f, .34f}), masonryTone = plain({.085f, .082f, .085f}),
                    gilt = plain({1, 1, 1}), metal = plain({.030f, .042f, .046f});
        slab(stone, {-x, -.62f, opposite}, {x, -.06f, opposite + .2f}, masonryTone);
        slab(stone, {-x, -.06f, opposite - .05f}, {x, .012f, opposite + .16f}, coping, true);
        slab(stone, {-x, -.05f, edge - .18f}, {x, .012f, edge + .02f}, coping);
        slab(gold, {-x, 0, 9.56f}, {x, .010f, 9.72f}, gilt);
        slab(gold, {-x, 0, opposite + .32f}, {x, .010f, opposite + .46f}, gilt);
        for (int i = 0; i < 64; ++i) { // Raised studs within view of the rear windows.
            const float at = -9.45f + .3f * float(i);
            slab(gold, {at - .05f, .010f, 9.59f}, {at + .05f, .022f, 9.69f}, gilt);
        }

        // Ballast with a mottled tone per corner, then sleepers and rails.
        constexpr int along = 80, across = 4;
        const float bed = tunnelMouth + .8f;
        const auto corner = [&](int i, int j) {
            return vec3(bed * (2 * float(i) / float(along) - 1), bedLevel + .035f * lattice(i + 400, j),
                        glm::mix(edge - .05f, opposite + .05f, float(j) / float(across)));
        };
        const auto pebble = [&](int i, int j) {
            return vec4((.045f + .060f * lattice(i, j + 300)) * vec3(1, .98f, .96f), 1);
        };
        for (int i = 0; i < along; ++i)
            for (int j = 0; j < across; ++j)
                stone.quad(
                    {corner(i, j + 1), corner(i + 1, j + 1), corner(i + 1, j), corner(i, j)},
                    std::array{pebble(i, j + 1), pebble(i + 1, j + 1), pebble(i + 1, j), pebble(i, j)});
        for (int i = 0; i < 70; ++i) {
            const float at = .7f * (float(i) - 34.5f);
            slab(stone, {at - .12f, bedLevel - .02f, trackCentre - 1.2f},
                 {at + .12f, railTop - .11f, trackCentre + 1.2f},
                 plain(vec3(.070f, .052f, .038f) * (.75f + .5f * lattice(i, 811))));
        }
        for (float side : {-.78f, .78f}) {
            const float z = trackCentre + side;
            slab(iron, {-bed, railTop - .12f, z - .065f}, {bed, railTop - .09f, z + .065f}, metal);
            slab(iron, {-bed, railTop - .09f, z - .018f}, {bed, railTop - .03f, z + .018f}, metal);
            slab(iron, {-bed, railTop - .03f, z - .035f}, {bed, railTop, z + .035f},
                 plain({.50f, .53f, .57f}));
        }

        // Opposite platform with a low wall, a name board and two shelters.
        slab(stone, {-x, 0, farWall}, {x, .92f, farWall + .2f}, masonryTone);
        slab(stone, {-x, .92f, farWall - .05f}, {x, 1.f, farWall + .25f}, coping, true);
        const Frame board = looking({0, 0, farWall - .1f}, {0, 0, -1});
        block(iron, board, {-1.35f, 1.08f, -.06f}, {1.35f, 1.66f, 0}, plain({.012f, .045f, .048f}), true);
        for (float a : {-1.15f, 1.15f})
            block(iron, board, {a - .03f, 0, -.05f}, {a + .03f, 1.08f, -.01f}, metal);
        lettering(lamps, board, "CENTRAL", {-.5f * font::width("CENTRAL", .055f), 1.56f, .012f}, .055f,
                  {.55f, .38f, .16f});
        for (float side : {-8.6f, 8.6f}) {
            slab(iron, {side - 1.9f, 2.45f, 13.55f}, {side + 1.9f, 2.53f, 15.2f}, metal, true);
            slab(gold, {side - 1.9f, 2.43f, 13.51f}, {side + 1.9f, 2.55f, 13.55f}, gilt, true);
            slab(lamps, {side - 1.3f, 2.40f, 14.2f}, {side + 1.3f, 2.44f, 14.34f}, plain({.8f, .56f, .26f}),
                 true);
            for (float post : {-1.7f, 0.f, 1.7f})
                slab(iron, {side + post - .045f, 0, 14.95f}, {side + post + .045f, 2.45f, 15.04f}, metal);
            slab(iron, {side - 1.2f, .42f, 14.55f}, {side + 1.2f, .48f, 14.95f}, plain({.11f, .055f, .028f}),
                 true);
            pool({side, 0, 14.2f}, {2.4f, .95f}, {1, .62f, .24f}, .28f);
        }

        // Lamps stand behind the piers of the rear wall and leave each opening clear.
        for (float at : {3.3f, 8.3f, 13.4f, 18.6f})
            for (float side : {-at, at})
                lamp({side, 0, 9.f}, 1, false);
        for (float at : {5.6f, 11.8f, 17.4f})
            for (float side : {-at, at})
                lamp({side, 0, 14.3f}, .92f, false);
        for (float side : {-1.f, 1.f}) {
            for (float z : {-3.4f, 3.8f, 7.6f})
                lamp({side * 11.7f, 0, z}, 1, true);
            // Railing between the forecourt and the road.
            const Frame fence = looking({side * 12.45f, 0, 0}, {-side, 0, 0});
            for (float y : {.14f, .88f})
                block(iron, fence, {-8.1f, y, -.02f}, {8.1f, y + .04f, .02f}, metal, true);
            for (int i = 0; i <= 45; ++i) {
                const float at = -8.1f + .36f * float(i);
                const float wide = i % 5 ? .012f : .035f, tall = i % 5 ? .98f : 1.12f;
                block(iron, fence, {at - wide, 0, -wide}, {at + wide, tall, wide}, metal);
            }
            tunnel(side);
        }
    }

    // The track leaves through a stone portal. Its dark end wall hides a train.
    void tunnel(float side) {
        const Frame f = looking({side * tunnelMouth, 0, trackCentre}, {-side, 0, 0});
        auto& wall = walls[side > 0 ? right : left];
        const float open = 1.95f, deep = -.95f, low = -.62f;
        for (float s : {-1.f, 1.f}) {
            block(wall, f, {s * 2.475f - .525f, low, deep}, {s * 2.475f + .525f, trackHeadroom, 0},
                  bluestone);
            block(wall, f, {s * 2.75f - .2f, low, 0}, {s * 2.75f + .2f, 5.15f, .16f}, limestone);
            block(wall, f, {s * 1.72f - .23f, trackHeadroom - .22f, deep},
                  {s * 1.72f + .23f, trackHeadroom, 0}, bluestone, true);
        }
        block(wall, f, {-3, trackHeadroom, deep}, {3, 4.95f, 0}, bluestone, true);
        block(wall, f, {-3.15f, 4.86f, deep}, {3.15f, 5.02f, .22f}, limestone, true);
        block(wall, f, {-1.2f, 5.02f, deep}, {1.2f, 5.3f, .1f}, bluestone);
        block(wall, f, {-.55f, 5.3f, deep}, {.55f, 5.56f, .1f}, limestone);
        block(wall, f, {-.2f, trackHeadroom, 0}, {.2f, 4.4f, .12f}, limestone, true);
        const float end = deep + .25f; // In front of the horizon ring, which starts .77 m past the mouth.
        wall.fill({f.at(-open, low, end), f.at(open, low, end), f.at(open, trackHeadroom, end),
                   f.at(-open, trackHeadroom, end)},
                  vec4(.002f, .003f, .005f, 1));
        const vec3 signal = side > 0 ? ruby : teal;
        disc(wall, f, {-1.55f, 4.28f, .02f}, .17f, 12, {.008f, .010f, .012f, 1});
        disc(wall, f, {-1.55f, 4.28f, .035f}, .11f, 12, vec4(signal, 1));
        const vec3 p = f.at(-1.55f, 4.28f, .04f);
        halo(p, .6f, signal, .32f);
    }

    void heavens() {
        constexpr int around = 64, rows = 12;
        const auto point = [](int i, int j) {
            return centre + domeRadius * skyDirection(tau * float(i % around) / float(around),
                                                      glm::mix(domeLow, domeHigh, float(j) / float(rows)));
        };
        const auto uv = [](float i, int j) { // Row centres, so wrapping never blends top and bottom.
            const float down = 1 - float(j) / float(rows);
            return vec2(i / float(around), (.5f + down * float(skyHeight - 1)) / float(skyHeight));
        };
        const vec4 white(1);
        for (int i = 0; i < around; ++i) {
            const float u = float(i);
            for (int j = 0; j + 1 < rows; ++j)
                sky.face(std::array{point(i, j), point(i + 1, j), point(i + 1, j + 1), point(i, j + 1)},
                         std::array{white, white, white, white},
                         std::array{uv(u, j), uv(u + 1, j), uv(u + 1, j + 1), uv(u, j + 1)});
            const vec3 zenith = centre + domeRadius * up;
            sky.face(std::array{point(i, rows - 1), point(i + 1, rows - 1), zenith},
                     std::array{white, white, white},
                     std::array{uv(u, rows - 1), uv(u + 1, rows - 1), uv(u + .5f, rows)});
        }

        const auto card = [](vec3 direction, float distance, vec2 half) {
            const vec3 c = centre + distance * direction, n = -direction;
            const vec3 r = half.x * glm::normalize(glm::cross(up, n)),
                       u = half.y * glm::normalize(glm::cross(n, r));
            return std::array{c - r - u, c + r - u, c + r + u, c - r + u};
        };
        moon.fill(card(moonDirection, moonDistance, vec2(1.2f / moonDisc)), white);
        for (int i = 0; i < 640; ++i) {
            const float height = dice.range(.05f, .97f), azimuth = tau * dice.next();
            const float size = dice.next(), hue = dice.next();
            const vec3 d = skyDirection(azimuth, std::asin(height));
            const float shine = (.16f + .84f * size * size * size) * (1 - .9f * cloud(d)) *
                                glm::smoothstep(.02f, .22f, height);
            if (glm::dot(d, moonDirection) > .975f || shine < .05f)
                continue;
            const vec4 colour(shine * glm::mix(vec3(1, .80f, .58f), vec3(.70f, .84f, 1), hue), 1);
            const float half = .014f + .020f * size * size;
            stars.fill(card(d, 29.1f, vec2(half)), colour);
            if (size > .985f) { // A few bright stars get a fine cross.
                const vec4 faint(.45f * vec3(colour), 1);
                stars.fill(card(d, 29.12f, {6 * half, .25f * half}), faint);
                stars.fill(card(d, 29.14f, {.25f * half, 6 * half}), faint);
            }
        }
    }
};
} // namespace detail

// Adds one static group with at most 20 draws in world space. Call it once per
// builder, outside the gameplay pools, and leave the nodes where they are.
inline void build(props::Builder& b) {
    using namespace detail;
    Exterior e;
    e.heavens();
    e.city();
    e.ground();
    e.platform();
    auto skyMap = detail::sky(), moonMap = detail::moon(), glowMap = softGlow();
    auto flags = paving();

    const auto unlit = [](std::string name, glm::vec3 emissive = glm::vec3(0)) {
        auto m = props::finish(std::move(name), glm::vec3(1), 1, 0, emissive);
        m.unlit = true;
        return m;
    };
    const auto blended = [&](std::string name, glm::vec3 emissive = glm::vec3(0)) {
        auto m = unlit(std::move(name), emissive);
        m.blend = true;
        return m;
    };
    const auto root = b.group(glm::mat4(1), {}, "Night Shift skyline");
    const auto add = [&](Batch& batch, const props::MaterialId& material, const char* name) {
        if (!batch.empty())
            b.mesh(batch.take(), material, glm::mat4(1), root, name);
    };
    const auto skyTexture = b.texture(std::move(skyMap)), moonTexture = b.texture(std::move(moonMap)),
               glowTexture = b.texture(std::move(glowMap)), flagAlbedo = b.texture(std::move(flags.albedo)),
               flagSurface = b.texture(std::move(flags.surface));

    add(e.sky, b.material(unlit("Night Shift sky"), {.albedo = skyTexture}), "Night sky");
    const auto city = b.material(unlit("Night Shift city"));
    add(e.stars, city, "Stars");
    static constexpr std::array<const char*, sideCount> wallNames{"City rear", "City right", "City left",
                                                                  "City back"},
        haloNames{"Halos rear", "Halos right", "Halos left", "Halos back"};
    for (std::size_t i = 0; i < sideCount; ++i)
        add(e.walls[i], city, wallNames[i]);
    add(e.glow, b.material(unlit("Night Shift bright windows", {1.15f, .48f, .07f})), "City lights");
    add(e.lamps, b.material(unlit("Night Shift lamp glow", {2.6f, 1.4f, .42f})), "Platform lights");
    add(e.paved,
        b.material(props::finish("Night Shift wet paving", glm::vec3(1), .62f, 0, {.003f, .005f, .008f}),
                   {.albedo = flagAlbedo, .orm = flagSurface}),
        "Wet paving");
    add(e.stone,
        b.material(props::finish("Night Shift track stone", glm::vec3(1), .85f, 0, {.002f, .003f, .005f})),
        "Platform stone");
    add(e.iron,
        b.material(props::finish("Night Shift ironwork", glm::vec3(1), .34f, .35f, {.004f, .006f, .009f})),
        "Ironwork and rails");
    add(e.gold,
        b.material(
            props::finish("Night Shift safety gold", {.86f, .54f, .13f}, .34f, 0, {.20f, .11f, .018f})),
        "Gold safety edge");
    add(e.moon, b.material(blended("Night Shift moon", {.42f, .41f, .36f}), {.albedo = moonTexture}),
        "Full moon");
    const auto halo = b.material(blended("Night Shift halo"), {.albedo = glowTexture});
    for (std::size_t i = 0; i < sideCount; ++i)
        add(e.halos[i], halo, haloNames[i]);
}
} // namespace shift::skyline
