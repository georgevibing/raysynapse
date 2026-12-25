// SPDX-License-Identifier: MIT
#pragma once
// Ray-traced shadows of the sun and of lamps, the part without a device: the settings, the constants of the
// passes and which triangles rays see. d3d12/ray-shadows.hpp records them and shaders/ray-shadows.slang draws.
// See docs/ray-traced-shadows.md.
#include "ambient-occlusion.hpp"
#include "contact-shadows.hpp"
#include "diffuse-mesh.hpp"
#include <array>
#include <cstdint>
#include <stdexcept>
#include <string_view>

namespace engine::gpu {
// Rays find what stands between a pixel and its light, so a shadow is as fine as the mesh that throws it. They
// replace the shadow maps where a card can trace. Photometric raster only.
struct RayShadows {
    bool enabled = false;
    unsigned lamps = 4; // How many lamps with a shadow map are traced: those that light the view most. [0, 4].
    unsigned rays = 8;  // More rays for a pixel at the edge of a shadow, after the first one. [1, 256]. Above 32 no filter runs.
    bool operator==(const RayShadows&) const = default;
};
// What drew the shadows of a view that asked for rays.
struct RayShadowState {
    bool drawn = false;             // Rays did. The shadow maps and contact shadows did otherwise.
    unsigned lamps = 0;             // How many lamps were among them.
    std::uint64_t triangles = 0;    // Of the different meshes that rays can hit now.
    std::uint64_t bytes = 0;        // Memory of their trees.
    std::string_view reason;        // Why rays did not draw. Empty when they did, and when nobody asked.
};

namespace detail {
inline void validateRays(const RayShadows& r) {
    if (r.lamps > contactSlots)
        throw std::invalid_argument("RayShadows::lamps must be at most 4");
    if (r.rays < 1 || r.rays > 256)
        throw std::invalid_argument("RayShadows::rays must be in [1, 256]");
}

// Constants of shaders/ray-shadows.slang, one block per view and frame.
struct alignas(16) RayFrame {
    // The place of a pixel, from the eye: its three parts at the middle of the picture and one step across and
    // down in clip space, for an axial distance of one. A parallel view adds `forward` times the distance.
    glm::vec4 centre{0}, across{0}, down{0}; // w: scale and offset from depth value to inverse axial distance, value of an empty pixel.
    glm::vec4 forward{0};                    // w: 1 in a parallel view.
    glm::vec4 eye{0};                        // w: metres across a pixel at an axial distance of one, or everywhere in a parallel view.
    glm::uvec4 layout{0};                    // First word of the shade in the light words, width, height, lights.
    glm::vec4 settle{0};                     // How far triangles stray, rays at an edge, 1 for a filter, how many pixels deep light may run below a face.
    struct Light {
        glm::vec4 place{0}; // To the sun, or the lamp from the eye. w: 1 for a lamp.
        glm::vec4 shape{0}; // Radius over the distance for the sun, radius of a lamp, its range, its slot from 1.
        glm::vec4 cone{0, 0, 0, -1}; // The axis of a spot and the cosine where its light ends.
    };
    std::array<Light, 1 + contactSlots> lights{};
};
static_assert(sizeof(RayFrame) == 352);

inline RayFrame rayFrame(const glm::mat4& viewProjection, glm::vec3 eye, unsigned width, unsigned height, bool reverse, unsigned first) {
    const auto view = occlusionFrame(viewProjection, eye, {}, width, height, {}, false, false, 0, reverse);
    const glm::dmat4 back(view.unproject);
    const glm::dvec3 forward(view.forward);
    const bool parallel = view.forward.w > 0;
    // Any two depths give the same line through a pixel.
    const auto at = [&](double x, double y) {
        const glm::dvec4 h = back * glm::dvec4(x, y, .5, 1);
        const glm::dvec3 p = glm::dvec3(h) / h.w;
        const double axial = glm::dot(p, forward);
        return parallel ? p - forward * axial : p / axial;
    };
    const auto centre = at(0, 0), across = at(1, 0) - centre, down = at(0, 1) - centre;
    RayFrame f;
    f.centre = {glm::vec3(centre), view.depth.x};
    f.across = {glm::vec3(across), view.depth.y};
    f.down = {glm::vec3(down), view.depth.z};
    f.forward = view.forward;
    f.eye = {eye, float(2 * glm::length(down) / height)};
    f.layout = {first, width, height, 0};
    return f;
}
} // namespace detail
} // namespace engine::gpu
