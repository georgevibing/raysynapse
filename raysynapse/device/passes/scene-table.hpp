// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include <array>
#include <cstdint>
#include <initializer_list>
#include <string_view>

// The resources that scene programs read in addition to the maps of a material, and their bindings. The numbers and
// registers match the shaders. All backends create their layouts from this list and bind by these names.
namespace raysynapse::gpu::passes::scene {

// Named as in the shaders.
enum class Reads : std::uint8_t {
    frame, instances, wrap,
    normalDepth, radianceMap,                              // The reflective shadow map, see sun() in scene-steps.hpp.
    lightSet, irradianceAtlas,
    shadowTable, shadowAtlas, shadowCompare, shadowNearest,
    atmosphereAtlas,
    fogVolume,                                             // The air volume of the view, or an empty header.
    occlusionField,
    reflectionImage,                                       // Glass samples the image of the last frame from it.
    sceneColour,
    reflectedMotion                                        // A shader that reads the scene behind its surface gets its depth from it.
};

// Pipeline features that a resource depends on.
struct Needs {
    static constexpr unsigned raster = 1; // The camera does not trace rays.
    static constexpr unsigned lit = 2;    // Quality::photometric.
    static constexpr unsigned pages = 4;  // Quality::shadowPages.
    static constexpr unsigned atmosphere = 8;
    static constexpr unsigned air = 16;   // Lit raster without `atmosphere`.
    static constexpr unsigned field = 32; // Quality::ambientOcclusion. The programs with lobes always declare it.
    static constexpr unsigned copy = 64;  // Quality::lobes, or a host shader that reads the scene behind it.
};

struct Row {
    Reads reads;
    std::string_view name;
    unsigned needs;
    rhi::Slot slot;
    bool corners = false; // Visible to the vertex stage as well.
};
inline constexpr std::array rows{
    Row{Reads::frame, "frame", 0, {.number = 0, .access = rhi::BindingAccess::uniform, .place = 0, .block = true}, true},
    Row{Reads::instances, "instances", 0, {.number = 1, .access = rhi::BindingAccess::storageRead, .place = 0}, true},
    Row{Reads::wrap, "wrap", 0, {.number = 2, .access = rhi::BindingAccess::sampler, .place = 0, .repeats = true}},
    Row{Reads::normalDepth, "normalDepth", Needs::raster, {.number = 3, .access = rhi::BindingAccess::sample, .place = 4}},
    Row{Reads::radianceMap, "radianceMap", Needs::raster, {.number = 4, .access = rhi::BindingAccess::sample, .place = 5}},
    Row{Reads::lightSet, "lightSet", Needs::lit, {.number = 5, .access = rhi::BindingAccess::storageRead, .place = 0, .space = 1}},
    Row{Reads::irradianceAtlas, "irradianceAtlas", Needs::lit, {.number = 6, .access = rhi::BindingAccess::sample, .place = 1, .space = 1}},
    Row{Reads::shadowTable, "shadowTable", Needs::pages, {.number = 7, .access = rhi::BindingAccess::storageRead, .place = 2, .space = 1}},
    Row{Reads::shadowAtlas, "shadowAtlas", Needs::pages,
        {.number = 8, .access = rhi::BindingAccess::sample, .place = 3, .texel = rhi::Texel::depth, .shape = rhi::Shape::layers, .space = 1}},
    Row{Reads::shadowCompare, "shadowCompare", Needs::pages, {.number = 9, .access = rhi::BindingAccess::sampler, .place = 1, .compare = true}},
    Row{Reads::shadowNearest, "shadowNearest", Needs::pages,
        {.number = 10, .access = rhi::BindingAccess::sampler, .place = 2, .filter = rhi::Filter::nearest}},
    Row{Reads::atmosphereAtlas, "atmosphereAtlas", Needs::atmosphere, {.number = 11, .access = rhi::BindingAccess::sample, .place = 4, .space = 1}},
    Row{Reads::fogVolume, "fogVolume", Needs::air, {.number = 12, .access = rhi::BindingAccess::storageRead, .place = 8, .space = 1}},
    Row{Reads::occlusionField, "occlusionField", Needs::field, {.number = 13, .access = rhi::BindingAccess::storageRead, .place = 5, .space = 1}},
    Row{Reads::reflectionImage, "reflectionImage", Needs::air, {.number = 14, .access = rhi::BindingAccess::sample, .place = 9, .space = 1}},
    Row{Reads::sceneColour, "sceneColour", Needs::air | Needs::copy, {.number = 18, .access = rhi::BindingAccess::sample, .place = 10}},
    Row{Reads::reflectedMotion, "reflectedMotion", Needs::air, {.number = 19, .access = rhi::BindingAccess::sample, .place = 10, .space = 1}}};
static_assert([] {
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (rows[i].reads != Reads(i) || (i && rows[i].slot.number <= rows[i - 1].slot.number))
            return false;
    return true;
}(), "The rows stand in the order of their names and numbers");
[[nodiscard]] constexpr const Row& row(Reads reads) { return rows[std::size_t(reads)]; }

// The resources of one group of programs.
class SceneTable {
  public:
    constexpr SceneTable() = default;
    // Every resource whose needs are in `given`.
    constexpr explicit SceneTable(unsigned given) {
        for (const auto& row : rows)
            if ((row.needs & ~given) == 0)
                held |= bit(row.reads);
    }
    constexpr SceneTable(std::initializer_list<Reads> of) {
        for (const auto reads : of)
            held |= bit(reads);
    }
    [[nodiscard]] constexpr bool has(Reads reads) const { return held & bit(reads); }
    [[nodiscard]] constexpr SceneTable without(std::initializer_list<Reads> some) const {
        auto rest = *this;
        rest.held &= ~SceneTable(some).held;
        return rest;
    }
    // In the order of the binding numbers.
    constexpr void each(auto&& visit) const {
        for (const auto& row : rows)
            if (has(row.reads))
                visit(row);
    }
    [[nodiscard]] constexpr unsigned count(rhi::BindingAccess access) const {
        unsigned found = 0;
        each([&](const Row& row) { found += row.slot.access == access; });
        return found;
    }
    bool operator==(const SceneTable&) const = default;

  private:
    [[nodiscard]] static constexpr std::uint32_t bit(Reads reads) { return 1u << unsigned(reads); }
    std::uint32_t held = 0;
};

// Depth-only programs, for the shadow pages and the outlines. `frame` is then the matrix of the page.
inline constexpr SceneTable depthTable{Reads::frame, Reads::instances, Reads::wrap};
// Programs of the reflective shadow map. `quality` is a Quality.
[[nodiscard]] inline SceneTable sunTable(const auto& quality) {
    return quality.atmosphere ? SceneTable{Reads::frame, Reads::instances, Reads::wrap, Reads::atmosphereAtlas} : depthTable;
}
// Programs that shade a surface for the camera.
struct Camera {
    bool rays = false;   // The camera traces rays.
    bool behind = false; // A host shader reads the scene behind it, see detail::seeingShaders.
};
[[nodiscard]] inline SceneTable cameraTable(const auto& quality, Camera camera = {}) {
    const auto [rays, behind] = camera;
    const auto has = [](bool there, unsigned what) { return there ? what : 0u; };
    return SceneTable(has(!rays, Needs::raster) | has(quality.photometric, Needs::lit) | has(quality.shadowPages != 0, Needs::pages) |
                      has(quality.atmosphere != nullptr, Needs::atmosphere) |
                      has(!rays && quality.photometric && !quality.atmosphere, Needs::air) |
                      has(quality.ambientOcclusion || quality.lobes, Needs::field) | has(quality.lobes || behind, Needs::copy));
}

} // namespace raysynapse::gpu::passes::scene
