// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-view.hpp"
#include "draws.hpp"
#include "effects.hpp"
#include "scene-pass.hpp"
#include "timing.hpp"
#include <optional>
#include <variant>

namespace raysynapse::webgpu {

// Render targets of a place, and group 0 of its programs. A place without colour targets is depth
// only.
struct ScenePlace {
    struct Target {
        wgpu::TextureView view;
        bool fresh = false; // Cleared to zero for this place, independent of the opening's load operation.
    };
    std::array<Target, 4> colours{}; // Used up to the first one without a view.
    wgpu::TextureView depth;
    wgpu::BindGroup group;
    float empty = 1;         // Depth clear value.
    gpu::rhi::Extent part{}; // Viewport size when the images are larger than the view.
    unsigned top = 0;        // First row of `part` when a place lies below another one. See next().
    wgpu::Color clear{0, 0, 0, 0};
};

// passes::scene::SceneView. `Places` returns the ScenePlace of an opening, called once per opening.
// `Looks` returns the programs of a run of draws, called once per list. Nothing is drawn when
// `sides` is null. `Lends` is passes::scene::Lends, or empty for a view without effects.
template<class Places, class Looks, class Lends = std::monostate>
class SceneView : public Lends {
  public:
    using Recorder = SceneRecorder;
    using Programs = ScenePass::Chosen;
    struct Frame {
        const ScenePass& scene;
        const wgpu::CommandEncoder& encoder;
    };

    SceneView(const Frame& frame, const gpu::passes::SceneDraws& draws, Places at, Looks of, const Lends& lends = {})
        : Lends(lends), from(frame), list(draws), places(std::move(at)), looks(std::move(of)) {}

    Recorder& open(const gpu::rhi::Opening& opening) {
        const bool on = now && gpu::rhi::goesOn(*now, opening);
        if (!on)
            close();
        now = opening;
        const ScenePlace place = places(opening);
        if (!on)
            start(place);
        marks.SetBindGroup(0, place.group); // It can change within a pass, and effects bind their own.
        sources.emplace(from.scene.sources());
        return drawing.emplace(marks, *sources);
    }
    void close() {
        if (!std::exchange(now, {}))
            return;
        drawing.reset();
        marks.End();
    }
    // passes::scene::JoinsPlaces. This place shares the images of the open one.
    Recorder& next(gpu::rhi::Place place) {
        now->place = place;
        const ScenePlace below = places(*now);
        marks.SetBindGroup(0, below.group);
        marks.SetViewport(0, float(below.top), float(below.part.width), float(below.part.height), 0, 1);
        return drawing.emplace(marks, *sources);
    }
    // Index buffer for the following draws of this place.
    void triangles(const wgpu::Buffer& next) { sources->triangles = &next; }
    // For draws in the open pass that do not use the recorder.
    [[nodiscard]] const wgpu::RenderPassEncoder& pass() const { return marks; }
    Programs* programs(gpu::rhi::Look look, const gpu::passes::material::Program& shader, std::span<const unsigned> run) {
        chosen = looks(look, shader, run);
        return chosen.sides ? &chosen : nullptr;
    }
    void surface(Programs& programs, unsigned material, bool gathered, gpu::rhi::Surface<Recorder>& bound) const {
        from.scene.surfaceOf(programs, material, gathered, bound);
    }
    [[nodiscard]] gpu::passes::SceneDraws draws() const { return list; }
    [[nodiscard]] auto recorder() {
        close();
        return typename Lends::Gpu::Recorder(from.encoder);
    }
    [[nodiscard]] auto scene() const { return typename Lends::Gpu::Scene{marks}; }

  private:
    void start(const ScenePlace& place) {
        const auto store = [](bool after) { return after ? wgpu::StoreOp::Store : wgpu::StoreOp::Discard; };
        std::array<wgpu::RenderPassColorAttachment, 4> colours;
        std::size_t count = 0;
        for (const auto& [view, fresh] : place.colours) {
            if (!view)
                break;
            colours[count] = attachment(view, now->colour.before && !fresh);
            colours[count++].storeOp = store(now->colour.after);
        }
        colours[0].clearValue = place.clear;
        const wgpu::RenderPassDepthStencilAttachment depth{.view = place.depth,
                                                           .depthLoadOp = now->depth.before ? wgpu::LoadOp::Load : wgpu::LoadOp::Clear,
                                                           .depthStoreOp = store(now->depth.after),
                                                           .depthClearValue = place.empty};
        marks = beginPass(from.encoder, wgpu::RenderPassDescriptor{.label = now->label, .colorAttachmentCount = count,
                                                                   .colorAttachments = colours.data(), .depthStencilAttachment = &depth});
        if (const auto size = now->size.width ? now->size : place.part; size.width)
            marks.SetViewport(0, 0, float(size.width), float(size.height), 0, 1);
    }
    const Frame from;
    const gpu::passes::SceneDraws list;
    const Places places;
    const Looks looks;
    std::optional<gpu::rhi::Opening> now;
    wgpu::RenderPassEncoder marks;
    std::optional<DrawSources> sources;
    std::optional<Recorder> drawing;
    Programs chosen{};
};

} // namespace raysynapse::webgpu
