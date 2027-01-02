#pragma once
#include "environment.hpp"
#include <cstddef>
#include <functional>
#include <limits>
#include <string>
#include <type_traits>

namespace raysynapse::materials {
// One local box of baked light in world-space metres. Uniform ABI shared with
// device/shaders/environment.slang. All zero means disabled.
// lower.xyz   Minimum corner of the reflecting box.
// lower.w     Distance outside the box over which the volume fades out.
// upper.xyz   Maximum corner.
// upper.w     Inset of the eight irradiance positions from the box faces.
// center.xyz  Capture position of the environment atlas, inside the box.
// center.w    Strength from 0 to 1. Zero selects the distant atlas alone.
// irradiance  Corner k uses the upper side of X, Y, Z for bits 0, 1, 2.
//             RGB holds the spherical mean of incoming radiance, which equals
//             irradiance / pi averaged over all normals. W holds the packed
//             direction of the light. See packDirection.
struct Probes {
    glm::vec4 lower{0}, upper{0}, center{0};
    std::array<glm::vec4, 8> irradiance{};

    // Throws std::invalid_argument naming the first invalid group.
    void validate() const;
    bool operator==(const Probes&) const = default;
};
static_assert(sizeof(Probes) == 176 && offsetof(Probes, upper) == 16 && offsetof(Probes, center) == 32 &&
              offsetof(Probes, irradiance) == 48 && std::is_trivially_copyable_v<Probes>);

// Caller-owned placement for a bake.
struct ProbeVolume {
    glm::vec3 lower{0}, upper{0}, center{0};
    float fade = .25f;
    float inset = .25f;
    float strength = 1;
};

namespace local {
inline void check(bool valid, const char* what) {
    if (!valid)
        throw std::invalid_argument(std::string("Invalid local probe ") + what);
}
inline bool bounded(glm::vec3 v, float lo, float hi) {
    // Written so that a NaN fails.
    return v.x >= lo && v.x <= hi && v.y >= lo && v.y <= hi && v.z >= lo && v.z <= hi;
}
inline glm::vec3 checkRadiance(glm::vec3 rgb) {
    check(bounded(rgb, 0, 65504), "radiance. Return finite linear RGB from 0 to 65504");
    return rgb;
}
inline constexpr double GOLDEN = 2.39996322972865332;
} // namespace local

// Three signed bytes in the integer part of a float. Zero means no direction.
// Every integer below 2^24 is exact, so the uniform needs no bit cast.
inline float packDirection(glm::vec3 d) {
    local::check(local::bounded(d, -1, 1), "direction");
    uint32_t bits = 0;
    for (int i = 0; i < 3; ++i) {
        const int value = int(std::lround(d[i] * 127.f));
        bits |= (uint32_t(value) & 255u) << (8 * i);
    }
    return float(bits);
}
// Precondition: packed passed Probes::validate or came from packDirection.
inline glm::vec3 unpackDirection(float packed) {
    const auto bits = uint32_t(packed);
    glm::vec3 d;
    for (int i = 0; i < 3; ++i) {
        const int byte = int((bits >> (8 * i)) & 255u);
        d[i] = float(byte >= 128 ? byte - 256 : byte) / 127.f;
    }
    return d;
}

inline void Probes::validate() const {
    using local::check;
    if (*this == Probes{})
        return;
    constexpr float limit = 100000;
    const glm::vec3 lo(lower), hi(upper), eye(center), size = hi - lo;
    check(local::bounded(lo, -limit, limit) && local::bounded(hi, -limit, limit), "bounds");
    check(local::bounded(size, .1f, 2 * limit), "extent. Each axis needs at least 0.1 m");
    // A capture on a face has no direction to a receiver touching it.
    const glm::vec3 margin = .01f * size;
    check(glm::all(glm::greaterThanEqual(eye, lo + margin)) && glm::all(glm::lessThanEqual(eye, hi - margin)),
          "center. Keep it inside the box");
    check(lower.w >= .001f && lower.w <= limit, "fade distance");
    check(upper.w >= 0 && upper.w <= .49f * std::min({size.x, size.y, size.z}), "inset");
    check(center.w >= 0 && center.w <= 1, "strength");
    for (const auto& corner : irradiance) {
        check(local::bounded(glm::vec3(corner), 0, 65504), "irradiance");
        check(corner.w >= 0 && corner.w < 16777216.f && std::floor(corner.w) == corner.w, "packed direction");
        const auto direction = unpackDirection(corner.w);
        check(local::bounded(direction, -1, 1) && glm::length(direction) <= 1.02f, "packed direction");
    }
}

// CPU counterparts of the shader. Use them in tools and to check a bake.
// Pass a validated volume, finite positions and unit directions.
inline float probeWeight(const Probes& p, glm::vec3 position) {
    if (!(p.center.w > 0))
        return 0;
    const auto nearest = glm::clamp(position, glm::vec3(p.lower), glm::vec3(p.upper));
    return p.center.w * (1 - glm::smoothstep(0.f, p.lower.w, glm::length(position - nearest)));
}

// Irradiance / pi. Positions beyond the eight samples use the nearest value.
inline glm::vec3 probeIrradiance(const Probes& p, glm::vec3 position, glm::vec3 normal) {
    const glm::vec3 lo = glm::vec3(p.lower) + p.upper.w, hi = glm::vec3(p.upper) - p.upper.w;
    const glm::vec3 t = glm::clamp((position - lo) / glm::max(hi - lo, glm::vec3(1e-6f)), 0.f, 1.f);
    glm::vec3 sum(0);
    for (unsigned k = 0; k < 8; ++k) {
        const float weight =
            (k & 1 ? t.x : 1 - t.x) * (k & 2 ? t.y : 1 - t.y) * (k & 4 ? t.z : 1 - t.z);
        const auto& corner = p.irradiance[k];
        sum += glm::vec3(corner) *
               (weight * std::max(0.f, 1 + glm::dot(unpackDirection(corner.w), normal)));
    }
    return sum;
}

struct LocalReflection {
    glm::vec3 direction;
    float roughness;
};
// Follow the ray to the box, then look at that point from the capture position.
inline LocalReflection localReflection(const Probes& p, glm::vec3 position, glm::vec3 direction,
                                       float roughness) {
    const float weight = probeWeight(p, position);
    if (weight <= 0)
        return {direction, roughness};
    const glm::vec3 lo(p.lower), hi(p.upper), from = glm::clamp(position, lo, hi);
    float travel = std::numeric_limits<float>::max();
    for (int i = 0; i < 3; ++i) {
        const float speed = std::max(std::abs(direction[i]), 1e-6f);
        travel = std::min(travel, ((direction[i] < 0 ? from[i] - lo[i] : hi[i] - from[i])) / speed);
    }
    const glm::vec3 seen = from + direction * travel - glm::vec3(p.center);
    const float distance = glm::length(seen);
    // A lobe covers less of a nearby wall than the one prefiltered at the
    // capture position. Broad lobes gradually keep their original width.
    const float contact =
        glm::mix(roughness * std::clamp(travel / distance, 0.f, 1.f), roughness, roughness);
    const glm::vec3 mixed = glm::mix(direction, seen / distance, weight);
    const float length = glm::length(mixed);
    return {length > 1e-6f ? mixed / length : direction, glm::mix(roughness, contact, weight)};
}

// Integrate incoming radiance over the sphere at eight positions. The callback
// is radiance(position, direction) and returns linear RGB arriving from that
// direction. It runs 8 * samples times, in a fixed order, on the calling
// thread. Its exceptions pass through. No result is published on failure.
template <class Radiance>
[[nodiscard]] Probes bakeProbes(const ProbeVolume& volume, Radiance&& radiance, uint32_t samples = 1024) {
    local::check(samples >= 64 && samples <= 65536, "sample count. Use 64 to 65536");
    Probes out;
    out.lower = {volume.lower, volume.fade};
    out.upper = {volume.upper, volume.inset};
    out.center = {volume.center, volume.strength};
    local::check(out != Probes{}, "extent. Supply a nonempty box");
    out.validate();
    const glm::vec3 lo = volume.lower + volume.inset, hi = volume.upper - volume.inset;
    for (unsigned k = 0; k < 8; ++k) {
        const glm::vec3 position(k & 1 ? hi.x : lo.x, k & 2 ? hi.y : lo.y, k & 4 ? hi.z : lo.z);
        glm::dvec3 mean(0), moment(0);
        for (uint32_t i = 0; i < samples; ++i) {
            const double y = 1 - 2 * (double(i) + .5) / double(samples), phi = local::GOLDEN * double(i);
            const double r = std::sqrt(std::max(0., 1 - y * y));
            const glm::dvec3 direction(r * std::cos(phi), y, r * std::sin(phi));
            const glm::dvec3 rgb(
                local::checkRadiance(std::invoke(radiance, position, glm::vec3(direction))));
            mean += rgb;
            moment += direction * glm::dot(rgb, glm::dvec3(.2126, .7152, .0722));
        }
        const double luminance = glm::dot(mean, glm::dvec3(.2126, .7152, .0722));
        // Cosine convolution of the linear band gives E / pi = mean + 2 moment . n.
        // Share one luminance direction between the channels. Its length is at
        // most one, so the reconstruction never turns negative.
        glm::dvec3 axis = luminance > 0 ? 2. * moment / luminance : glm::dvec3(0);
        axis /= std::max(1., glm::length(axis));
        out.irradiance[k] = glm::vec4(glm::vec3(mean / double(samples)),
                                      packDirection(glm::clamp(glm::vec3(axis), -1.f, 1.f)));
    }
    out.validate();
    return out;
}

// Bake the atlas from the same callback and the same capture position. Store
// it with encodeEnvironment, or keep the sizes small to bake during startup.
template <class Radiance>
[[nodiscard]] Environment captureEnvironment(glm::vec3 center, Radiance&& radiance, uint32_t width = 128,
                                             uint32_t height = 64, uint32_t tileSize = 32,
                                             uint32_t samples = 64) {
    local::check(width && height && width <= 4096 && height <= 2048, "capture size");
    local::check(local::bounded(center, -100000, 100000), "center");
    std::vector<glm::vec3> panorama;
    panorama.reserve(size_t(width) * height);
    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x) {
            const double phi = 2 * std::numbers::pi * ((double(x) + .5) / double(width) - .5);
            const double theta = std::numbers::pi * (double(y) + .5) / double(height);
            const glm::vec3 direction(glm::dvec3(std::cos(phi) * std::sin(theta), std::cos(theta),
                                                 std::sin(phi) * std::sin(theta)));
            panorama.push_back(local::checkRadiance(std::invoke(radiance, center, direction)));
        }
    return bakeEnvironment(width, height, panorama, tileSize, samples);
}
} // namespace raysynapse::materials
