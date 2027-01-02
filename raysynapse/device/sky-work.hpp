#pragma once
// Work of Quality::openSky in one frame of a view, shared by all backends: the atmosphere tables, the light from the
// sky and the clouds. GPU-free, so the portable tests check it. See docs/open-sky.md.

#include "cloud-work.hpp"
#include "open-sky.hpp"
#include <cstring>

namespace raysynapse::gpu::detail {
// Inputs from the backend about the view that it records.
struct SkyWork {
    struct Inputs {
        glm::uvec2 size{0};
        glm::vec2 jitter{0};     // Pixels.
        float gain = 1, dim = 1; // Pre-exposure, Effects::environmentScale.
        glm::vec3 ambient{0};    // Lighting::ambient, which fog and smoke scatter too.
        float fog = 1;           // Fog::ambientScale.
        bool cut = false;
        glm::vec4 depth{0}; // See cloudDepth.
        float held = 0;     // See rainInAir.
        bool many = false;  // The depth of the scene has four samples.
        bool ready = false; // The cloud programs are compiled.
    };
    static constexpr unsigned STEPS = skyTiles + 1;
    SkyTrack track;
    SkyTrack::Step now;
    CloudWork clouds;
    std::array<SkyLightStep, STEPS> light{};
    unsigned tile = skyTile; // Texels along a tile of the atlas.
    unsigned stars = 0;
    float stored = 1;   // Surfaces read the atlas as light times this.
    bool fixed = false;  // The other half of that atlas is supplied by the host, so this stays 1.
    bool burned = false; // The atlas includes a flash.

    [[nodiscard]] bool waits() const { return clouds.coming || clouds.grows; }
    void release(unsigned slot) {
        track.release(slot);
        clouds.release(slot);
    }

    // Light of a flash on drops and haze around the camera, as ambient light.
    [[nodiscard]] glm::vec3 lightning() const {
        const auto& l = clouds.lightning;
        return glm::vec3(l.shares.z, l.shares.w, l.more.x) * l.more.z;
    }
    void plan(unsigned slot, const render::OpenSky& sky, const render::Perspective& camera, const Inputs& in) {
        now = track.step(slot, sky, camera, in.size, in.jitter, in.gain, in.cut, clouds.leaves());
        stars = skyStarCount(now.frame, sky.tier);
        if (fixed)
            stored = 1;
        else if (now.shine.blend)
            stored = now.shine.scale;
        clouds.plan(slot, sky, now.frame, {in.size, in.gain, in.depth, in.held, in.many, in.cut, now.drives, in.ready});
        light = skyLightSteps(now.shine, tile, stored, in.dim, in.ambient + lightning(), in.fog);
        if (clouds.on)
            light.back().tile.w = clouds.over.whole.y, light.back().turns.w = clouds.over.whole.x, light.back().blend.w = clouds.over.whole.z;
        // A flash is added to the sky light, which updates over many frames, and is removed one frame after it ends.
        const auto flash = flashSky(clouds.lightning, glm::vec3(now.frame.eye), stored);
        std::memcpy(light.back().flash.data(), &flash, sizeof(flash));
        if (now.drives) {
            const bool burns = flash.color != glm::vec4(0);
            now.shine.blend |= burns || burned;
            burned = burns;
        }
    }
};
} // namespace raysynapse::gpu::detail
