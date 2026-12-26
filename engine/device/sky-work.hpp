#pragma once
// What Quality::openSky does in one frame of a view, the same on both devices: the tables of the air, the light that the
// sky gives and the clouds. GPU-free, so the portable tests check it. See docs/open-sky.md.

#include "cloud-work.hpp"
#include "open-sky.hpp"

namespace engine::gpu::detail {
// What the pass of a backend knows about the view that it records.
struct SkyWork {
    struct Inputs {
        glm::uvec2 size{0};
        glm::vec2 jitter{0};     // Pixels.
        float gain = 1, dim = 1; // Pre-exposure, Effects::environmentScale.
        glm::vec3 ambient{0};    // Lighting::ambient, which fog and smoke scatter too.
        float fog = 1;           // Fog::ambientScale.
        bool cut = false;
        glm::vec4 depth{0}; // See cloudDepth.
        bool many = false;  // The depth of the scene has four samples.
        bool ready = false; // The programs of the clouds are there.
    };
    static constexpr unsigned STEPS = skyTiles + 1;
    SkyTrack track;
    SkyTrack::Step now;
    CloudWork clouds;
    std::array<SkyLightStep, STEPS> light{};
    unsigned tile = skyTile; // Texels along a tile of the atlas.
    unsigned stars = 0;
    float stored = 1;   // The atlas that surfaces read holds light times this.
    bool fixed = false; // The other half of that atlas came from the game, so it stays 1.

    void plan(unsigned slot, const render::OpenSky& sky, const render::Perspective& camera, const Inputs& in) {
        now = track.step(slot, sky, camera, in.size, in.jitter, in.gain, in.cut);
        stars = skyStarCount(now.frame, sky.tier);
        if (fixed)
            stored = 1;
        else if (now.shine.blend)
            stored = now.shine.scale;
        light = skyLightSteps(now.shine, tile, stored, in.dim, in.ambient, in.fog);
        clouds.plan(slot, sky, now.frame, {in.size, in.gain, in.depth, in.many, in.cut, now.drives, in.ready});
        light.back().tile.w = clouds.inWhole;
    }
};
} // namespace engine::gpu::detail
