#pragma once
// The thin high clouds of render::OpenSky: ice at the height of airliners, a layer of small lumps or an even veil below
// it, and the trails of aircraft. Each is a layer that light shines through. See docs/open-sky.md.
#include <glm/glm.hpp>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace engine::render {
// A line of ice behind an aircraft. A new one is thin and sharp. It widens and fades with its age.
struct SkyTrail {
    glm::vec2 from{0};  // Where the aircraft is, world X and Z in metres.
    glm::vec2 to{0};    // Where the oldest part of the trail has drifted to by now. The same place draws none.
    float age = 120;    // Seconds since that oldest part was made. [0, 36000].
    float density = .8f; // Optical depth when new. Dry air takes a trail at once: 0. [0, 4].
    bool operator==(const SkyTrail&) const = default;
};

// The default has none. All heights are metres above the sea.
struct SkyHighClouds {
    // Ice, 6 to 13 km up: cirrus.
    float cirrus = 0;               // Share of the sky with trails of falling ice. [0, 1].
    float cirrusHeight = 10000;     // Of its top. [1000, 20000].
    float cirrusThickness = 1600;   // Metres that ice falls before it is gone. [100, 5000].
    float cirrusDensity = 1;        // Optical depth of dense trails. A shadow is still seen through 3. [0, 8].
    float veil = 0;                 // Optical depth of an even sheet of ice, cirrostratus. .3 whitens the sky. [0, 8].
    float crystals = .25f;          // Share of regular crystals. They draw a ring around the sun and, when it is low, its dogs. [0, 1].
    // Droplets, 2 to 8 km up: altocumulus, smaller and higher cirrocumulus.
    float ripples = 0;              // Share of the sky with small lumps. [0, 1].
    float ripplesHeight = 4500;     // Of their tops. [500, 20000].
    float ripplesThickness = 350;   // Metres. [20, 3000].
    float ripplesDensity = 30;      // Optical depth of their middles. 2 for cirrocumulus, 40 for grey bases. [0, 200].
    float ripplesSize = 500;        // Metres from one lump to the next. 180 for cirrocumulus. [50, 5000].
    float rows = .3f;               // 0 cells, 1 long waves. [0, 1].
    float sheet = 0;                // Optical depth of an even grey veil in the same layer, altostratus. The sun shows dimly through 6. [0, 200].
    float droplets = 10;            // Radius in micrometres. Small ones draw wide coloured rings around the sun. [2, 30].
    std::array<SkyTrail, 4> trails{};
    // Changes of these make the maps of the clouds again, over a few frames. Set them where the picture changes anyway.
    float trailLength = 20000;      // Metres over which the wind draws falling ice out. [1000, 40000].
    float tufts = .5f;              // 0 long fibres, 1 thick tufts with short tails. [0, 1].
    float direction = 0;            // Radians from +X toward +Z in which trails stretch away from where ice forms. Usually that of the wind.
    std::uint32_t seed = 0;         // Another sky with the same weather. At most 65535.
    bool operator==(const SkyHighClouds&) const = default;
    [[nodiscard]] bool any() const {
        for (const auto& t : trails)
            if (t.density > 0 && t.from != t.to)
                return true;
        return cirrus * cirrusDensity > 0 || veil > 0 || ripples * ripplesDensity > 0 || sheet > 0;
    }
};

inline void validateSkyHighClouds(const SkyHighClouds& c) {
    const auto check = [](float v, float low, float high, const char* text) {
        if (!(v >= low && v <= high)) // NaN compares false and is refused.
            throw std::invalid_argument(text);
    };
    check(c.cirrus, 0, 1, "SkyHighClouds::cirrus must be in [0, 1]");
    check(c.cirrusHeight, 1000, 20000, "SkyHighClouds::cirrusHeight must be in [1000, 20000] metres");
    check(c.cirrusThickness, 100, 5000, "SkyHighClouds::cirrusThickness must be in [100, 5000] metres");
    check(c.cirrusDensity, 0, 8, "SkyHighClouds::cirrusDensity must be in [0, 8]");
    check(c.veil, 0, 8, "SkyHighClouds::veil must be in [0, 8]");
    check(c.crystals, 0, 1, "SkyHighClouds::crystals must be in [0, 1]");
    check(c.ripples, 0, 1, "SkyHighClouds::ripples must be in [0, 1]");
    check(c.ripplesHeight, 500, 20000, "SkyHighClouds::ripplesHeight must be in [500, 20000] metres");
    check(c.ripplesThickness, 20, 3000, "SkyHighClouds::ripplesThickness must be in [20, 3000] metres");
    check(c.ripplesDensity, 0, 200, "SkyHighClouds::ripplesDensity must be in [0, 200]");
    check(c.ripplesSize, 50, 5000, "SkyHighClouds::ripplesSize must be in [50, 5000] metres");
    check(c.rows, 0, 1, "SkyHighClouds::rows must be in [0, 1]");
    check(c.sheet, 0, 200, "SkyHighClouds::sheet must be in [0, 200]");
    check(c.droplets, 2, 30, "SkyHighClouds::droplets must be in [2, 30] micrometres");
    check(c.trailLength, 1000, 40000, "SkyHighClouds::trailLength must be in [1000, 40000] metres");
    check(c.tufts, 0, 1, "SkyHighClouds::tufts must be in [0, 1]");
    check(c.direction, -1000, 1000, "SkyHighClouds::direction must be radians within 1000");
    if (c.seed > 65535)
        throw std::invalid_argument("SkyHighClouds::seed must be at most 65535");
    if (c.cirrusThickness >= c.cirrusHeight || c.ripplesThickness >= c.ripplesHeight)
        throw std::invalid_argument("SkyHighClouds::cirrusHeight and ripplesHeight must be more than the thickness of their layers");
    for (const auto& t : c.trails) {
        check(std::abs(t.from.x) + std::abs(t.from.y) + std::abs(t.to.x) + std::abs(t.to.y), 0, 1e8f, "SkyTrail::from and to must be finite metres within 100000000");
        check(t.age, 0, 36000, "SkyTrail::age must be in [0, 36000] seconds");
        check(t.density, 0, 4, "SkyTrail::density must be in [0, 4]");
    }
}
} // namespace engine::render
