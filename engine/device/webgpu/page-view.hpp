// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/page-steps.hpp"
#include "scene-view.hpp"

namespace engine::webgpu {

struct NoEffects {}; // The layers lend nothing.

// passes::scene::DrawsPages, for the layers of `active`. `still` is empty without Quality::movingShadows. `Holes` is that of
// the step, and `Pick` collects the clusters of a turn.
template<class Places, class Looks, class Holes, class Pick>
class PageView : public SceneView<Places, Looks, NoEffects> {
  public:
    using View = SceneView<Places, Looks, NoEffects>;
    struct Pool {
        const Image &active, &still;
        unsigned side;
    };

    PageView(const typename View::Frame& frame, const gpu::passes::SceneDraws& draws, const Pool& images, Places at, Looks of, Holes cut, Pick some)
        : View(frame, draws, std::move(at), std::move(of), {}), encoder(frame.encoder), pool(images), cutouts(std::move(cut)), collect(std::move(some)) {}

    auto holes(const gpu::passes::material::Program& shader, std::span<const unsigned>) const { return cutouts(shader); }
    void pick(unsigned turn) const { collect(turn); }
    void copy(const gpu::passes::pages::Batch& some) const {
        some.copies([&](unsigned slot, bool save) {
            const auto layer = [&](const Image& image) { return wgpu::TexelCopyTextureInfo{.texture = image.texture, .origin = {0, 0, slot}}; };
            const auto from = layer(save ? pool.active : pool.still), to = layer(save ? pool.still : pool.active);
            const wgpu::Extent3D size{pool.side, pool.side, 1};
            encoder.CopyTextureToTexture(&from, &to, &size);
        });
    }

  private:
    const wgpu::CommandEncoder& encoder;
    const Pool pool;
    const Holes cutouts;
    const Pick collect;
};

} // namespace engine::webgpu
