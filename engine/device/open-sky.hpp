#pragma once
// The device side of render::OpenSky: what Pipeline reports and the constants both devices upload. GPU-free, so the
// portable tests check them. See docs/open-sky.md.
#include "fog.hpp"
#include "../render/open-sky.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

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
inline constexpr double skyHour = 3600; // The clock of the shaders starts again after so many seconds.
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
    f.clock = {float(s.time - std::floor(s.time / skyHour) * skyHour), step, float(frame % 65536), exposure};
}
// Whether the tables that belong to the air alone have to be worked out again.
inline bool sameAir(const SkyFrame& a, const SkyFrame& b) {
    return a.molecules == b.molecules && a.haze == b.haze && a.hazeLoss == b.hazeLoss && a.ozone == b.ozone && a.ground == b.ground &&
           glm::vec2(a.shell) == glm::vec2(b.shell);
}

// Constants of open-sky-far.slang.
struct alignas(16) AirFarFrame {
    std::uint32_t at = 0, across = 0, slices = 0, pad = 0;
};
inline constexpr unsigned airAcross = 32, airSlices = 32;
inline constexpr std::uint64_t airFarBytes = 8ull * (2 + airAcross * airAcross * airSlices);
inline AirFarFrame airFarFrame(const AirTable& table) { return {table.at[std::size_t(AirPart::far)], airAcross, airSlices, 0}; }

// Sizes of the tables, as the shaders have them.
inline constexpr glm::uvec2 skyThroughSize{256, 64}, skyAgainSize{32, 32}, skyViewSize{256, 144};
inline constexpr unsigned skyCube = 128, skyCubeLevels = 6; // Edge of the whole sky and its levels, down to 4.
inline constexpr unsigned skyTile = 128;                    // Texels along the side of a tile of the environment atlas.
// Constants of open-sky-light.slang.
struct alignas(16) SkyLightStep {
    glm::vec4 tile, blend, turns, around;
};
static_assert(sizeof(SkyLightStep) == 64);

// How bright the sky straight above is, only to compare two moments: light scattered once on the way down.
inline double skyGlow(const render::OpenSky& s, double h) {
    const auto& a = s.air;
    const auto ball = sky::skyBall(a);
    const glm::vec3 sun = glm::normalize(s.sun), moon = glm::normalize(s.moon);
    const glm::dvec3 sunlight(s.sunColor * s.sunlight), moonlight(sky::moonIlluminance(s));
    glm::dvec3 sum(0), left(1);
    constexpr int steps = 8;
    double from = h;
    for (int i = 0; i < steps; ++i) {
        const double w = double(i + 1) / steps, to = h + (std::min(ball.top, h + 60) - h) * w * w, there = .5 * (from + to);
        const auto loss = sky::airLoss(a, there);
        const auto scatter = 1000. * sky::airScatter * glm::dvec3(a.color) * double(a.density) * std::exp(-there * 1000 / sky::airHeight);
        sum += left * scatter * (to - from) *
               (sunlight * sky::airBeam(a, there, sun.y, sky::sunRadius * s.sunSize) + moonlight * sky::airBeam(a, there, moon.y, sky::moonRadius * s.moonSize));
        left *= glm::exp(-loss * (to - from));
        from = to;
    }
    return std::max(1e-30, glm::dot(sum, glm::dvec3(.2126, .7152, .0722)));
}

// What the light of the sky depends on.
struct SkyKey {
    SkyFrame light{}; // Without the camera.
    float height = 0; // Of the view that the light belongs to, in kilometres.
    double glow = 0;
    // A few metres up or down change nothing that shows.
    [[nodiscard]] bool same(const SkyKey& o) const {
        return sameAir(light, o.light) && light.sun == o.light.sun && light.sunLight == o.light.sunLight && light.moon == o.light.moon &&
               light.moonLight == o.light.moonLight && std::abs(height - o.height) <= .02f * o.height + .005f;
    }
    // Too much for one frame to be the day going on.
    [[nodiscard]] bool jumps(const SkyKey& o) const {
        const double ratio = glow / std::max(1e-30, o.glow);
        const bool night = std::max(glow, o.glow) < 1e-9 * double(light.sunLight.y);
        return glm::dot(glm::vec3(light.sun), glm::vec3(o.light.sun)) < .99905f || (!night && (ratio > 1.6 || ratio < .625));
    }
};
inline SkyKey skyKey(const render::OpenSky& s, float y) {
    const double h = sky::skyHeight(s.air, y);
    return {skyFrame(s), float(h), skyGlow(s, h)};
}

// One frame of work on the light of the sky. Three atlases take turns: surfaces see a blend of the older and the
// newer one while the next is worked out a few tiles at a time. Each holds light times the exposure it was made at,
// which keeps a night exact in half floats.
inline constexpr unsigned skySlices = 10, skyTiles = 11;
struct SkyShine {
    bool whole = false;              // Work out the cube of the whole sky and the lobes of `next`.
    unsigned first = 0, count = 0;   // Tiles of `next`.
    bool blend = false;              // Write the atlas and lobes that surfaces read.
    unsigned next = 0, older = 0, newer = 0;
    float olderShare = 0, newerShare = 1;
    float scale = 1;                 // What surfaces read is light times this.
};
// One block of constants for each tile, then one for everything else. `stored`: what surfaces read is light times
// this. `dim` is Effects::environmentScale, `ambient` other light from everywhere and `fog` Fog::ambientScale.
inline std::array<SkyLightStep, skyTiles + 1> skyLightSteps(const SkyShine& s, unsigned side, float stored, float dim, glm::vec3 ambient,
                                                            float fog) {
    std::array<SkyLightStep, skyTiles + 1> steps{};
    const float unit = stored / s.scale;
    for (unsigned i = 0; i < steps.size(); ++i)
        steps[i] = {{float(i), float(side), float(skyCube), 0},
                    {s.olderShare * unit, s.newerShare * unit, dim / stored, 0},
                    {float(s.next), float(s.older), float(s.newer), 0},
                    {ambient, fog}};
    return steps;
}
class SkyPace {
  public:
    SkyShine step(const SkyKey& key, float gain, bool cut) {
        gain = std::clamp(gain, 1e-12f, 1e12f);
        SkyShine out;
        if (!valid || (cut && !key.same(last)) || key.jumps(last)) {
            // All at once. What was there says nothing about this sky.
            out.next = next;
            made[next] = {gain, key.glow};
            older = newer = next;
            next = (next + 1) % 3;
            out.whole = true;
            out.count = skyTiles;
            slice = skySlices;
            now = key;
            valid = true;
            age = 0;
            scale = gain;
            finish(out, key, 1);
            last = key;
            return out;
        }
        last = key;
        ++age;
        if (slice >= skySlices) {
            const float drift = gain / made[newer].gain;
            working = !key.same(now) || drift > 64 || drift < 1 / 64.f;
            if (!working && older == newer) {
                // Nothing to do, but for an exposure that has moved far away from the one of the atlas.
                out.next = next;
                age = 0;
                const bool far = gain > 8 * scale || scale > 8 * gain;
                if (far)
                    scale = gain;
                finish(out, key, 1);
                out.blend = far;
                return out;
            }
            slice = 0;
            if (working)
                coming = key;
        }
        if (working) {
            if (slice == 0) {
                out.whole = true;
                made[next] = {gain, key.glow};
            } else {
                // The first tile takes a single look at the cube. Then two, and one for each frame after that.
                constexpr std::array<unsigned, skySlices + 1> begins{0, 0, 2, 4, 5, 6, 7, 8, 9, 10, 11};
                out.first = begins[slice];
                out.count = begins[slice + 1] - out.first;
            }
        }
        out.next = next;
        scale = gain;
        finish(out, key, float(slice + 1) / skySlices);
        if (++slice == skySlices) {
            older = newer;
            if (working) {
                newer = next;
                next = 3 - older - newer;
                now = coming;
                age = skySlices;
            } else {
                next = (newer + 1) % 3;
            }
        }
        return out;
    }
    [[nodiscard]] bool begun() const { return valid; }
    [[nodiscard]] unsigned frames() const { return age; }
    void forget() { valid = false; }

  private:
    struct Made {
        float gain = 1;
        double glow = 0;
    };
    void finish(SkyShine& out, const SkyKey& key, float t) const {
        out.blend = true;
        out.older = older, out.newer = newer, out.scale = scale;
        // An atlas is a little older than the sun. It follows how bright the sky is by now.
        const auto share = [&](unsigned i) {
            return scale / made[i].gain * float(std::clamp(key.glow / std::max(1e-30, made[i].glow), .25, 4.));
        };
        out.olderShare = (1 - t) * share(older);
        out.newerShare = t * share(newer);
    }
    std::array<Made, 3> made{};
    unsigned older = 0, newer = 0, next = 0, slice = skySlices, age = 0;
    SkyKey now{}, coming{}, last{};
    float scale = 1;
    bool valid = false, working = false;
};

// What a pipeline remembers of the sky from frame to frame, the same on both backends.
class SkyTrack {
  public:
    struct Step {
        SkyFrame frame{};
        bool air = false;    // Work out the tables of the air.
        bool drives = false; // This view renews the light.
        SkyShine shine{};
    };
    explicit SkyTrack(unsigned slots = 1) : views(slots) {}
    // The light belongs to the window. A target lights the scene only while no window draws.
    [[nodiscard]] bool drives(unsigned slot) const { return slot == 0 || slot == owner || idle > 4 * views.size(); }
    Step step(unsigned slot, const render::OpenSky& s, const render::Perspective& camera, glm::uvec2 screen, glm::vec2 jitter, float gain,
              bool cut) {
        Step out;
        auto& view = views.at(slot);
        const auto basis = fogBasis(camera);
        const auto key = skyKey(s, camera.eye.y);
        out.frame = key.light;
        out.air = !tables || !sameAir(out.frame, air);
        if (out.air)
            air = out.frame, tables = true;
        const double passed = s.time - view.time;
        const float seconds = view.valid && passed > 0 && passed < 1 ? float(passed) : 0.f;
        skyView(out.frame, s, basis, view.valid && !cut ? &view.basis : nullptr, screen, jitter, view.valid ? view.jitter : jitter, seconds,
                view.frames, gain);
        out.drives = drives(slot);
        if (out.drives) {
            owner = slot, idle = 0;
            out.shine = pace.step(key, gain, cut);
        } else {
            ++idle;
        }
        view = {basis, jitter, s.time, view.frames + 1, true};
        return out;
    }
    void release(unsigned slot) { views.at(slot) = {}; }
    // The programs or textures are new, or the sky was off.
    void forget() {
        tables = false;
        pace.forget();
        for (auto& view : views)
            view.valid = false;
    }
    [[nodiscard]] unsigned age() const { return pace.frames(); }

  private:
    struct View {
        FogBasis basis{};
        glm::vec2 jitter{0};
        double time = 0;
        std::uint64_t frames = 0;
        bool valid = false;
    };
    std::vector<View> views;
    SkyPace pace;
    SkyFrame air{};
    std::size_t idle = 0;
    unsigned owner = 0;
    bool tables = false;
};
} // namespace detail
} // namespace engine::gpu
