#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace engine::device::particles {

inline constexpr unsigned MAX_COUNT = 65'536;
inline constexpr unsigned BLOCK = 128;
enum Flag : unsigned { flow = 1, wood = 2, floorContact = 4, wind = 8 };

using Vec4 = std::array<float, 4>;

struct alignas(16) Particle {
    Vec4 positionAge, velocityLife, priorSize, style;
};

// The first ten vectors can be replaced by a compatible gas solver block
// in wood mode. The middle six vectors are available to the host camera.
struct alignas(16) Frame {
    Vec4 grid{}, origin{0, 0, 0, 1.f / 60.f}, control{1.f / 60.f, 1, 0, 42};
    std::array<Vec4, 6> source{};
    Vec4 options{};
    std::array<Vec4, 6> reserved{};
    Vec4 view{0, 0, 1, 0}, setup{}, physics{-9.81f, 0, 0, 1}, stage{};
};
static_assert(sizeof(Particle) == 64 && sizeof(Frame) == 320 && offsetof(Frame, view) == 256);

struct PointSource {
    Vec4 centreRadius{0, 0, 0, .002f};
    Vec4 spreadLifetime{0, 0, 0, 1};
    Vec4 launchDrag{0, 2, 0, .2f};
    Vec4 variationHeat{.1f, .2f, .1f, 1};
};

inline void setSource(Frame& frame, PointSource point) {
    for (const Vec4& v : {point.centreRadius, point.spreadLifetime, point.launchDrag, point.variationHeat})
        for (float x : v)
            if (!std::isfinite(x))
                throw std::invalid_argument("Particle source must be finite");
    if (point.centreRadius[3] <= 0 || point.spreadLifetime[3] <= 0 || point.launchDrag[3] < 0 ||
        point.variationHeat[3] < 0 || point.variationHeat[3] > 1)
        throw std::invalid_argument("Invalid radius, lifetime, drag or heat");
    frame.source = {point.centreRadius, point.spreadLifetime, point.launchDrag, point.variationHeat};
    frame.setup[3] = float(unsigned(frame.setup[3]) & ~wood);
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

inline void configure(Frame& frame, unsigned count, unsigned active, unsigned flakes, unsigned flags) {
    if (count > MAX_COUNT || active > count || flakes > active || flags > 15)
        throw std::invalid_argument("Check particle capacity, active slots, flake slots and flags");
    frame.setup = {float(count), float(active), float(flakes), float(flags)};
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
