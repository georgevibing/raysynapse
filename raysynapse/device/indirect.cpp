// SPDX-License-Identifier: MIT
#include "pipeline.hpp"
#include <numbers>

namespace raysynapse::gpu {
namespace {
using glm::vec3;
using glm::vec4;
constexpr float pi = std::numbers::pi_v<float>;

bool canLight(const IndirectSurface& s) {
    return s.emission != vec3(0) || s.albedo != vec3(0);
}

vec3 normal(const IndirectSurface& s) {
    return glm::normalize(glm::cross(s.u, s.v));
}

// Every rectangle is opaque from both sides, including black, non-emitting ones.
// Parameterize an infinite sun ray or the open segment to a local light.
bool visible(std::span<const IndirectSurface> surfaces, const IndirectSurface& from, vec3 origin,
             vec3 ray, float end) {
    for (const auto& wall : surfaces) {
        if (&wall == &from)
            continue;
        const auto n = normal(wall);
        const float den = dot(n, ray);
        if (den == 0)
            continue;
        const float t = dot(n, wall.center - origin) / den;
        if (t <= 0 || t >= end)
            continue;
        const auto hit = origin + ray * t - wall.center;
        if (std::abs(dot(hit, wall.u)) <= dot(wall.u, wall.u) &&
            std::abs(dot(hit, wall.v)) <= dot(wall.v, wall.v))
            return false;
    }
    return true;
}

// Radiance that a surface emits and reflects. w: the part that comes from the sun, which cloud shadow
// attenuates.
vec4 outgoing(std::span<const IndirectSurface> surfaces, const IndirectSurface& s, vec3 p,
              const Lighting& light, std::span<const render::lights::Light> locals) {
    if (s.albedo == vec3(0))
        return vec4(s.emission, 0);
    const auto n = normal(s), sun = glm::normalize(light.direction);
    vec3 incoming{0};
    if (dot(n, sun) > 0 && (light.layers & 1) && visible(surfaces, s, p, sun, std::numeric_limits<float>::max()))
        incoming += light.radiance * dot(n, sun);
    const auto sunny = s.albedo * (incoming / pi);
    const auto point = light.pointPosition - p;
    if (light.pointIntensity != vec3(0) && dot(n, point) > 0 && visible(surfaces, s, p, point, 1))
        incoming += light.pointIntensity * (dot(n, glm::normalize(point)) / std::max(.001f, dot(point, point)));

    // Same physical radius, range window and squared cone as shaders/lights.slang.
    // Test the whole list here. A light outside the camera tiles can still contribute.
    for (const auto& l : locals) {
        const auto d = l.position - p;
        const float d2 = dot(d, d), r2 = l.range * l.range;
        if (!(l.layers & 1) || d2 == 0 || dot(n, d) <= 0 || (r2 > 0 && d2 >= r2))
            continue;
        const vec3 axis = d / std::sqrt(d2);
        float weight = 1;
        if (r2 > 0)
            weight *= 1 - (d2 / r2) * (d2 / r2);
        if (l.outer > 0) {
            const auto chord = glm::normalize(l.direction) + axis;
            const auto edge = [](float angle) { return 4 * std::pow(std::sin(.5 * angle), 2); };
            const auto outer = edge(l.outer);
            weight *= float(std::clamp((outer - dot(chord, chord)) / (outer - edge(l.inner)), 0., 1.));
        }
        if (weight > 0 && visible(surfaces, s, p, d, 1))
            incoming += l.intensity * (dot(n, axis) * weight * weight / std::max(l.radius * l.radius, d2));
    }
    const auto all = s.emission + s.albedo * (incoming / pi);
    const auto sum = [](vec3 c) { return c.x + c.y + c.z; };
    return vec4(all, sum(all) > 0 ? sum(sunny) / sum(all) : 0.f);
}
} // namespace

void Pipeline::setIndirectSurfaces(std::span<const IndirectSurface> surfaces) {
    preparedOptions.call(detail::Option::Pipeline_setIndirectSurfaces);
    if (preparing)
        throw std::logic_error("Call setIndirectSurfaces between draws");
    if (surfaces.size() > 32)
        throw std::invalid_argument("setIndirectSurfaces accepts at most 32 rectangles");
    for (std::size_t i = 0; i < surfaces.size(); ++i) {
        const auto& s = surfaces[i];
        const auto inRange = [](vec3 v, float limit) {
            return glm::all(glm::greaterThanEqual(v, vec3(0))) && glm::all(glm::lessThanEqual(v, vec3(limit)));
        };
        const float u = glm::length(s.u), v = glm::length(s.v);
        if (!inRange(glm::abs(s.center), 1.e6f) || !(u >= .001f && u <= 1.e4f && v >= .001f && v <= 1.e4f) ||
            !(std::abs(dot(s.u, s.v)) <= 1.e-5f * u * v) ||
            !inRange(s.albedo, 1) || !inRange(s.emission, 1.e12f))
            throw std::invalid_argument("Invalid IndirectSurface[" + std::to_string(i) +
                                        "] center, orthogonal half-axes u/v, albedo or emission");
    }
    if (std::ranges::equal(patches, surfaces))
        return;
    patches.assign(surfaces.begin(), surfaces.end());
    direct.lightsChanged = true;
    for (auto& view : views)
        view->history.lightsChanged = true;
}

void Pipeline::prepareIndirect(Packet& packet, const Lighting& light, const Effects& effects) {
    packet.patchOffset = 0;
    if (patches.empty() || !effects.indirect || !effects.bounceRadius)
        return;
    // Keep the existing light header, clustered masks and page table offsets unchanged.
    // The base word index fits exactly in a float. See shaders/indirect.slang.
    const unsigned side = effects.indirectGrid;
    // Bound the worst case before shading. A light moving or switching on must
    // never invalidate an accepted draw. Black dividers only count as blockers.
    const std::size_t cells = std::ranges::count_if(patches, canLight) * side * side;
    if (cells * patches.size() > 256)
        throw std::invalid_argument("IndirectSurface potential cells x rectangles exceeds 256. "
                                    "Reduce Effects::indirectGrid or the surface list");
    const std::size_t words = packet.lightWords.size() + 4 + 16 * patches.size() + 8 * cells;
    if (words > render::lights::MAX_BYTES / 4)
        throw std::length_error("IndirectSurface and local light grid exceed 4 MiB. Increase lights::Options::tileSize");
    patchWords.reserve(words);
    patchWords.assign(packet.lightWords.begin(), packet.lightWords.end());
    packet.patchOffset = unsigned(patchWords.size());
    const auto write = [&](vec4 value) {
        const auto packed = std::bit_cast<std::array<std::uint32_t, 4>>(value);
        patchWords.insert(patchWords.end(), packed.begin(), packed.end());
    };
    write({float(patches.size()), 0, 0, 0});
    const auto table = patchWords.size();
    patchWords.resize(table + 16 * patches.size());
    for (std::size_t i = 0; i < patches.size(); ++i) {
        const auto& s = patches[i];
        const auto start = patchWords.size();
        const float area = 4 * glm::length(glm::cross(s.u, s.v)) / float(side * side);
        if (canLight(s)) {
            for (unsigned y = 0; y < side; ++y)
                for (unsigned x = 0; x < side; ++x) {
                    const auto p = s.center + s.u * ((2 * x + 1.f) / side - 1) + s.v * ((2 * y + 1.f) / side - 1);
                    const auto radiance = outgoing(patches, s, p, light, sources);
                    if (vec3(radiance) == vec3(0))
                        continue;
                    if (!glm::all(glm::lessThanEqual(vec3(radiance), vec3(1.e25f))))
                        throw std::invalid_argument("IndirectSurface outgoing light out of range");
                    write({p, area});
                    write(radiance);
                }
        }
        const std::array<vec4, 4> shape{vec4(s.center, float(start)), vec4(normal(s), float(patchWords.size())),
                                        vec4(s.u / dot(s.u, s.u), 0), vec4(s.v / dot(s.v, s.v), 0)};
        const auto packed = std::bit_cast<std::array<std::uint32_t, 16>>(shape);
        std::copy(packed.begin(), packed.end(), patchWords.begin() + table + i * 16);
    }
    packet.lightWords = patchWords;
}
} // namespace raysynapse::gpu
