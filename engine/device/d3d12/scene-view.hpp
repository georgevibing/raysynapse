// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-view.hpp"
#include "display.hpp"
#include "draws.hpp"
#include "geometry.hpp"
#include "pipeline.hpp"
#include "timing.hpp"
#include <optional>

namespace engine::gpu::d3d12 {

// The images of a place. Between the passes the two for colour rest as what pixel shaders read.
struct ScenePlace {
    GpuAddress constants = 0; // Of the view that belongs to it.
    std::array<ID3D12Resource*, 2> images{};
    D3D12_CPU_DESCRIPTOR_HANDLE colour{}, second{}, depth{}; // The second one follows the first in its heap.
    rhi::Extent size{};
    glm::vec4 clear{0};
    float empty = 1; // What a cleared depth holds.
};

// passes::scene::SceneView. The frame lends the rest as functions, each asked once for a pass, a list or a material:
// `Places` gives the ScenePlace of an opening, `Looks` the programs of a run of draws or null, and `Surfaces` fills the
// surface of a material.
template<class Places, class Looks, class Surfaces>
class SceneView {
  public:
    using Recorder = SceneRecorder<>;
    using Programs = const std::array<Pipeline, 2>; // One-sided and two-sided.
    struct Frame {
        List& list;
        const DrawSources& sources;
        SceneBindings<>& bindings;
        const Geometry& geometry;
    };

    SceneView(const Frame& frame, const passes::SceneDraws& draws, Places at, Looks of, Surfaces fill)
        : from(frame), list(draws), places(std::move(at)), looks(std::move(of)), surfaces(std::move(fill)) {}

    Recorder& open(const rhi::Opening& opening) {
        pass.emplace(from.list, opening.label);
        place = places(opening);
        from.bindings.bind(place.constants, from.geometry);
        const auto size = opening.size.width ? opening.size : place.size;
        viewport(from.list, size.width, size.height);
        turn(READS, DRAWS);
        from.list.OMSetRenderTargets(2, &place.colour, TRUE, &place.depth);
        if (!opening.colour.before) {
            constexpr float black[4]{};
            from.list.ClearRenderTargetView(place.colour, &place.clear.x, 0, nullptr);
            from.list.ClearRenderTargetView(place.second, black, 0, nullptr);
        }
        if (!opening.depth.before)
            from.list.ClearDepthStencilView(place.depth, D3D12_CLEAR_FLAG_DEPTH, place.empty, 0, 0, nullptr);
        return recorder.emplace(from.list, from.sources, from.bindings.carried);
    }
    void close() {
        recorder.reset();
        turn(DRAWS, READS);
        pass.reset();
    }
    Programs* programs(rhi::Look look, const passes::material::Program& shader, std::span<const unsigned> run) { return looks(look, shader, run); }
    void surface(Programs& programs, unsigned material, bool gathered, rhi::Surface<Recorder>& bound) const {
        surfaces(programs, material, gathered, bound);
    }
    [[nodiscard]] passes::SceneDraws draws() const { return list; }

  private:
    static constexpr auto READS = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, DRAWS = D3D12_RESOURCE_STATE_RENDER_TARGET;
    void turn(D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
        for (auto* const image : place.images)
            transition(from.list, *image, before, after);
    }
    const Frame from;
    const passes::SceneDraws list;
    const Places places;
    const Looks looks;
    const Surfaces surfaces;
    ScenePlace place;
    std::optional<TimedPass> pass;
    std::optional<Recorder> recorder;
};

} // namespace engine::gpu::d3d12
