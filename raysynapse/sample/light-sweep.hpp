#pragma once
#include <raysynapse/render/lights.hpp>
#include <raysynapse/render/photometry.hpp>

// Deterministic diagnostic, independent of the scene and graphics API.
// One 360-tick period, 60 Hz. The origin faces +Z. One unit is one metre.
namespace raysynapse::sample::sweep {
using render::lights::Light;
enum class Pattern { spread, overlap, crossing };

// Periodic C1 wave with a reproducible phase on both native and Wasm.
inline float wave(unsigned tick) {
    const auto phase = tick % 360;
    const float t = float(phase % 90) * (1.f / 90.f);
    const float x = ((phase / 90) & 1) ? 1.f - t : t;
    return (phase < 180 ? x : -x) * (1.5f - .5f * x * x);
}

inline render::Perspective camera(unsigned tick = 0, float aspect = 16.f / 9) {
    tick %= 360;
    const glm::vec3 eye{.42f * wave(tick), .16f * wave(tick * 2), 3.f - .25f * wave(tick * 3)};
    return {eye, glm::normalize(-eye), glm::radians(40.f), aspect, .01f, 50.f};
}

// Equal initial flux per source. Diagram coordinates are spread over
// a 3.6 m x 2 m receiver. The overlap case shares one light centre.
// Crossing lights pass behind the eye and sweep beyond the viewport.
inline std::vector<Light> generate(unsigned count, Pattern pattern, unsigned tick = 0,
                                   float lumens = 1200.f) {
    using namespace render::photometry;
    if (count > render::lights::MAX_LIGHTS || !(lumens >= 0 && std::isfinite(lumens)) ||
        (pattern != Pattern::spread && pattern != Pattern::overlap && pattern != Pattern::crossing))
        throw std::invalid_argument("Invalid light sweep");
    tick %= 360;
    std::vector<Light> lights;
    lights.reserve(count);
    if (!count)
        return lights;
    const auto columns = std::min(count, unsigned(std::ceil(std::sqrt(count * 1.8f))));
    const auto rows = (count + columns - 1) / columns;
    const float point = pointCandela(lumens / count);
    const float inner = .35f, outer = .97f;
    const float spot = spotCandela(lumens / count, inner, outer);
    for (unsigned i = 0; i < count; ++i) {
        const auto col = i % columns, row = i / columns;
        const auto phase = tick + i * 137;
        const float u = (float(col) + .5f) / columns;
        const float v = (float(row) + .5f) / rows;
        glm::vec3 p{3.6f * (u - .5f) + .09f * wave(phase), 2.f * (v - .5f) + .08f * wave(phase * 2),
                    .45f + .09f * wave(phase * 3)};
        float range = count == 1 ? 2.7f : count <= 16 ? 1.25f : .74f;
        if (pattern == Pattern::overlap) {
            p = {.46f * wave(tick), .22f * wave(tick * 2), .46f};
            range = .72f;
        } else if (pattern == Pattern::crossing && i % 8 < 2) {
            p = {2.6f * wave(phase), .5f * wave(phase * 3), 2.f + 1.6f * wave(phase * 2)};
            range = 5.5f;
        }
        const auto hue = i % 3 == 0   ? glm::vec3(1, .52f, .22f)
                         : i % 3 == 1 ? glm::vec3(.34f, .65f, 1)
                                      : glm::vec3(1);
        const auto axis = pattern == Pattern::crossing && i % 8 < 2
                              ? -p
                              : glm::vec3(.25f * wave(phase), .20f * wave(phase * 2), -1.f);
        lights.push_back({p, range, tint((i & 1) ? spot : point, hue), .02f, axis, (i & 1) ? outer : 0.f,
                          (i & 1) ? inner : 0.f});
    }
    return lights;
}

// Independent double-precision reference, before material, exposure,
// shadows and display conversion. The receiver normal must be nonzero.
inline glm::dvec3 lux(std::span<const Light> lights, glm::dvec3 position, glm::dvec3 normal) {
    const double n = glm::length(normal);
    if (!(n > 0 && std::isfinite(n)))
        throw std::invalid_argument("Invalid lux receiver normal");
    normal /= n;
    glm::dvec3 result{};
    for (const auto& source : lights) {
        const auto delta = glm::dvec3(source.position) - position;
        const double r = glm::length(delta);
        if (r == 0 || (source.range > 0 && r >= source.range))
            continue;
        const auto unit = delta / r;
        double scale = std::max(0., glm::dot(unit, normal));
        if (source.range > 0)
            scale *= std::pow(1. - std::pow(r / source.range, 4.), 2.);
        if (source.outer > 0) {
            const double cosAngle = glm::dot(-unit, glm::normalize(glm::dvec3(source.direction)));
            const double edge = std::cos(double(source.outer));
            const double width = std::cos(double(source.inner)) - edge;
            scale *= std::pow(std::clamp((cosAngle - edge) / width, 0., 1.), 2.);
        }
        result += glm::dvec3(source.intensity) * (scale / std::pow(std::max(r, double(source.radius)), 2.));
    }
    return result;
}
} // namespace raysynapse::sample::sweep
