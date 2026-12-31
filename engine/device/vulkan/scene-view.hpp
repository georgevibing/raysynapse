// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-view.hpp"
#include "draws.hpp"
#include "geometry.hpp"
#include "material.hpp"
#include "pass-timing.hpp"

namespace engine::gpu::vk {

// What a pass at a place needs. Its programs all have this layout, and `set` is what they read beside a material.
struct ScenePlace {
    VkRenderPass pass{};
    VkFramebuffer frame{};
    VkExtent2D size{};
    VkPipelineLayout layout{};
    VkDescriptorSet set{};
    glm::vec4 clear{0};
    float empty = 1; // What a cleared depth holds.
};

// passes::scene::SceneView. `Places` gives the ScenePlace of an opening and `Looks` the MaterialPass of a look, or null.
// Both are asked once for each pass and list.
template<class Places, class Looks>
class SceneView {
  public:
    using Recorder = SceneRecorder<>;
    using Programs = MaterialPass; // Holds those of every shader and finds the one of a material by itself.
    struct Frame {
        const Context& context;
        const VkCommandBuffer& commands; // Those of the frame can go on in others.
        PassTimer& timing;
        const DrawSources& sources;
        const Geometry& geometry;
        std::span<const VkDescriptorSet> materials;
        bool lobes;
    };

    SceneView(const Frame& frame, const passes::SceneDraws& draws, Places at, Looks of)
        : from(frame), list(draws), places(std::move(at)), looks(std::move(of)) {}

    Recorder& open(const rhi::Opening& opening) {
        from.timing.passNamed(opening.label);
        const ScenePlace place = places(opening);
        const VkExtent2D size = opening.size.width ? VkExtent2D{opening.size.width, opening.size.height} : place.size;
        beginPass(from.commands, place.pass, place.frame, size, place.clear, true, place.empty);
        vkCmdBindDescriptorSets(from.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, layout = place.layout, 0, 1, &place.set, 0, nullptr);
        return recorder.emplace(from.context, from.commands, from.sources);
    }
    void close() {
        recorder.reset();
        vkCmdEndRenderPass(from.commands);
    }
    const Programs* programs(rhi::Look look, const passes::material::Program&, std::span<const unsigned>) { return looks(look); }
    void surface(const Programs& programs, unsigned material, bool, rhi::Surface<Recorder>& bound) const {
        vk::surface(bound, programs, layout, from.geometry, from.materials, material, from.lobes);
    }
    [[nodiscard]] passes::SceneDraws draws() const { return list; }

  private:
    const Frame from;
    const passes::SceneDraws list;
    const Places places;
    const Looks looks;
    VkPipelineLayout layout{};
    std::optional<Recorder> recorder;
};

} // namespace engine::gpu::vk
