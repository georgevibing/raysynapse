// SPDX-License-Identifier: MIT
#pragma once
// Ray-traced shadows of the sun and of lamps, the device-independent part: the settings, the constants of the
// passes and the selection of triangles for the acceleration structures. d3d12/ray-shadows.hpp records the
// passes and shaders/ray-shadows.slang implements them. See docs/ray-traced-shadows.md.
#include "ambient-occlusion.hpp"
#include "../render/shadow-pages.hpp"
#include "contact-shadows.hpp"
#include "diffuse-mesh.hpp"
#include <array>
#include <cstdint>
#include <stdexcept>
#include <string_view>

namespace raysynapse::gpu {
// Automatic chooses hardware queries if available. Required fails explicitly.
enum class Tracing { raster, automatic, required };
// Traces shadow rays from each pixel to its lights, so the resolution of a shadow is that of the mesh.
// Replaces the shadow maps on adapters with ray tracing. Photometric raster only.
struct RayShadows {
    bool enabled = false;
    unsigned lamps = 4; // Maximum number of shadow-casting lamps that are traced, those that light the view most. [0, 4].
    unsigned rays = 8;  // Additional rays for a pixel in a penumbra, after the first one. [1, 256]. Above 32 no filter runs.
    bool operator==(const RayShadows&) const = default;
};
// Result of Effects::rayShadows in a view.
struct RayShadowState {
    bool drawn = false;             // Rays drew the shadows. Otherwise the shadow maps and contact shadows did.
    unsigned lamps = 0;             // Number of lamps that were traced.
    std::uint64_t triangles = 0;    // Triangles of the distinct meshes in the acceleration structures.
    std::uint64_t bytes = 0;        // Memory of the acceleration structures.
    std::string_view reason;        // Why rays did not draw. Empty when they did, and when they were not requested.
};

namespace detail {
inline void validateRays(const RayShadows& r) {
    if (r.lamps > contactSlots)
        throw std::invalid_argument("RayShadows::lamps must be at most 4");
    if (r.rays < 1 || r.rays > 256)
        throw std::invalid_argument("RayShadows::rays must be in [1, 256]");
}

// Triangles of a mesh in the acceleration structures. `levels` has the selection of render::RayVersions, from the first
// animated draw on: 0 for every triangle, or a detail level from 1.
inline render::Draw rayDraw(const render::Scene& scene, const render::shadows::State& caster, std::span<const std::uint8_t> levels, std::size_t id) {
    auto draw = scene.draws[id];
    if (id < scene.deform.firstDraw || id - scene.deform.firstDraw >= levels.size())
        return draw;
    if (const auto level = levels[id - scene.deform.firstDraw]; level && level <= caster.levels.size())
        draw.firstIndex = caster.levels[level - 1].firstIndex + caster.levelShift, draw.indexCount = caster.levels[level - 1].indexCount;
    return draw;
}

// Constants of shaders/ray-shadows.slang, one block per view and frame.
struct alignas(16) RayFrame {
    // Reconstructs the position of a pixel relative to the eye: its value at the image centre and the change
    // per unit of clip space across and down, for an axial distance of one. An orthographic view adds
    // `forward` times the distance.
    glm::vec4 centre{0}, across{0}, down{0}; // w: scale and offset from depth value to inverse axial distance, value of an empty pixel.
    glm::vec4 forward{0};                    // w: 1 in an orthographic view.
    glm::vec4 eye{0};                        // w: pixel width in metres at an axial distance of one, or everywhere in an orthographic view.
    glm::uvec4 layout{0};                    // First word of the shade in the light words, width, height, lights.
    glm::vec4 settle{0};                     // Deviation of triangles in metres, rays in a penumbra, 1 for a filter, maximum depth in pixels of light below a face.
    struct Light {
        glm::vec4 place{0}; // To the sun, or the lamp from the eye. w: 1 for a lamp.
        glm::vec4 shape{0}; // Radius over the distance for the sun, radius of a lamp, its range, its slot from 1.
        glm::vec4 cone{0, 0, 0, -1}; // Axis of a spot and the cosine of its outer angle.
    };
    std::array<Light, 1 + contactSlots> lights{};
};
static_assert(sizeof(RayFrame) == 352);

// Maximum deviation in metres of the traced triangles from the drawn ones. Far from the origin the rounding of
// positions exceeds the millimetre of geometric error that a detail level may have.
inline float rayStray(glm::vec3 eye) { return std::max(.001f, glm::length(eye) * render::shadows::detail::ROUNDING); }

inline RayFrame rayFrame(const glm::mat4& viewProjection, glm::vec3 eye, unsigned width, unsigned height, bool reverse, unsigned first) {
    const auto view = occlusionFrame(viewProjection, eye, {}, width, height, {}, false, false, 0, reverse);
    const glm::dmat4 back(view.unproject);
    const glm::dvec3 forward(view.forward);
    const bool parallel = view.forward.w > 0;
    const auto point = [&](double x, double y, double depth) {
        const glm::dvec4 h = back * glm::dvec4(x, y, depth, 1);
        return glm::dvec3(h) / h.w;
    };
    // The matrix is rounded, so far from the origin its rays pass up to a millimetre beside the eye. A reconstructed
    // point near the eye, divided by its distance, magnifies that error at the ground. The direction between two points
    // of a ray avoids it. Within 1,048 m of the origin, where the deviation does not grow, the single point is used.
    const bool distant = !parallel && rayStray(eye) > .001f;
    const auto at = [&](double x, double y) {
        const glm::dvec3 p = distant ? point(x, y, .25) - point(x, y, .5) : point(x, y, .5);
        const double axial = glm::dot(p, forward);
        return parallel ? p - forward * axial : p / axial;
    };
    const auto centre = at(0, 0), across = at(1, 0) - centre, down = at(0, 1) - centre;
    RayFrame f;
    f.centre = {glm::vec3(centre), view.depth.x};
    f.across = {glm::vec3(across), view.depth.y};
    f.down = {glm::vec3(down), view.depth.z};
    if (distant) { // The same for the depth, whose distance is measured from where the rays meet.
        const glm::dmat4 vp(viewProjection);
        double z[2], key[2];
        for (int i = 0; i < 2; ++i) {
            const glm::dvec4 clip = vp * glm::dvec4(glm::dvec3(eye) + forward * (1. + i), 1);
            z[i] = clip.z / clip.w, key[i] = 1 / clip.w;
        }
        const double scale = (key[1] - key[0]) / (z[1] - z[0]);
        f.centre.w = float(scale), f.across.w = float(key[0] - scale * z[0]);
    }
    f.forward = view.forward;
    f.eye = {eye, float(2 * glm::length(down) / height)};
    f.layout = {first, width, height, 0};
    return f;
}
} // namespace detail
} // namespace raysynapse::gpu
