#include "device.hpp"
#include <cmath>

namespace raysynapse::gpu {
namespace {
bool finite(glm::vec3 value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}
bool validLight(glm::vec3 value) {
    return finite(value) && glm::all(glm::greaterThanEqual(value, glm::vec3(0)));
}
} // namespace

void validateLighting(const Lighting& lighting) {
    const float length = glm::length(lighting.direction);
    if (!finite(lighting.direction) || !std::isfinite(length) || length < 1e-6f ||
        !finite(lighting.pointPosition) || !validLight(lighting.ambient) || !validLight(lighting.radiance) ||
        !validLight(lighting.pointIntensity) || !std::isfinite(lighting.exposure) || lighting.exposure < 0 ||
        !glm::all(glm::greaterThanEqual(lighting.clear, glm::vec4(0))) ||
        !glm::all(glm::lessThanEqual(lighting.clear, glm::vec4(1))))
        throw std::invalid_argument("Invalid light, exposure or clear colour");
    render::lights::checkLayers(lighting.layers);
    const float inner = lighting.spotInnerCos, outer = lighting.spotOuterCos;
    // Check both cosines even while the cone is disabled. The comparisons also reject NaN.
    const auto cosine = [](float c) { return c >= -1 && c <= 1; };
    if (!finite(lighting.spotDirection) || !cosine(inner) || !cosine(outer))
        throw std::invalid_argument("Spot cosines must lie in [-1, 1] with a finite direction");
    if (outer > -1 && (!(outer < inner) || !std::isfinite(1 / (inner - outer)) ||
                       !(std::abs(glm::length(lighting.spotDirection) - 1) <= 1e-3f)))
        throw std::invalid_argument("An active spot needs a unit direction and spotOuterCos < spotInnerCos");
    if (!validLight(lighting.fogColor) || !std::isfinite(lighting.fogDensity) || lighting.fogDensity < 0)
        throw std::invalid_argument("Fog needs a finite non-negative colour and density");
}

Uniforms makeUniforms(const render::FramePacket<>& packet, const Lighting& lighting, unsigned width,
                      unsigned height, size_t drawCount, bool gpuDriven) {
    const auto& view = packet.view;
    if (!width || !height || view.screen.x != float(width) || view.screen.y != float(height))
        throw std::invalid_argument("Prepare the frame at the current device size");
    if (packet.gpuDriven && !gpuDriven)
        throw std::invalid_argument("Only Device::render with Config::gpuCulling accepts gpuDriven frames");
    if (view.sampling != render::Sampling::single ||
        std::ranges::any_of(packet.wireframe, [](bool wire) { return wire; }))
        throw std::invalid_argument("Forward device requires direct, filled, single-sample frames");
    const auto invalid = [drawCount](unsigned id) { return id >= drawCount; };
    if (packet.instances.size() != drawCount || std::ranges::any_of(packet.opaque, invalid) ||
        std::ranges::any_of(packet.transparent, invalid))
        throw std::invalid_argument("Frame does not match the uploaded geometry");
    validateLighting(lighting);
    const float length = glm::length(lighting.direction);
    Uniforms result{view.viewProjection,
                    view.eyeTime,
                    glm::vec4(lighting.ambient, lighting.exposure),
                    glm::vec4(lighting.direction / length, 0),
                    glm::vec4(lighting.radiance, detail::layerWord(lighting)),
                    glm::vec4(lighting.pointPosition, 1),
                    glm::vec4(lighting.pointIntensity, 0),
                    {}};
    // Disabled features stay zero. forward.slang reads reserved[0..2] only behind w > 0.
    // [0] unit spot axis and enable, [1] inner and outer cosine and 1/(inner-outer), [2] fog colour and
    // density.
    if (lighting.spotOuterCos > -1) {
        const float inner = lighting.spotInnerCos, outer = lighting.spotOuterCos;
        result.reserved[0] = glm::vec4(glm::normalize(lighting.spotDirection), 1);
        result.reserved[1] = {inner, outer, 1 / (inner - outer), 0};
    }
    if (lighting.fogDensity > 0)
        result.reserved[2] = glm::vec4(lighting.fogColor, lighting.fogDensity);
    return result;
}
} // namespace raysynapse::gpu
