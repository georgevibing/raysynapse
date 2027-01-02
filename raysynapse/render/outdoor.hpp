#pragma once
#include <glm/glm.hpp>
#include <cmath>
#include <stdexcept>

namespace raysynapse::render {
// Atmospheric transmission at ground level. RGB vertical optical depth is a
// host parameter. Kasten-Young relative air mass uses apparent elevation.
inline glm::vec3 solarTransmittance(float elevationSine, glm::vec3 opticalDepth = {.09f, .15f, .30f}) {
    if (!(elevationSine >= -1.f && elevationSine <= 1.f) ||
        !(glm::all(glm::greaterThanEqual(opticalDepth, glm::vec3(0))) &&
          std::isfinite(glm::dot(opticalDepth, opticalDepth))))
        throw std::invalid_argument("Invalid elevation or optical depth");
    if (elevationSine < 0.f)
        return {};
    const float degrees = glm::degrees(std::asin(elevationSine));
    const auto airMass = 1.f / (elevationSine + .50572f * std::pow(degrees + 6.07995f, -1.6364f));
    return glm::exp(-opticalDepth * airMass);
}

struct DirectionalCascade {
    glm::mat4 matrix; // [−1,1] xy, [0,1] depth, one for the far plane
    float texel;
};

// Translation in the light plane is integral in texels. Keep view orientation
// out of the basis. A stable roll axis can be supplied for a moving emitter.
inline DirectionalCascade directionalCascade(glm::vec3 centre, glm::vec3 toLight, float radius,
                                             unsigned resolution, float depthRadius,
                                             glm::vec3 roll = {0, 0, 1}) {
    if (!resolution || !(radius > 0 && depthRadius > 0) || !std::isfinite(radius + depthRadius) ||
        !std::isfinite(glm::length(centre)) || !std::isfinite(glm::length(toLight)) ||
        glm::length(toLight) < 1.e-6f || !std::isfinite(glm::length(roll)))
        throw std::invalid_argument("Invalid directional cascade");
    const auto light = glm::normalize(toLight);
    auto side = glm::cross(roll, light);
    if (glm::length(side) < 1.e-5f) {
        side = glm::cross(std::abs(light.y) < .8f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0), light);
    }
    const auto right = glm::normalize(side);
    const auto up = glm::cross(light, right);
    const float step = 2.f * radius / float(resolution);
    auto axis = [&](glm::vec3 v) {
        const auto middle = std::round(glm::dot(v, centre) / step) * step;
        return glm::vec4(v, -middle) / radius;
    };
    const auto depth = glm::vec4(-light, glm::dot(light, centre) + depthRadius) / (2.f * depthRadius);
    return {glm::transpose(glm::mat4(axis(right), axis(up), depth, glm::vec4(0, 0, 0, 1))), step};
}
} // namespace raysynapse::render
