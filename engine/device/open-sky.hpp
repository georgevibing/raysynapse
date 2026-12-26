#pragma once
// The device side of render::OpenSky: what Pipeline reports and the constants both devices upload. GPU-free, so the
// portable tests check them. See docs/open-sky.md.
#include "fog.hpp"
#include "../render/open-sky.hpp"
#include <array>
#include <cstdint>
#include <string>

namespace engine::gpu {
// What Effects::openSky drew in the last view.
struct OpenSkyState {
    render::SkyTier asked = render::SkyTier::off, tier = render::SkyTier::off; // `tier` is what ran.
    std::string reason;        // Why it is not what was asked. Empty when it is.
    render::SkyLight light{};  // What Lighting::direction and radiance were set to.
    float lightAge = 0;        // Frames since the light from the sky was last complete.
    std::uint64_t bytes = 0;   // Graphics memory of the sky.
};

namespace detail {
namespace sky = render::detail;
inline constexpr float skyFarKm = 200; // How far the air between camera and surfaces is worked out, at least.
// Constants of the open-sky shaders for one view and frame, as open-sky.slang lays them out.
struct alignas(16) SkyFrame {
    glm::vec4 eye;                                                       // Metres. w: kilometres above the sea.
    glm::vec4 forward;                                                   // w: 1 for a parallel view.
    glm::vec4 right, up;                                                 // Times the half extent.
    glm::vec4 previousEye, previousForward, previousRight, previousUp;   // w of the first: 1 if valid.
    glm::vec4 screen;                                                    // Pixels and their inverses.
    glm::vec4 jitter;                                                    // Pixels, this frame and the last.
    glm::vec4 clock;                                                     // Seconds, step, frame, exposure.
    glm::vec4 sun, sunLight, moon, moonLight;
    glm::vec4 molecules, haze, hazeLoss, ozone, ground, shell;
    std::array<glm::vec4, 3> stars;
};
static_assert(sizeof(SkyFrame) == 384);

// The part that follows from the sky alone.
inline SkyFrame skyFrame(const render::OpenSky& s) {
    SkyFrame f{};
    const auto& a = s.air;
    const glm::vec3 sun = glm::normalize(s.sun), moon = glm::normalize(s.moon);
    f.sun = {sun, sky::sunRadius * s.sunSize};
    f.sunLight = {s.sunColor * s.sunlight, 1};
    f.moon = {moon, sky::moonRadius * s.moonSize};
    f.moonLight = {sky::moonIlluminance(s), .5f - .5f * glm::dot(sun, moon)};
    f.molecules = {glm::vec3(1000. * sky::airScatter * glm::dvec3(a.color) * double(a.density)), float(sky::airHeight / 1000)};
    const glm::vec3 loss(float(1000 * sky::hazeLoss * a.haze));
    f.haze = {loss * a.hazeColor, a.hazeHeight / 1000};
    f.hazeLoss = {loss, a.hazeForward};
    f.ozone = {glm::vec3(1000. * sky::ozoneLoss * double(a.ozone)), float(sky::ozoneHeight / 1000)};
    f.ground = {a.ground, a.planetRadius / 1000};
    f.shell = {a.thickness / 1000, float(sky::ozoneWidth / 1000), skyFarKm, 0};
    // Rows of the turn from the scene to the stars, whose z is the pole.
    const glm::vec3 pole = glm::normalize(s.pole);
    const glm::vec3 west = glm::normalize(glm::cross(std::abs(pole.y) < .999f ? glm::vec3(0, 1, 0) : glm::vec3(0, 0, -1), pole));
    const glm::vec3 south = glm::cross(pole, west); // Where the equator of the stars crosses the meridian.
    const float c = std::cos(s.starTurn), n = std::sin(s.starTurn);
    f.stars[0] = {south * c + west * n, s.stars};
    f.stars[1] = {south * n - west * c, s.stars};
    f.stars[2] = {pole, s.stars};
    return f;
}
inline void skyView(SkyFrame& f, const render::OpenSky& s, const FogBasis& view, const FogBasis* previous, glm::uvec2 screen,
                    glm::vec2 jitter, glm::vec2 lastJitter, float step, std::uint64_t frame, float exposure) {
    f.eye = {view.eye, float(sky::skyHeight(s.air, view.eye.y))};
    // From high above the horizon is farther away.
    f.shell.z = std::max(skyFarKm, float(1.1 * std::sqrt(double(f.eye.w) * (2. * f.ground.w + f.eye.w))));
    f.forward = {view.forward, view.orthographic ? 1.f : 0.f};
    f.right = {view.right, 0};
    f.up = {view.up, 0};
    const bool valid = previous && previous->orthographic == view.orthographic;
    const FogBasis& p = valid ? *previous : view;
    f.previousEye = {p.eye, valid ? 1.f : 0.f};
    f.previousForward = {p.forward, 0};
    f.previousRight = {p.right, 0};
    f.previousUp = {p.up, 0};
    f.screen = {float(screen.x), float(screen.y), 1.f / float(screen.x), 1.f / float(screen.y)};
    f.jitter = {jitter, lastJitter};
    f.clock = {s.time, step, float(frame % 65536), exposure};
}
// Whether the tables that belong to the air alone have to be worked out again.
inline bool sameAir(const SkyFrame& a, const SkyFrame& b) {
    return a.molecules == b.molecules && a.haze == b.haze && a.hazeLoss == b.hazeLoss && a.ozone == b.ozone && a.ground == b.ground &&
           glm::vec2(a.shell) == glm::vec2(b.shell);
}
} // namespace detail
} // namespace engine::gpu
