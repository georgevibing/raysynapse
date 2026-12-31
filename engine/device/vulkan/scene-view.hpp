// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-view.hpp"
#include "draws.hpp"
#include "geometry.hpp"
#include "pass-timing.hpp"
#include "scene-programs.hpp"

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

// passes::scene::SceneView. `Places` gives the ScenePlace of an opening and `Looks` the SceneLook of a look for this view.
// Both are asked once for each pass and list.
template<class Places, class Looks>
class SceneView {
  public:
    using Recorder = SceneRecorder<>;
    using Programs = const SceneLook; // Of every shader. The one of a material is found with its surface.
    struct Frame {
        const Context& context;
        const VkCommandBuffer& commands; // Those of the frame can go on in others.
        PassTimer& timing;
        const DrawSources& sources;
        const Geometry& geometry;
        std::span<const VkDescriptorSet> materials;
    };

    SceneView(const Frame& frame, const passes::SceneDraws& draws, Places at, Looks of)
        : from(frame), list(draws), places(std::move(at)), looks(std::move(of)) {}

    Recorder& open(const rhi::Opening& opening) {
        from.timing.passNamed(opening.label);
        const ScenePlace place = places(opening);
        const VkExtent2D size = opening.size.width ? VkExtent2D{opening.size.width, opening.size.height} : place.size;
        beginPass(from.commands, place.pass, place.frame, size, place.clear, true, place.empty);
        vkCmdBindDescriptorSets(from.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, place.layout, 0, 1, &place.set, 0, nullptr);
        return recorder.emplace(from.context, from.commands, from.sources);
    }
    void close() {
        recorder.reset();
        vkCmdEndRenderPass(from.commands);
    }
    Programs* programs(rhi::Look look, const passes::material::Program&, std::span<const unsigned>) {
        auto& with = asked[std::size_t(look)] = looks(look);
        return with.from->has(look) ? &with : nullptr;
    }
    void surface(Programs& programs, unsigned material, bool gathered, rhi::Surface<Recorder>& bound) const {
        vk::surface(bound, programs, from.geometry, from.materials, material, gathered);
    }
    [[nodiscard]] passes::SceneDraws draws() const { return list; }

  private:
    const Frame from;
    const passes::SceneDraws list;
    const Places places;
    const Looks looks;
    std::array<SceneLook, rhi::looks.size()> asked{};
    std::optional<Recorder> recorder;
};

} // namespace engine::gpu::vk
