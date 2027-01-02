#pragma once

#include <raysynapse/device/flow.hpp>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <glm/glm.hpp>

namespace coal::fire {

// Shared uniform block. Specify the lower corner and cubic cell size in metres.
struct alignas(16) Params {
    glm::vec4 grid{64, 128, 64, .0125f};
    glm::vec4 origin{-.4f, .20f, -.4f, 1.f / 60.f};
    glm::vec4 control{0, 1, 0, 42};
    std::array<glm::vec4, 6> logs{};
    glm::vec4 options{1, 1, 1, 1};
};
static_assert(sizeof(Params) == 160);

// Radiance and centroids occupy the first six float4 records. The remainder
// holds the optical depth toward the sky and fuel at half linear resolution.
struct LightLayout {
    unsigned records;
    unsigned groups;
};

constexpr LightLayout lightLayout(unsigned x, unsigned y, unsigned z) {
    for (auto extent : {x, y, z})
        if (extent < 3 || extent > 2048)
            throw std::invalid_argument("Lighting extent outside [3,2048]");
    std::uint64_t voxels = std::uint64_t((x + 1) / 2) * ((y + 1) / 2) * ((z + 1) / 2);
    auto groups = 6 + (voxels + 127) / 128;
    if (groups > 65535)
        throw std::invalid_argument("Lighting dispatch exceeds 65535 groups");
    return {unsigned(6 + voxels), unsigned(groups)};
}

} // namespace coal::fire
