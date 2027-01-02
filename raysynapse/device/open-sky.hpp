#pragma once
// Device side of render::OpenSky: the state that Pipeline reports and the constants that every backend uploads.
// GPU-free, so the portable tests check them. See docs/open-sky.md.
#include "fog.hpp"
#include "../render/open-sky.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace raysynapse::gpu {
// State of Effects::openSky in the last view.
struct OpenSkyState {
    render::SkyTier asked = render::SkyTier::off, tier = render::SkyTier::off; // Requested tier, and the tier that ran.
    std::string reason;        // Why `tier` differs from `asked`. Empty when it does not.
    render::SkyLight light{};  // The values used for Lighting::direction and radiance.
    float lightAge = 0;        // Frames since the sky light was last complete.
    std::uint64_t bytes = 0;   // Graphics memory of the sky.
    bool cloudsComing = false; // Clouds are requested, and their resources are not complete yet.
};

namespace detail {
namespace sky = render::detail;
inline constexpr double skyHour = 3600; // Period in seconds of the shader clock.
inline constexpr float skyFarKm = 200; // Minimum range in kilometres of the aerial perspective.
inline constexpr unsigned skyAgainParts = 32; // One for each height in the multiple scattering table.
// Constants of the open-sky shaders for one view and frame, as open-sky.slang lays them out.
struct SkyFrame {
    glm::vec4 eye;                                                       // Metres. w: kilometres above the sea.
    glm::vec4 forward;                                                   // w: 1 for a parallel view.
    glm::vec4 right, up;                                                 // Times the half extent.
    glm::vec4 previousEye, previousForward, previousRight, previousUp;   // w of the first: 1 if valid.
    glm::vec4 screen;                                                    // Pixels and their inverses.
    glm::vec4 jitter;                                                    // Pixels, this frame and the last.
    glm::vec4 clock;                                                     // Seconds, step, frame, exposure.
    glm::vec4 sun, sunLight, moon, moonLight;
    glm::vec4 molecules, haze, hazeLoss, ozone, ground, shell;
    std::array<glm::vec4, 3> stars;  // w: illuminance of a star of magnitude 0, night glow, milky way.
    glm::vec4 droplets, layers;      // See open-sky.slang.
    std::array<glm::vec4, 3> colour; // Rows from the three wavelengths to scene colour.
    glm::vec4 work;                  // Strip of the milky way, first part of multiple scattering, number of parts.
    // render::SkyLook. All colours here are scales for light at the three wavelengths.
    std::array<glm::vec4, 3> own;    // As `colour`, without night desaturation. w of the first: 1 if they differ.
    glm::vec4 airTint;               // Less 1. w: 1 / airReach.
    glm::vec4 glow;                  // horizonGlow less 1, twinkle.
    glm::vec4 cloudColor;            // w: cloudContrast.
    glm::vec4 cloudShade;            // w: silver.
    glm::vec4 optics;                // halo, rainbow, fraction of the faintest stars that are part of the sky image.
    glm::vec4 starLook;              // faintStars, starSize, starColor, starGlow.
    glm::vec4 galaxyLook;            // w: galaxyContrast.
    glm::vec4 nightLook;             // nebulae, aureole, sunEdge, OpenSky::shootingStars.
};
static_assert(sizeof(SkyFrame) == 656);

// The part that depends on the sky alone, for an eye at a height in kilometres above the sea.
inline SkyFrame skyFrame(const render::OpenSky& s, double h = 0) {
    SkyFrame f{};
    const auto& a = s.air;
    const glm::vec3 sun = glm::normalize(s.sun), moon = glm::normalize(s.moon);
    f.sun = {sun, sky::sunRadius * s.sunSize};
    f.sunLight = {glm::vec3(sky::sunWaves(s)), 1};
    f.moon = {moon, sky::moonRadius * s.moonSize};
    f.moonLight = {glm::vec3(sky::moonIlluminance(s)), .5f - .5f * glm::dot(sun, moon)};
    const auto air = sky::airNumbers(a);
    f.molecules = {glm::vec3(air.molecules), float(air.column)};
    f.haze = {glm::vec3(air.haze), float(air.hazeHeight)};
    f.hazeLoss = {glm::vec3(air.hazeLoss), float(sky::hazeForward(air.shape))};
    f.ozone = {glm::vec3(air.ozone), float(air.ozoneHeight)};
    f.ground = {a.ground, float(air.radius)};
    f.shell = {float(air.top), float(air.ozoneWidth), skyFarKm, 0};
    f.droplets = glm::vec4(air.shape);
    f.layers = glm::vec4(air.hazeTop, air.hazeEdge, air.hazeAbove, air.dust);
    const auto rows = sky::skyColours(s, h);
    for (std::size_t i = 0; i < 3; ++i)
        f.colour[i] = {glm::vec3(rows.sky[i]), 0}, f.own[i] = {glm::vec3(rows.own[i]), 0};
    f.own[0].w = rows.sky != rows.own, f.colour[0].w = float(rows.soft);
    f.work = {0, 0, skyAgainParts, 0};
    const auto& look = s.look;
    f.airTint = {glm::vec3(sky::tintWaves(look.airTint) - 1.), 1 / look.airReach};
    f.glow = {look.horizonGlow - 1, look.twinkle, 0, 0};
    f.cloudColor = {glm::vec3(sky::tintWaves(look.cloudColor)), look.cloudContrast};
    f.cloudShade = {glm::vec3(sky::tintWaves(look.cloudShade)), look.silver};
    f.optics = {look.halo, look.rainbow, s.tier > render::SkyTier::low ? 1.f : 0.f, 0};
    f.starLook = {look.faintStars, look.starSize, look.starColor, look.starGlow};
    f.galaxyLook = {glm::vec3(sky::tintWaves(look.galaxyColor)), look.galaxyContrast};
    f.nightLook = {look.nebulae, look.aureole, look.sunEdge, s.shootingStars};
    // Rows of the rotation from the scene to the stars. z is the pole.
    const glm::vec3 pole = glm::normalize(s.pole);
    const glm::vec3 west = glm::normalize(glm::cross(std::abs(pole.y) < .999f ? glm::vec3(0, 1, 0) : glm::vec3(0, 0, -1), pole));
    const glm::vec3 south = glm::cross(pole, west); // Where the celestial equator crosses the meridian.
    const float c = std::cos(s.starTurn), n = std::sin(s.starTurn);
    // Stars are invisible in daylight, except from high altitude. Otherwise nothing of the night sky is
    // drawn.
    const float dark = sun.y < -.035f ? s.sunlight : 0.f, faint = dark * s.stars;
    f.stars[0] = {south * c + west * n, float(sky::starShare) * faint};
    f.stars[1] = {south * n - west * c, float(sky::glowShare) * dark * (1 + (look.nightLight - 1) * float(rows.night))};
    f.stars[2] = {pole, float(sky::galaxyShare) * faint * look.galaxy};
    return f;
}
inline void skyView(SkyFrame& f, const render::OpenSky& s, const FogBasis& view, const FogBasis* previous, glm::uvec2 screen,
                    glm::vec2 jitter, glm::vec2 lastJitter, float step, std::uint64_t frame, float exposure) {
    f.eye = {view.eye, float(sky::skyHeight(s.air, view.eye.y))};
    // The distance to the horizon grows with altitude.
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
    // The faintest stars fade in with the size of their grid cells on screen: none at 2.4 pixels
    // across, all at 3.15.
    const float cell = 1.5708f / 264, pixel = 4 * glm::length(view.right) * glm::length(view.up) * f.screen.z * f.screen.w;
    // None in an orthographic view, whose pixels all have the same direction.
    f.optics.z *= view.orthographic ? 0.f : std::clamp((cell * cell / std::max(pixel, 1e-12f) - 5.8f) / 4.1f, 0.f, 1.f);
    f.jitter = {jitter, lastJitter};
    f.clock = {float(s.time - std::floor(s.time / skyHour) * skyHour), step, float(frame % 65536), exposure};
}
// Size of the milky way image, 4 bytes a texel. The edges of dark clouds need about 0.1 degree a
// texel.
inline glm::uvec2 skyGalaxySize(render::SkyTier tier) {
    return tier <= render::SkyTier::low ? glm::uvec2(2048, 256) : tier == render::SkyTier::medium ? glm::uvec2(3072, 384) : glm::uvec2(4096, 512);
}
inline constexpr unsigned skyGalaxyStrip = 32; // Rows that one dispatch of 4 groups down covers.
// Number of stars drawn individually, brightest first. About 9000 are visible to the naked eye over the whole sphere.
// Fainter ones are part of the sky image, see starCarpet. A shooting star precedes them.
inline unsigned skyStarCount(const SkyFrame& f, render::SkyTier tier) {
    if (f.stars[0].w <= 0 || f.forward.w > 0)
        return 0;
    const unsigned most = tier <= render::SkyTier::medium ? 12000u : 30000u;
    return (f.nightLook.w > 0 ? 1u : 0u) + (f.starLook.x > 0 ? most : 700u); // With faintStars at 0 the others are black.
}
// Whether the tables that depend on the air alone are still valid.
inline bool sameAir(const SkyFrame& a, const SkyFrame& b) {
    return a.molecules == b.molecules && a.haze == b.haze && a.hazeLoss == b.hazeLoss && a.ozone == b.ozone && a.ground == b.ground &&
           glm::vec2(a.shell) == glm::vec2(b.shell) && a.droplets == b.droplets && a.layers == b.layers;
}

// Constants of open-sky-far.slang.
struct AirFarFrame {
    std::uint32_t at = 0, across = 0, slices = 0, pad = 0;
};
inline constexpr unsigned airAcross = 32, airSlices = 32;
inline constexpr std::uint64_t airFarBytes = 8ull * (2 + airAcross * airAcross * airSlices);
inline AirFarFrame airFarFrame(const AirTable& table) { return {table.at[std::size_t(AirPart::clear)], airAcross, airSlices, 0}; }

// Sizes of the tables, as the shaders have them.
inline constexpr glm::uvec2 skyThroughSize{256, 64}, skyAgainSize{32, 192}, skyViewSize{256, 144};
inline constexpr glm::uvec3 skyAgainGroups{32, 32, 1}; // One for each texel in the first block of that table.
inline constexpr unsigned skyCube = 128, skyCubeLevels = 6; // Edge of the cube of the whole sky, and its levels down to 4.
// Texels along the side of a tile of the environment atlas. Odd, so that texel centres lie on the folds of the
// octahedral map. Otherwise reflections show the folds as lines along the four main directions.
inline constexpr unsigned skyTile = 129;
static_assert(skyTile % 2 == 1);
// Constants of open-sky-light.slang.
struct SkyLightStep {
    glm::vec4 tile, blend, turns, around;
    std::array<glm::vec4, 7> flash{}; // FlashSky in open-sky-bolt.hpp, 0 without a flash.
};
static_assert(sizeof(SkyLightStep) == 176);

// Approximate zenith luminance from single scattering, only for comparing two moments.
inline double skyGlow(const render::OpenSky& s, double h) {
    const auto& a = s.air;
    const auto ball = sky::skyBall(a);
    const glm::vec3 sun = glm::normalize(s.sun), moon = glm::normalize(s.moon);
    const auto air = sky::airNumbers(a);
    const glm::dvec3 sunlight = sky::sunWaves(s), moonlight = sky::moonIlluminance(s);
    glm::dvec3 sum(0), left(1);
    constexpr int steps = 8;
    h = std::min(h, ball.top - 1);
    double from = h;
    for (int i = 0; i < steps; ++i) {
        const double w = double(i + 1) / steps, to = h + (std::min(ball.top, h + 60) - h) * w * w, there = .5 * (from + to);
        const auto here = sky::airAt(air, there);
        sum += left * here.molecules * (to - from) *
               (sunlight * sky::airBeam(air, there, sun.y, sky::sunRadius * s.sunSize) + moonlight * sky::airBeam(air, there, moon.y, sky::moonRadius * s.moonSize));
        left *= glm::exp(-here.loss * (to - from));
        from = to;
    }
    return std::max(1e-30, glm::dot(sum, glm::dvec3(.3548, .5837, .0616)));
}

// Whether both give the same colours and the same glow for unchanged light.
inline bool sameLook(const SkyFrame& a, const SkyFrame& b) {
    const bool dark = a.stars[0].w > 0 || a.stars[1].w > 0 || a.stars[2].w > 0; // Otherwise the stars have no effect.
    return a.colour == b.colour && a.own == b.own && a.glow == b.glow && a.stars[1].w == b.stars[1].w && a.nightLook.y == b.nightLook.y &&
           (!dark || (a.stars == b.stars && a.starLook == b.starLook && a.galaxyLook == b.galaxyLook && a.nightLook.x == b.nightLook.x));
}

// Inputs of the sky light.
struct SkyKey {
    SkyFrame light{}; // Camera fields excluded.
    float height = 0; // Camera height of the view that the light belongs to, in kilometres.
    double glow = 0;
    bool clouds = false; // Clouds change in every frame.
    unsigned rows = 0;   // Rows of the milky way that are complete.
    bool settled = true; // The multiple scattering table has converged.
    // Small changes of height are not visible.
    [[nodiscard]] bool same(const SkyKey& o) const {
        return !clouds && !o.clouds && rows == o.rows && settled == o.settled && sameAir(light, o.light) && sameLook(light, o.light) && light.sun == o.light.sun && light.sunLight == o.light.sunLight && light.moon == o.light.moon &&
               light.moonLight == o.light.moonLight && std::abs(height - o.height) <= .02f * o.height + .005f;
    }
    // Whether the change exceeds the continuous motion of a day in one frame.
    [[nodiscard]] bool jumps(const SkyKey& o) const {
        const double ratio = glow / std::max(1e-30, o.glow);
        const bool night = std::max(glow, o.glow) < 1e-9 * double(light.sunLight.y);
        return glm::dot(glm::vec3(light.sun), glm::vec3(o.light.sun)) < .99905f || (!night && (ratio > 1.6 || ratio < .625));
    }
};
inline SkyKey skyKey(const render::OpenSky& s, float y) {
    const double h = sky::skyHeight(s.air, y);
    return {skyFrame(s, h), float(h), skyGlow(s, h), s.clouds.any() || s.highClouds.any()};
}

// One frame of the sky light update. Three atlases rotate: surfaces use a blend of the older and the newer one
// while the next is computed a few tiles at a time. Each stores light times the exposure at its creation, which
// keeps night values in the range of half floats.
inline constexpr unsigned skySlices = 10, skyTiles = 11;
struct SkyShine {
    bool whole = false;              // Render the cube of the whole sky and the lobes of `next`.
    unsigned first = 0, count = 0;   // Tiles of `next`.
    bool blend = false;              // Write the atlas and lobes that surfaces read.
    unsigned next = 0, older = 0, newer = 0;
    float olderShare = 0, newerShare = 1;
    float scale = 1;                 // Surfaces read light times this.
};
// One block of constants for each tile, then one for everything else. `stored`: surfaces read light times this.
// `dim` is Effects::environmentScale, `ambient` the other ambient light and `fog` Fog::ambientScale.
inline std::array<SkyLightStep, skyTiles + 1> skyLightSteps(const SkyShine& s, unsigned side, float stored, float dim, glm::vec3 ambient,
                                                            float fog) {
    std::array<SkyLightStep, skyTiles + 1> steps{};
    const float unit = stored / s.scale;
    for (unsigned i = 0; i < steps.size(); ++i)
        steps[i] = {{float(i), float(side), float(skyCube), 0},
                    {s.olderShare * unit, s.newerShare * unit, dim / stored, 0},
                    {float(s.next), float(s.older), float(s.newer), 0},
                    {ambient, fog}, {}};
    return steps;
}
class SkyPace {
  public:
    SkyShine step(const SkyKey& key, float gain, bool cut) {
        gain = std::clamp(gain, 1e-12f, 1e12f);
        SkyShine out;
        if (!valid || (cut && !key.same(last)) || key.jumps(last)) {
            // Update everything at once. The previous atlases belong to a different sky.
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
                // Idle, except when the exposure has moved far from the one of the atlas.
                out.next = next;
                age = 0;
                const bool away = gain > 8 * scale || scale > 8 * gain;
                if (away)
                    scale = gain;
                finish(out, key, 1);
                out.blend = away;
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
                // The first step renders the cube alone. Two steps of two tiles follow, then one tile a step.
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
    // For a view that does not update the light: the result of the last step() for surfaces, haze
    // and smoke.
    [[nodiscard]] SkyShine rest() const { return kept; }
    [[nodiscard]] bool begun() const { return valid; }
    [[nodiscard]] unsigned frames() const { return age; }
    void forget() { valid = false; }

  private:
    struct Made {
        float gain = 1;
        double glow = 0;
    };
    void finish(SkyShine& out, const SkyKey& key, float t) {
        out.blend = true;
        out.older = older, out.newer = newer, out.scale = scale;
        // Compensates the age of an atlas by the change of sky brightness since its creation.
        const auto share = [&](unsigned i) {
            return scale / made[i].gain * float(std::clamp(key.glow / std::max(1e-30, made[i].glow), .25, 4.));
        };
        out.olderShare = (1 - t) * share(older);
        out.newerShare = t * share(newer);
        kept = {.next = next, .older = older, .newer = newer, .olderShare = out.olderShare, .newerShare = out.newerShare, .scale = scale};
    }
    std::array<Made, 3> made{};
    unsigned older = 0, newer = 0, next = 0, slice = skySlices, age = 0;
    SkyKey now{}, coming{}, last{};
    SkyShine kept{};
    float scale = 1;
    bool valid = false, working = false;
};

// All views of a pipeline share the images and maps of the sky, whose sizes depend on the tier. So all of them use one
// tier: that of the window, or of a target while no window draws. It does not change within a frame that has recorded a
// view, whose commands still read these resources.
class SkyTiers {
  public:
    // slot: 0 for the window, 1 + i for target i. recorded: a view of this frame has been recorded.
    render::SkyTier choose(unsigned slot, render::SkyTier asked, bool recorded) {
        if (asked == render::SkyTier::off)
            return asked;
        if (slot == 0 || slot == owner || idle > 64)
            owner = slot, idle = 0, wanted = asked;
        else
            ++idle;
        if (!recorded || now == render::SkyTier::off)
            now = wanted;
        return now;
    }

  private:
    render::SkyTier now = render::SkyTier::off, wanted = render::SkyTier::off;
    unsigned owner = 0, idle = 65; // Views since the owner drew.
};

// Per-pipeline state of the sky between frames, the same on every backend.
class SkyTrack {
  public:
    struct Step {
        SkyFrame frame{};
        bool air = false;    // Compute the transmittance table.
        unsigned turns = 0;  // Iterations of multiple scattering, each from the last result. See work.yz.
        // Strips of the milky way to draw, first and count, and the size of its image, which can change. All of them in
        // a first frame, otherwise one in each.
        unsigned strip = 0, strips = 0;
        glm::uvec2 galaxy{0};
        bool drives = false; // This view updates the light.
        SkyShine shine{};
    };
    explicit SkyTrack(unsigned slots = 1) : views(slots) {}
    // The light belongs to the window. A target updates it only while no window draws, or before the first one does,
    // because a game may draw a static target before any window frame.
    [[nodiscard]] bool drives(unsigned slot) const { return slot == 0 || slot == owner || !pace.begun() || idle > 4 * views.size(); }
    // `cloudy`: the view still shows clouds that the host has removed. The light is updated until they are
    // gone.
    Step step(unsigned slot, const render::OpenSky& s, const render::Perspective& camera, glm::uvec2 screen, glm::vec2 jitter, float gain,
              bool cut, bool cloudy = false) {
        Step out;
        auto& view = views.at(slot);
        const auto basis = fogBasis(camera);
        auto key = skyKey(s, camera.eye.y);
        key.clouds |= cloudy;
        out.frame = key.light;
        out.air = !tables || !sameAir(out.frame, air);
        if (out.air) {
            // Weather changes the air gradually, and the table follows it a part at a time. Different air restarts it:
            // three iterations at once are accurate to a few percent, and the parts of the next frames converge.
            const auto alike = [](float a, float b) { return std::max(a, b) < 1.3f * std::min(a, b) + 1e-4f; };
            const bool jump = !tables || cut || !alike(out.frame.hazeLoss.y, air.hazeLoss.y) || !alike(out.frame.molecules.y, air.molecules.y) ||
                              !alike(out.frame.haze.w, air.haze.w);
            out.turns = jump ? 3 : 1;
            owed = (jump ? 2 : 4) * skyAgainParts;
            air = out.frame, tables = true;
        } else if (owed) {
            out.turns = 1, --owed;
        }
        if (out.turns == 1) {
            out.frame.work = {0, float(part), 1, 0};
            part = (part + 1) % skyAgainParts;
        }
        if (out.frame.stars[2].w > 0) {
            if (const auto size = skyGalaxySize(s.tier); size != galaxy)
                galaxy = size, drawn = 0;
            if (const unsigned all = galaxy.y / skyGalaxyStrip; drawn < all) {
                out.strip = drawn;
                out.strips = view.valid && !cut ? 1 : all - drawn;
                drawn += out.strips;
            }
            out.galaxy = galaxy, key.rows = drawn;
        }
        const double passed = s.time - view.time;
        const float seconds = view.valid && passed > 0 && passed < 1 ? float(passed) : 0.f;
        skyView(out.frame, s, basis, view.valid && !cut ? &view.basis : nullptr, screen, jitter, view.valid ? view.jitter : jitter, seconds,
                view.frames, gain);
        out.frame.work.x = float(out.strip);
        out.drives = drives(slot);
        if (out.drives) {
            owner = slot, idle = 0;
            // The first light uses a table with a few percent of error. Without this a static sky would keep it.
            key.settled = owed == 0;
            out.shine = pace.step(key, gain, cut);
        } else {
            ++idle;
            out.shine = pace.rest();
        }
        view = {basis, jitter, s.time, view.frames + 1, true};
        return out;
    }
    void release(unsigned slot) { views.at(slot) = {}; }
    // For new programs or textures, or after the sky was off.
    void forget() {
        tables = false;
        owed = drawn = 0, galaxy = {};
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
    unsigned owed = 0, part = 0, drawn = 0; // Remaining iterations, the current part, completed strips of the milky way.
    glm::uvec2 galaxy{0};                   // Texels of its picture.
    bool tables = false;
};
} // namespace detail
} // namespace raysynapse::gpu
