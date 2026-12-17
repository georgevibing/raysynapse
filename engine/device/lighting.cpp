#include "device.hpp"
#include <cmath>

namespace engine::gpu {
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
}

Uniforms makeUniforms(const render::FramePacket<>& packet, const Lighting& lighting, unsigned width,
                      unsigned height, size_t drawCount) {
    const auto& view = packet.view;
    if (!width || !height || view.screen.x != float(width) || view.screen.y != float(height))
        throw std::invalid_argument("Prepare the frame at the current device size");
    if (packet.gpuDriven || view.sampling != render::Sampling::single ||
        std::ranges::any_of(packet.wireframe, [](bool wire) { return wire; }))
        throw std::invalid_argument("Forward device requires direct, filled, single-sample frames");
    const auto invalid = [drawCount](unsigned id) { return id >= drawCount; };
    if (packet.instances.size() != drawCount || std::ranges::any_of(packet.opaque, invalid) ||
        std::ranges::any_of(packet.transparent, invalid))
        throw std::invalid_argument("Frame does not match the uploaded geometry");
    validateLighting(lighting);
    const float length = glm::length(lighting.direction);
    return {view.viewProjection,
            view.eyeTime,
            glm::vec4(lighting.ambient, lighting.exposure),
            glm::vec4(lighting.direction / length, 0),
            glm::vec4(lighting.radiance, 0),
            glm::vec4(lighting.pointPosition, 1),
            glm::vec4(lighting.pointIntensity, 0),
            {}};
}
} // namespace engine::gpu
