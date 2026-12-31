// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-view.hpp"
#include "display.hpp"
#include "draws.hpp"
#include "effects.hpp"
#include "geometry.hpp"
#include "pipeline.hpp"
#include "scene-programs.hpp"
#include "timing.hpp"
#include <optional>
#include <variant>

namespace engine::gpu::d3d12 {

// The images of a place, and the constants of the view that belongs to it.
struct ScenePlace {
    struct Target {
        D3D12_CPU_DESCRIPTOR_HANDLE view{};
        ID3D12Resource* image = nullptr; // Only one that rests in another state than that of a target.
        D3D12_RESOURCE_STATES rests = D3D12_RESOURCE_STATE_RENDER_TARGET;
        bool fresh = false; // For this place alone. It starts with zeros, whatever an opening keeps.
    };
    GpuAddress constants = 0;
    std::array<Target, 4> colours{};
    UINT count = 0; // None for a place that has depth alone.
    D3D12_CPU_DESCRIPTOR_HANDLE depth{};
    rhi::Extent size{}; // None: whoever opens many of one size sets the viewport once.
    float empty = 1; // What a cleared depth holds.
    glm::vec4 clear{0};
};

// passes::scene::SceneView. The frame lends the rest as functions, each asked once for a pass, a list or a material:
// `Places` gives the ScenePlace of an opening, `Looks` the programs of a run of draws or null, and `Surfaces` fills the
// surface of a material. `Lends` is passes::scene::Lends, or nothing for a view without effects.
template<class Places, class Looks, class Surfaces, class Lends = std::monostate>
class SceneView : public Lends {
  public:
    using Recorder = SceneRecorder<>;
    using Programs = ScenePrograms::Chosen;
    struct Frame {
        List& list;
        const DrawSources& sources;
        SceneBindings<>& bindings;
        const Geometry& geometry;
    };

    SceneView(const Frame& frame, const passes::SceneDraws& draws, Places at, Looks of, Surfaces fill, const Lends& lends = {})
        : Lends(lends), from(frame), list(draws), places(std::move(at)), looks(std::move(of)), surfaces(std::move(fill)) {}

    Recorder& open(const rhi::Opening& opening) {
        const bool on = now && rhi::goesOn(*now, opening);
        if (!on)
            close();
        if (!on || std::string_view(now->label) != opening.label) {
            pass.reset(); // Its time ends before the next one starts.
            pass.emplace(from.list, opening.label);
        }
        now = opening;
        if (!on)
            start(places(opening));
        from.bindings.bind(place.constants, from.geometry);
        return drawing.emplace(from.list, from.sources, from.bindings.carried);
    }
    void close() {
        if (!std::exchange(now, {}))
            return;
        drawing.reset();
        turn(true);
        pass.reset();
    }
    Programs* programs(rhi::Look look, const passes::material::Program& shader, std::span<const unsigned> run) {
        return (chosen = looks(look, shader, run)).set ? &chosen : nullptr;
    }
    void surface(Programs& programs, unsigned material, bool gathered, rhi::Surface<Recorder>& bound) const {
        surfaces(programs, material, gathered, bound);
    }
    [[nodiscard]] passes::SceneDraws draws() const { return list; }
    [[nodiscard]] auto recorder() {
        close();
        return typename Lends::Gpu::Recorder(from.list, this->gpu());
    }
    [[nodiscard]] auto scene() const { return typename Lends::Gpu::Scene{from.list, from.sources.object, from.sources.materials}; }

  private:
    void start(const ScenePlace& next) {
        place = next;
        turn(false);
        if (const auto size = now->size.width ? now->size : place.size; size.width)
            viewport(from.list, size.width, size.height);
        std::array<D3D12_CPU_DESCRIPTOR_HANDLE, 4> views{};
        constexpr glm::vec4 zeros{};
        for (UINT i = 0; i < place.count; ++i) {
            views[i] = place.colours[i].view;
            if (!now->colour.before || place.colours[i].fresh)
                from.list.ClearRenderTargetView(views[i], &(i ? zeros : place.clear).x, 0, nullptr);
        }
        if (!now->depth.before)
            from.list.ClearDepthStencilView(place.depth, D3D12_CLEAR_FLAG_DEPTH, place.empty, 0, 0, nullptr);
        from.list.OMSetRenderTargets(place.count, views.data(), FALSE, &place.depth);
    }
    void turn(bool back) {
        constexpr auto DRAWS = D3D12_RESOURCE_STATE_RENDER_TARGET;
        for (const auto& [view, image, rests, fresh] : std::span(place.colours).first(place.count))
            if (image)
                transition(from.list, *image, back ? DRAWS : rests, back ? rests : DRAWS);
    }
    const Frame from;
    const passes::SceneDraws list;
    const Places places;
    const Looks looks;
    const Surfaces surfaces;
    ScenePlace place;
    Programs chosen;
    std::optional<rhi::Opening> now;
    std::optional<TimedPass> pass;
    std::optional<Recorder> drawing;
};

} // namespace engine::gpu::d3d12
