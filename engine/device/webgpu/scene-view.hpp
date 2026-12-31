// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-view.hpp"
#include "draws.hpp"
#include "scene-pass.hpp"
#include "timing.hpp"
#include <optional>

namespace engine::webgpu {

// The images of a place, and group 0 of its programs. A place without colour has depth alone.
struct ScenePlace {
    wgpu::TextureView colour, second, depth;
    wgpu::BindGroup group;
    wgpu::Color clear{0, 0, 0, 0};
    float empty = 1; // What a cleared depth holds.
};

// passes::scene::SceneView. `Places` gives the ScenePlace of an opening, once for each pass. `Looks` gives the programs of a
// run of draws, once for each list. Without `sides` nothing draws.
template<class Places, class Looks>
class SceneView {
  public:
    using Recorder = SceneRecorder;
    using Programs = ScenePass::Chosen;
    struct Frame {
        const ScenePass& scene;
        const wgpu::CommandEncoder& encoder;
    };

    SceneView(const Frame& frame, const gpu::passes::SceneDraws& draws, Places at, Looks of)
        : from(frame), list(draws), places(std::move(at)), looks(std::move(of)) {}

    Recorder& open(const gpu::rhi::Opening& opening) {
        const ScenePlace place = places(opening);
        const auto store = [](bool after) { return after ? wgpu::StoreOp::Store : wgpu::StoreOp::Discard; };
        std::array colours{attachment(place.colour, opening.colour.before), attachment(place.second, opening.colour.before)};
        for (auto& colour : colours)
            colour.clearValue = {0, 0, 0, 0}, colour.storeOp = store(opening.colour.after);
        colours[0].clearValue = place.clear;
        const wgpu::RenderPassDepthStencilAttachment depth{.view = place.depth,
                                                           .depthLoadOp = opening.depth.before ? wgpu::LoadOp::Load : wgpu::LoadOp::Clear,
                                                           .depthStoreOp = store(opening.depth.after),
                                                           .depthClearValue = place.empty};
        pass = beginPass(from.encoder, wgpu::RenderPassDescriptor{.label = opening.label, .colorAttachmentCount = place.colour ? colours.size() : 0,
                                                                  .colorAttachments = colours.data(), .depthStencilAttachment = &depth});
        pass.SetBindGroup(0, place.group);
        if (opening.size.width)
            pass.SetViewport(0, 0, float(opening.size.width), float(opening.size.height), 0, 1);
        sources.emplace(from.scene.sources());
        return recorder.emplace(pass, *sources);
    }
    void close() {
        recorder.reset();
        pass.End();
    }
    Programs* programs(gpu::rhi::Look look, const gpu::passes::material::Program& shader, std::span<const unsigned> run) {
        chosen = looks(look, shader, run);
        return chosen.sides ? &chosen : nullptr;
    }
    void surface(Programs& programs, unsigned material, bool gathered, gpu::rhi::Surface<Recorder>& bound) const {
        from.scene.surfaceOf(programs, material, gathered, bound);
    }
    [[nodiscard]] gpu::passes::SceneDraws draws() const { return list; }

  private:
    const Frame from;
    const gpu::passes::SceneDraws list;
    const Places places;
    const Looks looks;
    wgpu::RenderPassEncoder pass;
    std::optional<DrawSources> sources;
    std::optional<Recorder> recorder;
    Programs chosen{};
};

} // namespace engine::webgpu
