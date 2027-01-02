// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-view.hpp"
#include "draws.hpp"
#include "effects.hpp"
#include "geometry.hpp"
#include "pass-timing.hpp"
#include "scene-programs.hpp"
#include <variant>

namespace raysynapse::gpu::vk {

// Render pass, attachments and bindings of a place. All of its programs share the layout. `set` is set 0.
struct ScenePlace {
    VkRenderPass pass{};
    VkFramebuffer frame{};
    VkExtent2D size{};
    VkPipelineLayout layout{};
    VkDescriptorSet set{};
    uint32_t colours = 2; // Number of colour attachments, which precede the depth attachment.
    float empty = 1;      // Depth clear value.
    VkExtent2D part{};    // Drawn area, if smaller than the attachments.
    glm::vec4 clear{0};
};

// Recording state of a view. `materials` contains set 1 of each material.
struct SceneFrame {
    const Context& context;
    const VkCommandBuffer& commands; // A reference, because the frame can continue in another command buffer.
    PassTimer& timing;
    const DrawSources& sources;
    const Geometry& geometry;
    std::span<const VkDescriptorSet> materials;
};

// passes::scene::SceneView. `Places` returns the ScenePlace of an opening, and `Looks` the SceneLook of a look for this
// view. A look can use the programs of another one: with dynamic depth write, rhi::Look::behind uses those of `whole`.
// Both are called once per pass and list. `Lends` is passes::scene::Lends, or nothing for a view without effects.
template<class Places, class Looks, class Lends = std::monostate>
class SceneView : public Lends {
  public:
    using Recorder = SceneRecorder<>;
    using Programs = const SceneLook; // Covers all shaders. A surface selects the program of its material.

    SceneView(const SceneFrame& frame, const passes::SceneDraws& draws, Places at, Looks of, const Lends& lends = {})
        : Lends(lends), from(frame), list(draws), places(std::move(at)), looks(std::move(of)) {}

    Recorder& open(const rhi::Opening& opening) {
        const bool on = now && rhi::goesOn(*now, opening);
        if (!on)
            close();
        if (!on || std::string_view(now->label) != opening.label)
            from.timing.passNamed(opening.label);
        now = opening;
        if (!on) {
            place = places(opening);
            const auto part = opening.size.width ? VkExtent2D{opening.size.width, opening.size.height} : place.part.width ? place.part : place.size;
            std::array<VkClearValue, 5> clears{};
            clears[0].color = {{place.clear.x, place.clear.y, place.clear.z, place.clear.w}};
            clears.at(place.colours).depthStencil = {place.empty, 0};
            beginPass(from.commands, place.pass, place.frame, place.size, std::span(clears).first(place.colours + 1), part);
        }
        vkCmdBindDescriptorSets(from.commands, VK_PIPELINE_BIND_POINT_GRAPHICS, place.layout, 0, 1, &place.set, 0, nullptr);
        return drawing.emplace(from.context, from.commands, from.sources);
    }
    void close() {
        if (!std::exchange(now, {}))
            return;
        drawing.reset();
        vkCmdEndRenderPass(from.commands);
    }
    // A run contains draws of every shader, so the result depends only on the look. A draw without a program throws. This
    // does not occur: each shader has a program for every look that the quality settings enable, except the depth look of
    // shaders that read the scene behind a surface. Those draws are deferred until the scene copy exists, and a view
    // without a copy has no depth prepass.
    Programs* programs(rhi::Look look, const passes::material::Program&, std::span<const unsigned>) {
        auto& with = asked[std::size_t(look)] = looks(look);
        if (!with.from->has(with.look))
            return nullptr;
        with.stock = with.from->stock(with.look, with.version);
        return &with;
    }
    void surface(Programs& programs, unsigned material, bool gathered, rhi::Surface<Recorder>& bound) const {
        vk::surface(bound, programs, from.geometry, from.materials, material, gathered);
    }
    [[nodiscard]] passes::SceneDraws draws() const { return list; }
    [[nodiscard]] auto recorder() {
        close();
        return typename Lends::Gpu::Recorder(from.commands, &from.timing);
    }
    [[nodiscard]] auto scene() const { return typename Lends::Gpu::Scene{from.commands}; }

  private:
    const SceneFrame from;
    const passes::SceneDraws list;
    const Places places;
    const Looks looks;
    std::array<SceneLook, rhi::looks.size()> asked{};
    ScenePlace place;
    std::optional<rhi::Opening> now;
    std::optional<Recorder> drawing;
};

} // namespace raysynapse::gpu::vk
