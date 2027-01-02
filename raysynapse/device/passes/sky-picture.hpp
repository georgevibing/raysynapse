// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"

namespace raysynapse::gpu::passes::sky {

// Draws an environment map behind the scene, or the plain atmosphere for a camera that needs its motion vectors. One
// triangle on the far plane after the opaque draws. See shaders/sky.slang and docs/sky.md.
template<rhi::EffectDevice Gpu>
class PicturePass {
  public:
    // `source` is a materials::SkyPicture.
    template<class Source>
    void create(Gpu& gpu, const typename Gpu::SceneLayout& scene, const Source& source) {
        const auto texels = std::as_bytes(std::span(source.rgb9e5));
        image = gpu.picture({{source.width, source.height}, rhi::Format::rgb9e5, "Sky picture", source.levels}, {&texels, 1});
        program = gpu.backdrop(scene, {"sky-vs", "sky-ps", "vsSky", "psSky", "Sky picture"}, &image);
        panorama = true;
    }
    // Draws the atmosphere atlas that the scene has bound, so it needs no image. Keeps an environment map.
    void createAtmosphere(Gpu& gpu, const typename Gpu::SceneLayout& scene) {
        if (panorama || atmosphere)
            return;
        program = gpu.backdrop(scene, {"upscale-camera-atmosphere-sky-vs", "upscale-camera-atmosphere-sky-ps", "vsSky", "psSky", "Atmosphere"}, nullptr);
        atmosphere = true;
    }
    [[nodiscard]] bool isPanorama() const { return panorama; }
    [[nodiscard]] bool isAtmosphere() const { return atmosphere; }
    [[nodiscard]] const typename Gpu::Image& texels() const { return image; }
    void draw(typename Gpu::Scene& scene, bool reversed) const { scene.draw(program, reversed); }

  private:
    typename Gpu::Image image;
    typename Gpu::Backdrop program;
    bool panorama = false, atmosphere = false;
};

} // namespace raysynapse::gpu::passes::sky
