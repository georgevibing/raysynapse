#pragma once

#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <glm/glm.hpp>

namespace raysynapse::device::flow {

// Passive transport for caller-defined vector and scalar fields. Use two
// complete sets of storage buffers. No image, emitter or obstacle is implied.
struct alignas(16) Params {
    glm::vec4 grid;     // Dimensions and isotropic cell spacing
    glm::vec4 origin;   // Lower corner and seconds per tick
    glm::vec4 boundary; // XYZ inflow, optional speed limit (zero disables)
    glm::vec4 options;  // Pressure retention, quadratic sampling, reserved
};
static_assert(sizeof(Params) == 64);

struct Layout {
    std::uint32_t cells;
    glm::uvec3 groups;
    std::uint64_t bytes;
};

inline Layout layout(const Params& p) {
    for (auto v : {p.grid, p.origin, p.boundary, p.options})
        for (int i = 0; i < 4; ++i)
            if (!std::isfinite(v[i]))
                throw std::invalid_argument("Non-finite flow parameter");
    for (int i = 0; i < 3; ++i)
        if (p.grid[i] < 3 || p.grid[i] > 2048 || p.grid[i] != std::floor(p.grid[i]))
            throw std::invalid_argument("Flow dimensions must be integers in [3,2048]");
    if (p.grid.w <= 0 || p.origin.w <= 0 || p.boundary.w < 0 ||
        p.options.x < 0 || p.options.x > 1 || (p.options.y != 0 && p.options.y != 1))
        throw std::invalid_argument("Check flow spacing, time step, speed limit and sampling options");
    const glm::uvec3 n(p.grid);
    const auto cells = std::uint64_t(n.x) * n.y * n.z;
    // Keep the byte offset of the last float4 within 32-bit addressing.
    if (cells > (1ull << 28))
        throw std::invalid_argument("Flow buffer exceeds 32-bit byte addressing");
    constexpr glm::uvec3 threads{8, 4, 4};
    return {std::uint32_t(cells), (n + threads - 1u) / threads, cells * (16 + 16 + 8) * 2};
}

enum class Kernel : std::uint32_t { advect, divergence, pressure, project };

// Indices refer to read slots. The destination is always the opposite slot.
// Compute each stage once regardless of how many views consume the volume.
struct Dispatch {
    Kernel pass;
    unsigned field;
    unsigned pressure;
};

template <class Submit> void step(unsigned sweeps, Submit submit) {
    if (sweeps < 2 || sweeps > 64 || sweeps % 2 != 0)
        throw std::invalid_argument("Use an even pressure sweep count in [2,64]");
    submit(Dispatch{Kernel::advect, 0, 1});
    submit(Dispatch{Kernel::divergence, 1, 1});
    for (unsigned i = 0; i < sweeps; ++i)
        submit(Dispatch{Kernel::pressure, 1, i % 2});
    submit(Dispatch{Kernel::project, 1, 0});
}

} // namespace raysynapse::device::flow
