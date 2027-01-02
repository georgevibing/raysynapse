// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/page-steps.hpp"
#include "scene-view.hpp"
#include <vector>

namespace raysynapse::gpu::d3d12 {

// passes::scene::DrawsPages. The frame sets the viewport of a layer and transitions all layers to DEPTH_WRITE before the
// step, and back after it. `Holes` is the type of the step, and `Pick` selects the clusters of a turn.
template<class Places, class Looks, class Surfaces, class Holes, class Pick>
class PageView : public SceneView<Places, Looks, Surfaces> {
  public:
    using View = SceneView<Places, Looks, Surfaces>;
    struct Pool {
        ID3D12Resource *active, *still; // `still` rests in COPY_SOURCE and can be null.
        std::vector<D3D12_RESOURCE_BARRIER>& barriers; // Scratch storage, reused between frames.
    };

    PageView(const typename View::Frame& frame, const passes::SceneDraws& draws, const Pool& images, Places at, Looks of, Surfaces fill, Holes cut, Pick some)
        : View(frame, draws, std::move(at), std::move(of), std::move(fill)), commands(frame.list), pool(images), cutouts(std::move(cut)),
          collect(std::move(some)) {}

    auto holes(const passes::material::Program& shader, std::span<const unsigned> run) const { return cutouts(shader, run); }
    void pick(unsigned turn) const { collect(turn); }

    // The barriers of all copies go in one call.
    void copy(const passes::pages::Batch& some) const {
        if (!turn(some, false))
            return;
        some.copies([&](unsigned slot, bool save) {
            const auto layer = [&](ID3D12Resource* pages) {
                D3D12_TEXTURE_COPY_LOCATION at{};
                at.pResource = pages;
                at.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                at.SubresourceIndex = slot;
                return at;
            };
            const auto source = layer(save ? pool.active : pool.still), to = layer(save ? pool.still : pool.active);
            commands.CopyTextureRegion(&to, 0, 0, 0, &source, nullptr);
        });
        turn(some, true);
    }

  private:
    bool turn(const passes::pages::Batch& some, bool back) const {
        constexpr auto DRAWN = D3D12_RESOURCE_STATE_DEPTH_WRITE, FROM = D3D12_RESOURCE_STATE_COPY_SOURCE, INTO = D3D12_RESOURCE_STATE_COPY_DEST;
        pool.barriers.clear();
        const auto add = [&](ID3D12Resource* resource, UINT layer, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Transition = {resource, layer, back ? after : before, back ? before : after};
            pool.barriers.push_back(barrier);
        };
        some.copies([&](unsigned layer, bool save) {
            add(pool.active, layer, DRAWN, save ? FROM : INTO);
            if (save)
                add(pool.still, layer, FROM, INTO);
        });
        if (!pool.barriers.empty())
            commands.ResourceBarrier(UINT(pool.barriers.size()), pool.barriers.data());
        return !pool.barriers.empty();
    }
    List& commands;
    const Pool pool;
    const Holes cutouts;
    const Pick collect;
};

} // namespace raysynapse::gpu::d3d12
