// SPDX-License-Identifier: MIT
#pragma once

#include "../page-frame.hpp"
#include "../passes/page-steps.hpp"
#include "draws.hpp"
#include "geometry.hpp"
#include "pipeline.hpp"
#include "scene-programs.hpp"
#include "timing.hpp"
#include <optional>
#include <vector>

namespace engine::gpu::d3d12 {

// passes::scene::DrawsPages. The frame sets the size of a layer and turns all of them to depth before the step, and back
// after it. `Looks` gives the programs of a run of draws, `Surfaces` fills the surface of a material, `Holes` is that of the
// step, and `Pick` collects the clusters of a turn.
template<class Looks, class Surfaces, class Holes, class Pick>
class PageView {
  public:
    using Recorder = SceneRecorder<>;
    using Programs = ScenePrograms::Chosen;
    struct Frame {
        List& list;
        const DrawSources& sources;
        SceneBindings<>& bindings;
        const Geometry& geometry;
        ID3D12Resource *active, *still; // What the second one holds waits to be copied from. It can be missing.
        const Descriptors& depths;      // The layers stand from `first` on.
        UINT first;
        GpuAddress constants;           // Of the first change.
        std::vector<D3D12_RESOURCE_BARRIER>& barriers; // Memory, kept from frame to frame.
    };

    PageView(const Frame& frame, const passes::SceneDraws& draws, Looks of, Surfaces fill, Holes cut, Pick some)
        : from(frame), list(draws), looks(std::move(of)), surfaces(std::move(fill)), cutouts(std::move(cut)), collect(std::move(some)) {}

    Recorder& open(const rhi::Opening& opening) {
        pass.emplace(from.list, opening.label);
        const auto layer = from.depths.cpu(from.first + opening.layer);
        from.list.OMSetRenderTargets(0, nullptr, FALSE, &layer);
        if (!opening.depth.before)
            from.list.ClearDepthStencilView(layer, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
        from.bindings.bind(from.constants + opening.change * sizeof(gpu::detail::PageFrame), from.geometry);
        return recorder.emplace(from.list, from.sources, from.bindings.carried);
    }
    void close() {
        recorder.reset();
        pass.reset();
    }
    Programs* programs(rhi::Look look, const passes::material::Program& shader, std::span<const unsigned>) {
        return (chosen = looks(look, shader)).set ? &chosen : nullptr;
    }
    void surface(Programs& programs, unsigned material, bool gathered, rhi::Surface<Recorder>& bound) const {
        surfaces(programs, material, gathered, bound);
    }
    [[nodiscard]] passes::SceneDraws draws() const { return list; }
    auto holes(const passes::material::Program& shader, std::span<const unsigned> run) { return cutouts(shader, run); }
    void pick(unsigned turn) { collect(turn); }

    // The barriers of all copies go in one call.
    void copy(const passes::pages::Batch& some) {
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
            const auto source = layer(save ? from.active : from.still), to = layer(save ? from.still : from.active);
            from.list.CopyTextureRegion(&to, 0, 0, 0, &source, nullptr);
        });
        turn(some, true);
    }

  private:
    bool turn(const passes::pages::Batch& some, bool back) {
        constexpr auto DRAWN = D3D12_RESOURCE_STATE_DEPTH_WRITE, FROM = D3D12_RESOURCE_STATE_COPY_SOURCE, INTO = D3D12_RESOURCE_STATE_COPY_DEST;
        from.barriers.clear();
        const auto add = [&](ID3D12Resource* resource, UINT layer, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Transition = {resource, layer, back ? after : before, back ? before : after};
            from.barriers.push_back(barrier);
        };
        some.copies([&](unsigned layer, bool save) {
            add(from.active, layer, DRAWN, save ? FROM : INTO);
            if (save)
                add(from.still, layer, FROM, INTO);
        });
        if (!from.barriers.empty())
            from.list.ResourceBarrier(UINT(from.barriers.size()), from.barriers.data());
        return !from.barriers.empty();
    }
    const Frame from;
    const passes::SceneDraws list;
    Looks looks;
    Surfaces surfaces;
    Holes cutouts;
    Pick collect;
    Programs chosen;
    std::optional<TimedPass> pass;
    std::optional<Recorder> recorder;
};

} // namespace engine::gpu::d3d12
