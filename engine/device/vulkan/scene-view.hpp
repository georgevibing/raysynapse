// SPDX-License-Identifier: MIT
#pragma once

#include "../passes/scene-view.hpp"
#include "draws.hpp"
#include "effects.hpp"
#include "geometry.hpp"
#include "pass-timing.hpp"
#include "scene-programs.hpp"
#include <variant>

namespace engine::gpu::vk {

// What a pass at a place needs. Its programs all have this layout, and `set` is what they read beside a material.
struct ScenePlace {
    VkRenderPass pass{};
    VkFramebuffer frame{};
    VkExtent2D size{};
    VkPipelineLayout layout{};
    VkDescriptorSet set{};
    uint32_t colours = 2; // Before the depth, among the attachments of the pass.
    float empty = 1;      // What a cleared depth holds.
    VkExtent2D part{};    // What draws cover of a size that is not used up.
    glm::vec4 clear{0};
};

// What a view of the scene records with. `materials` are the tables of the maps.
struct SceneFrame {
    const Context& context;
    const VkCommandBuffer& commands; // Those of the frame can go on in others.
    PassTimer& timing;
    const DrawSources& sources;
    const Geometry& geometry;
    std::span<const VkDescriptorSet> materials;
};

// passes::scene::SceneView. `Places` gives the ScenePlace of an opening and `Looks` the SceneLook of a look for this view.
// It can draw with the programs of another look. An own depth write lets rhi::Look::behind use those of `whole`.
// Both are asked once for each pass and list. `Lends` is passes::scene::Lends, or nothing for a view without effects.
template<class Places, class Looks, class Lends = std::monostate>
class SceneView : public Lends {
  public:
    using Recorder = SceneRecorder<>;
    using Programs = const SceneLook; // Of every shader. A material with a program of its own finds it with its surface.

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
    // A run holds draws of every shader, so this answers for the look alone, and a draw without its program throws. No draw
    // gets there: each shader has the looks that its quality allows, but for the depth of one that sees the scene behind it.
    // That one waits for the copy of the scene, and a view without the copy draws no depth first.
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

} // namespace engine::gpu::vk
