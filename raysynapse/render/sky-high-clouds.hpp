#pragma once
// High clouds of render::OpenSky: cirrus, altocumulus or altostratus, and contrails. Each is a thin translucent layer.
// See docs/open-sky.md.
#include <glm/glm.hpp>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace raysynapse::render {
// A contrail. Thin and sharp when new, wider and fainter with age.
struct SkyTrail {
    glm::vec2 from{0};  // Position of the aircraft, world X and Z in metres.
    glm::vec2 to{0};    // Current position of the oldest part of the trail. Equal to `from`: no trail.
    float age = 120;    // Age of the oldest part, s. [0, 36000].
    float density = .8f; // Optical depth when new. 0 in dry air, where trails evaporate at once. [0, 4].
    bool operator==(const SkyTrail&) const = default;
};

// None by default. All heights are in metres above sea level.
struct SkyHighClouds {
    // Ice clouds at 6 to 13 km: cirrus.
    float cirrus = 0;               // Fraction of the sky with cirrus. [0, 1].
    float cirrusHeight = 10000;     // Height of its top. [1000, 20000].
    float cirrusThickness = 1600;   // Fall distance of the ice before it sublimates, metres. [100, 5000].
    float cirrusDensity = 1;        // Optical depth of dense fibres. Shadows remain visible through 3. [0, 8].
    float veil = 0;                 // Optical depth of a uniform ice layer, cirrostratus. .3 whitens the sky. [0, 8].
    float crystals = .25f;          // Fraction of regular crystals, which produce the halo and, at low sun, sun dogs. [0, 1].
    // Droplet clouds at 2 to 8 km: altocumulus, and smaller, higher cirrocumulus.
    float ripples = 0;              // Fraction of the sky with cloudlets. [0, 1].
    float ripplesHeight = 4500;     // Height of their tops. [500, 20000].
    float ripplesThickness = 350;   // Metres. [20, 3000].
    float ripplesDensity = 30;      // Optical depth at their centres. 2 for cirrocumulus, 40 for dark bases. [0, 200].
    float ripplesSize = 500;        // Spacing of the cloudlets, metres. 180 for cirrocumulus. [50, 5000].
    float rows = .3f;               // Pattern: 0 cells, 1 long waves. [0, 1].
    float sheet = 0;                // Optical depth of a uniform grey layer at the same height, altostratus. The sun is dimly visible through 6. [0, 200].
    float droplets = 10;            // Droplet radius in micrometres. Smaller droplets give wider coronas. [2, 30].
    std::array<SkyTrail, 4> trails{};
    // Changing these rebuilds the cloud maps over several frames. Change them at a cut or while the clouds are hidden.
    float trailLength = 20000;      // Length of the wind-sheared fall streaks, metres. [1000, 40000].
    float tufts = .5f;              // 0 long fibres, 1 dense tufts with short streaks. [0, 1].
    float direction = 0;            // Direction of the streaks away from the generating cells, radians from +X toward +Z. Usually downwind.
    std::uint32_t seed = 0;         // Selects another pattern with the same statistics. At most 65535.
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
        if (!(v >= low && v <= high)) // Also rejects NaN.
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
} // namespace raysynapse::render
