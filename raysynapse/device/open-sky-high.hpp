#pragma once
// The device side of render::SkyHighClouds: the constants of the open-sky-high shaders, the sizes of their maps and which
// part of which map is due. GPU-free, so the portable tests check them. See docs/open-sky.md.
//
// The maps are generated once and then only read: fibres, cells and wide persist. seed, hair and strands are needed
// until the fibres are complete and can then be released. All steps together take some 20 ms on an integrated GPU, so
// spread them over eight frames. A sky without high clouds needs none of this.
#include "../render/open-sky.hpp"
#include "../render/sky-optics.hpp"
#include "open-sky.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace raysynapse::gpu::detail {
inline constexpr double highWide = 384; // Period in kilometres of all maps, as HIGH_WIDE.
// Constants for one view and frame, as open-sky-high.slang lays them out.
struct HighFrame {
    glm::vec4 ice, iceLook, iceWind;
    glm::vec4 middle, middleLook, middleWind;
    glm::vec4 change;
    glm::vec4 sheetsX, sheetsZ;
    glm::vec4 body, power;
    std::array<glm::vec4, 8> lines;
    glm::vec4 bake; // For a step that generates a map see highStep. For the image of a view x is highPart().
};
static_assert(sizeof(HighFrame) == 320);
// View pixels covered by one pixel of the high cloud image, along each axis.
[[nodiscard]] constexpr unsigned highPart(render::SkyTier tier) { return tier == render::SkyTier::low ? 4 : 2; }

[[nodiscard]] inline HighFrame highFrame(const render::OpenSky& s, const SkyFrame& sky) {
    const auto& c = s.highClouds;
    HighFrame f{};
    f.bake.x = float(highPart(s.tier));
    const auto km = [](float metres) { return metres / 1000; };
    const glm::dvec2 along{std::cos(double(c.direction)), std::sin(double(c.direction))}, drift = glm::dvec2(s.driftX, s.driftZ) / 1000.;
    // Wind speed grows with height, and its direction veers clockwise seen from above.
    const auto carried = [&](double share, double degrees) {
        const double a = glm::radians(degrees), x = share * std::cos(a), z = share * std::sin(a);
        const glm::dvec2 v{x * drift.x - z * drift.y, z * drift.x + x * drift.y};
        return glm::vec2(v - highWide * glm::floor(v / highWide));
    };
    f.ice = {km(c.cirrusHeight), km(c.cirrusThickness), c.cirrusDensity, c.cirrus};
    f.iceLook = {km(c.trailLength), c.tufts, c.crystals, c.veil};
    f.iceWind = {carried(1.9, 14), glm::vec2(along)};
    f.middle = {km(c.ripplesHeight), km(c.ripplesThickness), c.ripplesDensity, c.ripples};
    f.middleLook = {km(c.ripplesSize), c.rows, c.droplets, c.sheet};
    f.middleWind = {carried(1.35, 7), glm::vec2(along)};
    f.change = {carried(.2, 150), carried(.25, -70)};
    // The four ice layers move along their trails and back by up to a kilometre, each with its own period.
    for (int i = 0; i < 4; ++i) {
        const double slide = .9 * (std::sin(s.time / (420 + 90 * i) + 1.7 * i) - std::sin(1.7 * i));
        const double side = .16 * (std::sin(s.time / (530 + 70 * i) + 2.3 * i) - std::sin(2.3 * i));
        f.sheetsX[i] = float(slide * along.x - side * along.y);
        f.sheetsZ[i] = float(slide * along.y + side * along.x);
    }
    // The sun lights ice at 10 km altitude, as seen from below, until it is 7 degrees under the horizon.
    const bool sun = sky.sun.y > -.122f || !(sky.moonLight.y > 0);
    const glm::vec3 body(sun ? sky.sun : sky.moon);
    f.body = {body, sun ? 1.f : 0.f};
    const double height = std::asin(std::clamp(double(body.y), -1., 1.)) / render::detail::optics::rad;
    f.power = {glm::vec3(sun ? sky.sunLight : sky.moonLight), float(render::sunDogAzimuth(height))};
    for (std::size_t i = 0; i < c.trails.size(); ++i) {
        const auto& t = c.trails[i];
        if (!(t.density > 0) || t.from == t.to)
            continue;
        // Turbulence and wind shear widen the trail by diffusion. Its ice spreads over the new width and grows a
        // little.
        constexpr float fresh = 30;
        const float half = std::sqrt(fresh * fresh + 40 * t.age);
        f.lines[2 * i] = glm::vec4(t.from, t.to) / 1000.f;
        f.lines[2 * i + 1] = {km(fresh), km(half), t.density, t.density * std::pow(fresh / half, .6f)};
    }
    return f;
}

// ---------------------------------------------------------------------------
// Maps

enum class HighMap : std::uint8_t { seed, hair, strands, fibres, cells, wide };
inline constexpr std::size_t highMaps = 6;
struct HighSize {
    unsigned size = 0, levels = 1;
    [[nodiscard]] std::uint64_t bytes() const { // Four bytes a texel.
        std::uint64_t sum = 0;
        for (unsigned l = 0; l < levels; ++l)
            sum += 4ull * (size >> l) * (size >> l);
        return sum;
    }
};
[[nodiscard]] constexpr bool highLasts(HighMap m) { return m >= HighMap::fibres; }
// 12.6 MB persistent and 14 MB during generation on medium and high, a quarter of that on low.
[[nodiscard]] constexpr HighSize highSize(HighMap m, render::SkyTier tier) {
    const unsigned part = tier == render::SkyTier::low ? 2 : 1;
    switch (m) {
    case HighMap::hair:
    case HighMap::strands: return {1024 / part, 1};
    case HighMap::wide: return {512 / part, 7};
    default: return {1024 / part, 7};
    }
}
inline constexpr glm::uvec2 highAirSize{64, 320};                                        // rgba16f, dispatch {8, 5, 2} each view.
// rgba16f, each view.
[[nodiscard]] constexpr glm::uvec2 highPictureSize(glm::uvec2 view, render::SkyTier tier) {
    return (view + highPart(tier) - 1u) / highPart(tier);
}

// One dispatch that generates a part of a map, 8 x 8 texels a group. Level 0 comes from the program of the map, and any
// other from csHighMips, which reads the level before. Steps of one map do not depend on each other within a level.
struct HighStep {
    HighMap map{};
    unsigned level = 0, x = 0, y = 0, size = 0; // Texels of that level.
    [[nodiscard]] unsigned groups() const { return (size + 7) / 8; }
};
[[nodiscard]] inline std::vector<HighStep> highSteps(render::SkyTier tier) {
    std::vector<HighStep> steps;
    for (std::size_t m = 0; m < highMaps; ++m) {
        const auto map = HighMap(m);
        const auto [size, levels] = highSize(map, tier);
        const unsigned part = std::min(size, 256u);
        for (unsigned y = 0; y < size; y += part)
            for (unsigned x = 0; x < size; x += part)
                steps.push_back({map, 0, x, y, part});
        for (unsigned l = 1; l < levels; ++l)
            steps.push_back({map, l, 0, 0, size >> l});
    }
    return steps;
}
[[nodiscard]] inline HighFrame highStep(HighFrame f, const HighStep& step, std::uint32_t seed) {
    f.bake = {float(step.x), float(step.y), float(step.size), float(seed)};
    return f;
}

// Schedules the steps that generate the maps. One instance per device.
struct HighBake {
    std::vector<HighStep> steps;
    std::size_t next = 0;
    float length = -1, tufts = 0, direction = 0;
    std::uint32_t seed = 0;
    render::SkyTier tier = render::SkyTier::off;

    // Steps to run in this frame, in this order. `whole`: all remaining steps at once, for a cut.
    [[nodiscard]] std::span<const HighStep> due(const render::OpenSky& s, bool whole = false) {
        const auto& c = s.highClouds;
        if (!s.enabled() || !c.any())
            return {};
        if (c.trailLength != length || c.tufts != tufts || c.direction != direction || c.seed != seed || s.tier != tier) {
            // Levels medium and high share their maps.
            if (steps.empty() || highSize(HighMap::fibres, s.tier).size != highSize(HighMap::fibres, tier).size)
                steps = highSteps(s.tier);
            if (c.trailLength != length || c.tufts != tufts || c.direction != direction || c.seed != seed ||
                highSize(HighMap::fibres, s.tier).size != highSize(HighMap::fibres, tier).size)
                next = 0;
            length = c.trailLength, tufts = c.tufts, direction = c.direction, seed = c.seed, tier = s.tier;
        }
        const std::size_t from = next, count = whole ? steps.size() : (steps.size() + 7) / 8;
        next = std::min(steps.size(), next + count);
        return std::span(steps).subspan(from, next - from);
    }
    // Until then csHigh must not run and the sky has no high clouds. Reported by openSkyState().
    [[nodiscard]] bool ready() const { return !steps.empty() && next == steps.size(); }
    // The working maps can be released once this is false.
    [[nodiscard]] bool working() const { return !steps.empty() && next < steps.size(); }
};

// Bytes for rgba16f, 512 x 5, from render::skyOptics. Rows as they are in memory.
[[nodiscard]] inline render::SkyOptics highOptics() {
    glm::dmat3 rows(1);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            rows[c][r] = render::detail::skyRows[std::size_t(r)][c];
    return render::skyOptics(rows);
}
} // namespace raysynapse::gpu::detail
