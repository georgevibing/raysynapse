#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace engine::device::particles {

inline constexpr unsigned MAX_COUNT = 65'536;
inline constexpr unsigned BLOCK = 128;
enum Flag : unsigned { flow = 1, floorContact = 4, wind = 8 };

using Vec4 = std::array<float, 4>;

struct alignas(16) Particle {
    Vec4 positionAge, velocityLife, priorSize, style;
};

// Defaults describe an idle pool. All positions are in metres, all times in seconds.
// The first 16 vectors are reusable by custom policies. Preserve origin.w and control
// for the simulation clock, emission and seed.
struct alignas(16) Frame {
    Vec4 grid{}, origin{0, 0, 0, 1.f / 60.f}, control{1.f / 60.f, 0, 0, 0};
    std::array<Vec4, 6> source{};
    Vec4 options{}; // X/Z acceleration, Y wind, floor restitution
    std::array<Vec4, 6> reserved{};
    Vec4 view{0, 0, 1, 0}, setup{}, physics{0, 0, 0, 1}, stage{};
};
static_assert(sizeof(Particle) == 64 && sizeof(Frame) == 320 && offsetof(Frame, view) == 256);

struct PointSource {
    Vec4 centreRadius{0, 0, 0, 1};
    Vec4 spreadLifetime{0, 0, 0, 1};
    Vec4 launchDrag{};
    Vec4 velocityVariation{}; // Independent half-width per axis, w reserved.
    Vec4 style{};             // Passed through unchanged for the draw shader.
};

inline void setSource(Frame& frame, PointSource point) {
    for (const Vec4& v : {point.centreRadius, point.spreadLifetime, point.launchDrag,
                          point.velocityVariation, point.style})
        for (float x : v)
            if (!std::isfinite(x))
                throw std::invalid_argument("Particle source must be finite");
    if (point.centreRadius[3] <= 0 || point.spreadLifetime[3] <= 0 || point.launchDrag[3] < 0)
        throw std::invalid_argument("Invalid radius, lifetime or drag");
    for (unsigned i = 0; i < 3; ++i)
        if (point.spreadLifetime[i] < 0 || point.velocityVariation[i] < 0)
            throw std::invalid_argument("Particle spread and velocity variation must be nonnegative");
    frame.source = {point.centreRadius, point.spreadLifetime, point.launchDrag, point.velocityVariation, point.style};
}

struct Motion {
    std::array<float, 3> acceleration{};
    std::array<float, 3> windVelocity{};
    float floorHeight = 0;
    float restitution = 0;
    float flowGain = 1;
};

inline void setMotion(Frame& frame, Motion motion) {
    auto [x, y, z] = motion.acceleration;
    auto [u, v, w] = motion.windVelocity;
    for (float value : {x, y, z, u, v, w, motion.floorHeight, motion.restitution, motion.flowGain})
        if (!std::isfinite(value))
            throw std::invalid_argument("Particle motion must be finite");
    if (motion.restitution < 0 || motion.restitution > 1 || motion.flowGain < 0 || motion.flowGain > 1)
        throw std::invalid_argument("Particle restitution and flow gain must be in [0,1]");
    frame.control[2] = u;
    frame.physics = {y, motion.floorHeight, w, motion.flowGain};
    frame.options = {x, z, v, motion.restitution};
}

struct Layout {
    unsigned groups;
    std::size_t particleBytes, keyBytes, argumentBytes;
};

inline Layout layout(unsigned count, bool sorted) {
    if (count > MAX_COUNT)
        throw std::invalid_argument("Particle capacity exceeds 65536");
    unsigned groups = (count + BLOCK - 1) / BLOCK;
    unsigned pairs = sorted ? 2 * count + 16 * groups : count;
    return {groups, count * sizeof(Particle), pairs * 2 * sizeof(std::uint32_t), sorted ? 16u : 0u};
}

inline void configure(Frame& frame, unsigned count, unsigned active, unsigned flags = 0) {
    if (count > MAX_COUNT || active > count || (flags & ~(flow | floorContact | wind)) != 0)
        throw std::invalid_argument("Check particle capacity, active slots and flags");
    frame.setup = {float(count), float(active), 0, float(flags)};
}

enum class Kernel { step, keys, histogram, prefix, scatter, indirect };
struct Dispatch {
    Kernel pass;
    unsigned groups, digit;
};

// Supply a separate constant snapshot per digit. A second camera can
// recompute the keys and sort without advancing any slot.
template<class Submit>
void schedule(unsigned count, bool advance, bool sorted, Submit submit) {
    auto plan = layout(count, sorted);
    if (count && (advance || sorted))
        submit(Dispatch{advance ? Kernel::step : Kernel::keys, plan.groups, 0});
    if (!sorted)
        return;
    if (count) {
        for (unsigned digit = 0; digit < 8; ++digit) {
            submit(Dispatch{Kernel::histogram, plan.groups, digit});
            submit(Dispatch{Kernel::prefix, 1, digit});
            submit(Dispatch{Kernel::scatter, plan.groups, digit});
        }
    }
    submit(Dispatch{Kernel::indirect, 1, 0});
}

} // namespace engine::device::particles
