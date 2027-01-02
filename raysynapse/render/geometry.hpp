#pragma once

#include "scene.hpp"

namespace raysynapse::render {
// Local triangle data. A mesh can share this geometry with many placements.
struct Geometry {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
};
} // namespace raysynapse::render
