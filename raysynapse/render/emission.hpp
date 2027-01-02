#pragma once

#include <glm/glm.hpp>
#include <cmath>
#include <stdexcept>

namespace raysynapse::render::volume {

// Homogeneous medium. Both coefficients are per metre. The source includes
// emission and incident light scattered towards the viewer.
struct Segment {
    glm::dvec3 radiance{};
    double transmission = 1.;
};

inline Segment integrate(glm::dvec3 source, double extinction, double distance) {
    if (!std::isfinite(extinction) || !std::isfinite(distance) || extinction < 0 || distance < 0)
        throw std::invalid_argument("Extinction and distance must be finite and nonnegative");
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(source[i]) || source[i] < 0)
            throw std::invalid_argument("Radiance density must be finite and nonnegative");
    const double depth = extinction * distance;
    return {source * (depth == 0 ? distance : -std::expm1(-depth) / extinction), std::exp(-depth)};
}

inline Segment frontToBack(Segment nearPart, Segment farPart) {
    return {nearPart.radiance + nearPart.transmission * farPart.radiance,
            nearPart.transmission * farPart.transmission};
}

} // namespace raysynapse::render::volume
