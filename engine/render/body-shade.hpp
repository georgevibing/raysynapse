// SPDX-License-Identifier: MIT
#pragma once
#include "lights.hpp"
#include <string>

// Soft shade behind characters, worked out from capsules instead of a shadow map. A few capsules
// follow the joints of each body. Near them the sky, the bounce and every unshadowed lamp dim, so
// feet stand on the ground in a scene whose light is baked. See docs/body-shade.md.
namespace engine::render::shade {
// A round limb from a to b in world metres. Capsules with the same body number in a row belong
// together and are skipped together. Equal ends make a ball.
struct Capsule {
    glm::vec3 a{};
    float radius = .1f;
    glm::vec3 b{};
    std::uint32_t body = 0;
    bool operator==(const Capsule&) const = default;
};
struct Options {
    float ambient = 1;    // Strength on ambient, environment and bounced light, 0 to 1.
    float lamps = 1;      // Strength on lamps without a shadow of their own, 0 to 1.
    float softness = .12f; // Width of a lamp's half shadow per metre behind the body, .001 to 1.
    float reach = 4;      // Metres from the body where the shade has faded out, .1 to 100.
    // Share of `ambient` that a body keeps on its own surface, 0 to 1. A capsule around loose cloth
    // reaches past the limb, so at full strength an arm leaves a black stain on its own coat.
    float self = .5f;
    bool operator==(const Options&) const = default;
};
constexpr std::uint32_t MAX_BODIES = 64, MAX_PARTS = 16;
struct Stats {
    std::uint32_t bodies = 0, capsules = 0, bytes = 0; // bytes: uploaded with every view.
};

inline void validate(std::span<const Capsule> capsules, const Options& options = {}) {
    const auto within = [](float v, float low, float high) { return v >= low && v <= high; };
    if (!within(options.ambient, 0, 1) || !within(options.lamps, 0, 1) || !within(options.softness, .001f, 1) ||
        !within(options.reach, .1f, 100) || !within(options.self, 0, 1))
        throw std::invalid_argument("Body shade needs strengths from 0 to 1, softness from .001 to 1 and reach from "
                                    ".1 to 100 metres");
    std::uint32_t bodies = 0, parts = 0;
    for (std::size_t i = 0; i < capsules.size(); ++i) {
        const auto& c = capsules[i];
        if (!std::isfinite(glm::dot(c.a, c.a)) || !std::isfinite(glm::dot(c.b, c.b)) || !within(c.radius, .001f, 100))
            throw std::invalid_argument("Body shade capsule " + std::to_string(i) +
                                        " needs finite ends and a radius from .001 to 100 metres");
        parts = i && capsules[i - 1].body == c.body ? parts + 1 : 1;
        bodies += parts == 1;
        if (parts > MAX_PARTS)
            throw std::invalid_argument("Body " + std::to_string(c.body) + " has more than 16 capsules in a row");
    }
    if (bodies > MAX_BODIES)
        throw std::invalid_argument("Body shade holds at most 64 bodies. Leave out the ones far from the camera");
}

// Share of an evenly bright sky above the surface that one capsule hides, weighted as a matt
// surface weighs it. The slab form factor is exact for a long thin limb. The nearest ball
// covers the view onto its end. body-shade.slang mirrors these functions.
inline float hiddenSky(const Capsule& c, glm::vec3 p, glm::vec3 n) {
    const auto axis = c.b - c.a, d = c.a - p;
    const float length = glm::length(axis), r = c.radius;
    const auto u = length > 1.e-4f ? axis / length : glm::vec3(0);
    const float along = glm::dot(d, u);
    const auto nearest = d + u * glm::clamp(-along, 0.f, length);
    const float l = std::max(glm::length(nearest), 1.e-4f);
    const float ball = std::max(0.f, glm::dot(n, nearest) / l) * std::min(1.f, r * r / (l * l));
    if (length <= 1.e-4f)
        return ball;
    const auto across = d - along * u;
    const float h = std::max(glm::length(across), r), A = glm::dot(n, across), B = glm::dot(n, u);
    float low = along - .5f * r, high = along + length + .5f * r;
    if (B > 1.e-4f)
        low = std::max(low, -A / B);
    else if (B < -1.e-4f)
        high = std::min(high, -A / B);
    else if (A <= 0)
        return ball;
    if (high <= low)
        return ball;
    const float h2 = h * h, ql = h2 + low * low, qh = h2 + high * high;
    const float slab = (A * ((high / qh - low / ql) + (std::atan(high / h) - std::atan(low / h)) / h) / h2 +
                        B * (1 / ql - 1 / qh)) *
                       r * h * std::numbers::inv_pi_v<float>;
    return glm::clamp(std::max(slab, ball), 0.f, 1.f);
}

// 1 where the surface at p with normal n is the skin or cloth of this limb: the limb lies behind
// it, at most a quarter of its radius away, or it hangs inside the capsule. 0 for a floor or a wall.
inline float wraps(const Capsule& c, glm::vec3 p, glm::vec3 n) {
    const auto axis = c.b - c.a;
    const float aa = glm::dot(axis, axis);
    const auto to = c.a + axis * (aa > 1.e-8f ? glm::clamp(glm::dot(p - c.a, axis) / aa, 0.f, 1.f) : 0.f) - p;
    const float l = std::max(glm::length(to), 1.e-4f);
    const float out = 4 * l / c.radius;
    return std::max(glm::clamp(-4 * glm::dot(n, to) / l, 0.f, 1.f) * glm::clamp(6 - out, 0.f, 1.f), glm::clamp(4 - out, 0.f, 1.f));
}

// Share of a lamp that one capsule hides. toLight has length one. The lamp looks as wide as the
// softness makes it, so a thin limb far from the ground leaves a faint wide mark.
inline float hiddenLamp(const Capsule& c, glm::vec3 p, glm::vec3 toLight, float distance, float softness) {
    const auto axis = c.b - c.a, d = p - c.a;
    const float aa = glm::dot(axis, axis), al = glm::dot(axis, toLight);
    const float den = aa - al * al;
    float s = den > 1.e-6f * aa ? glm::clamp((glm::dot(axis, d) - al * glm::dot(toLight, d)) / den, 0.f, 1.f) : .5f;
    float t = glm::dot(c.a + s * axis - p, toLight);
    s = aa > 1.e-8f ? glm::clamp(glm::dot(d + t * toLight, axis) / aa, 0.f, 1.f) : 0.f;
    t = glm::dot(c.a + s * axis - p, toLight);
    if (t <= 0 || t >= distance)
        return 0;
    const float away = glm::length(d + t * toLight - s * axis), r = c.radius, w = std::max(softness * t, 1.e-3f);
    const float covered = glm::clamp((std::min(away + r, w) - std::max(away - r, -w)) / (2 * w), 0.f, 1.f);
    // The surface of the body itself starts at t = 0.
    return covered * covered * (3 - 2 * covered) * std::min(1.f, t / r);
}

namespace detail {
constexpr std::uint32_t HEADER = 16, BODY = 16, PART = 8, CELLS = 64;
struct Body {
    glm::vec3 center{}; // Ball around everything, for the screen grid.
    float radius = 0;
    std::uint32_t first = 0, count = 0;
    glm::vec3 a{}, b{}; // Axis of one capsule around everything, of radius `tight`.
    float tight = 0;
    float thick = 0; // Radius with which that axis alone hides as much sky from afar as all the parts.
    float start = 0; // Metres from the axis where the one capsule starts to stand in for the parts.
    [[nodiscard]] Capsule whole() const { return {a, thick, b}; }
    [[nodiscard]] float away(glm::vec3 p) const {
        const auto axis = b - a;
        const float aa = glm::dot(axis, axis);
        return glm::distance(p, a + axis * (aa > 1.e-8f ? glm::clamp(glm::dot(p - a, axis) / aa, 0.f, 1.f) : 0.f));
    }
    // 0 near the body, where every limb counts, to 1 half of `start` farther out.
    [[nodiscard]] float distant(glm::vec3 p) const { return glm::clamp((away(p) - start) * 2 / start, 0.f, 1.f); }
    [[nodiscard]] float fade(glm::vec3 p, float reach) const {
        const float x = glm::clamp((away(p) - tight) / reach, 0.f, 1.f);
        return (1 - x * x) * (1 - x * x);
    }
};
// One body for each run of capsules with the same number.
inline std::vector<Body> group(std::span<const Capsule> capsules) {
    std::vector<Body> out;
    for (std::uint32_t i = 0; i < capsules.size();) {
        std::uint32_t end = i;
        glm::vec3 low(std::numeric_limits<float>::max()), high(-low), mean(0);
        for (; end < capsules.size() && capsules[end].body == capsules[i].body; ++end) {
            const auto& c = capsules[end];
            low = glm::min(low, glm::min(c.a, c.b) - c.radius), high = glm::max(high, glm::max(c.a, c.b) + c.radius);
            mean += c.a + c.b;
        }
        const auto parts = capsules.subspan(i, end - i);
        Body body{(low + high) * .5f, 0, i, end - i};
        mean /= 2 * float(parts.size());
        // The longest direction of the limb ends.
        glm::mat3 spread(0);
        for (const auto& c : parts) {
            body.radius = std::max(body.radius, c.radius + std::max(glm::distance(body.center, c.a), glm::distance(body.center, c.b)));
            spread += glm::outerProduct(c.a - mean, c.a - mean) + glm::outerProduct(c.b - mean, c.b - mean);
        }
        glm::vec3 axis(0);
        axis[spread[0][0] > spread[1][1] ? (spread[0][0] > spread[2][2] ? 0 : 2) : (spread[1][1] > spread[2][2] ? 1 : 2)] = 1;
        for (int step = 0; step < 16; ++step)
            if (const auto next = spread * axis; glm::dot(next, next) > 1.e-16f)
                axis = glm::normalize(next);
        float bottom = std::numeric_limits<float>::max(), top = -bottom, wide = 0;
        for (const auto& c : parts)
            for (const auto& p : {c.a, c.b}) {
                const float along = glm::dot(p - mean, axis);
                bottom = std::min(bottom, along - c.radius), top = std::max(top, along + c.radius);
                wide = std::max(wide, glm::distance(p - mean, along * axis) + c.radius);
            }
        const float half = std::max(0.f, .5f * (top - bottom) - wide), middle = .5f * (top + bottom);
        body.a = mean + axis * (middle - half), body.b = mean + axis * (middle + half);
        for (const auto& c : parts)
            body.tight = std::max(body.tight, c.radius + std::max(body.away(c.a), body.away(c.b)));
        // Match the sky hidden from four sides, a little past where the one capsule takes over.
        body.start = 1.5f * (half + body.tight);
        const auto side = glm::normalize(glm::cross(axis, std::abs(axis.x) < .7f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0)));
        float all = 0, one = 0;
        for (const auto& to : {side, -side, glm::cross(axis, side), glm::cross(side, axis)}) {
            const auto p = .5f * (body.a + body.b) + to * (1.25f * body.start);
            float open = 1;
            for (const auto& c : parts)
                open *= 1 - hiddenSky(c, p, -to);
            all += 1 - open, one += hiddenSky({body.a, body.tight, body.b}, p, -to);
        }
        body.thick = body.tight * glm::clamp(all / std::max(one, 1.e-6f), .05f, 1.f);
        out.push_back(body);
        i = end;
    }
    return out;
}
} // namespace detail

// The open share of the sky and of one lamp behind every capsule, as the picture shows them.
// For tests and for code that lights something itself.
[[nodiscard]] inline float openSky(std::span<const Capsule> capsules, glm::vec3 p, glm::vec3 n,
                                   const Options& options = {}) {
    float open = 1;
    for (const auto& body : detail::group(capsules)) {
        const float weight = options.ambient * body.fade(p, options.reach);
        float parts = 1, own = 0;
        for (const auto& c : capsules.subspan(body.first, body.count))
            parts *= 1 - weight * hiddenSky(c, p, n), own = std::max(own, wraps(c, p, n));
        parts = glm::mix(parts, 1.f, own * (1 - options.self));
        open *= glm::mix(parts, 1 - weight * hiddenSky(body.whole(), p, n), body.distant(p));
    }
    return open;
}
[[nodiscard]] inline float openLamp(std::span<const Capsule> capsules, glm::vec3 p, glm::vec3 lamp,
                                    const Options& options = {}) {
    const auto to = lamp - p;
    const float distance = glm::length(to);
    float open = 1;
    if (distance > 0)
        for (const auto& body : detail::group(capsules))
            for (const auto& c : capsules.subspan(body.first, body.count))
                open *= 1 - options.lamps * body.fade(p, options.reach) *
                                hiddenLamp(c, p, to / distance, distance, options.softness);
    return open;
}

// The words behind the light list: header, bodies, capsules and a map of the ground with a mask
// of the bodies in reach of each square. The map serves every eye, a mirrored one too. Offsets
// are absolute words, so the list can sit anywhere in the buffer.
class Set {
    Stats info{};

  public:
    [[nodiscard]] const Stats& stats() const { return info; }
    // Append to words and return where the list starts, or 0 without a capsule.
    std::uint32_t append(std::vector<std::uint32_t>& words, std::span<const Capsule> capsules, const Options& options = {}) {
        using namespace detail;
        info = {};
        if (capsules.empty() || (options.ambient == 0 && options.lamps == 0))
            return 0;
        const auto bodies = group(capsules);
        const auto start = std::uint32_t(words.size()), count = std::uint32_t(bodies.size());
        const auto parts = start + HEADER + count * BODY, grid = parts + std::uint32_t(capsules.size()) * PART;
        // Squares of one metre, or larger where 64 of them do not span the crowd. The margin covers
        // the difference between this position and the one that a pixel interpolates.
        const auto spread = [&](const Body& b) { return b.tight + options.reach + .01f; };
        glm::vec2 low(std::numeric_limits<float>::max()), high(-low);
        for (const auto& b : bodies) {
            const glm::vec2 from(b.a.x, b.a.z), to(b.b.x, b.b.z);
            low = glm::min(low, glm::min(from, to) - spread(b)), high = glm::max(high, glm::max(from, to) + spread(b));
        }
        const float cell = std::max({1.f, (high.x - low.x) / float(CELLS), (high.y - low.y) / float(CELLS)});
        const auto across = [&](float size) { return std::clamp(std::uint32_t(std::ceil(size / cell)), 1u, CELLS); };
        const auto nx = across(high.x - low.x), nz = across(high.y - low.y), stride = (count + 31) / 32;
        const auto end = std::size_t(grid) + std::size_t(nx) * nz * stride;
        if (end > lights::MAX_BYTES / 4)
            throw std::length_error("Body shade and the local light grid exceed 4 MiB. Increase "
                                    "lights::Options::tileSize");
        words.resize(end);
        const auto put = [&](std::uint32_t at, const auto&... value) {
            ((words[at++] = std::bit_cast<std::uint32_t>(value)), ...);
        };
        put(start, count, stride, nx, nz, low.x, grid, options.ambient, options.lamps, options.softness,
            1 / options.reach, 1 - options.self, low.y, 1 / cell, 0u, 0u, 0u);
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto& b = bodies[i];
            put(start + HEADER + i * BODY, b.a.x, b.a.y, b.a.z, b.tight, b.b.x, b.b.y, b.b.z, b.thick,
                parts + b.first * PART, parts + (b.first + b.count) * PART, b.start, 2 / b.start, 0u, 0u, 0u, 0u);
            // The squares whose middle lies within reach and half a diagonal of the body's axis.
            const glm::vec2 from(b.a.x, b.a.z), axis = glm::vec2(b.b.x, b.b.z) - from;
            const float aa = glm::dot(axis, axis), wide = spread(b), limit = wide + .7072f * cell;
            const auto first = (glm::min(from, from + axis) - wide - low) / cell, last = (glm::max(from, from + axis) + wide - low) / cell;
            const auto at = [](float v, std::uint32_t size) { return std::uint32_t(std::clamp(v, 0.f, float(size - 1))); };
            for (auto z = at(first.y, nz); z <= at(last.y, nz); ++z)
                for (auto x = at(first.x, nx); x <= at(last.x, nx); ++x) {
                    const auto d = low + (glm::vec2(x, z) + .5f) * cell - from;
                    const auto off = d - axis * (aa > 1.e-8f ? glm::clamp(glm::dot(d, axis) / aa, 0.f, 1.f) : 0.f);
                    if (glm::dot(off, off) <= limit * limit)
                        words[grid + (x + std::size_t(z) * nx) * stride + i / 32] |= 1u << i % 32;
                }
        }
        for (std::uint32_t i = 0; i < capsules.size(); ++i) {
            const auto& c = capsules[i];
            put(parts + i * PART, c.a.x, c.a.y, c.a.z, c.radius, c.b.x, c.b.y, c.b.z, 0u);
        }
        info = {count, std::uint32_t(capsules.size()), std::uint32_t(end - start) * 4};
        return start;
    }
};
} // namespace engine::render::shade
