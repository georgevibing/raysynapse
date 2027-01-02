// SPDX-License-Identifier: MIT
// The models of Night Shift. author/crew.py builds them in Blender and
// author/build.mjs compiles them next to the station pack.
#pragma once

#include <raysynapse/assets/pack.hpp>
#include <raysynapse/render/mesh.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace shift {
namespace render = raysynapse::render;

// Still models by node name, and the clerk's skinned uniform.
struct Crew {
    render::Scene models;
    std::filesystem::path clerk;
};

[[nodiscard]] inline Crew loadCrew(const std::filesystem::path& folder) {
    const auto pack = folder / "night-shift.pack", rig = folder / "clerk.rig";
    try {
        return {raysynapse::assets::loadScene(pack), rig};
    } catch (const std::exception& error) {
        throw std::runtime_error("Cannot load the Night Shift models at " + pack.string() + ". " + error.what() +
                                 ". Build them with examples/game/author/build.mjs");
    }
}

namespace props {
// Registers the geometry, materials and maps of the file in one builder, each
// once, so that every placement of a model shares its index ranges.
class Models {
    using Builder = render::MeshBuilder;
    Builder& builder;
    const render::Scene& source;
    std::map<std::uint32_t, Builder::MaterialId> materials;
    std::map<int, Builder::TextureId> textures;

    // Finishes that glTF cannot carry as plain factors.
    static void finish(render::Material& m) {
        const auto is = [&](std::string_view name) { return m.name.ends_with(name); };
        if (is("porcelain") || is("enamel") || is("glass") || is("lens"))
            m.coat = 1;
        else if (is("lacquer"))
            m.reflection = .30f; // Polished black stays black in a bright room.
        else if (is("silk"))
            m.reflection = .35f; // Matt silk: a broad soft sheen, no mirror.
        else if (is("wool") || is("felt"))
            m.reflection = .06f; // The nap hides the sheen of a smooth sheet.
        else if (is("walnut"))
            m.coat = .55f;
        else if (is("iris"))
            m.coat = 1;
        else if (is("security feed"))
            m.unlit = true;
    }

    std::optional<Builder::TextureId> map(int index) {
        if (index < 0)
            return {};
        if (const auto known = textures.find(index); known != textures.end())
            return known->second;
        return textures.emplace(index, builder.texture(source.textures.at(std::size_t(index)))).first->second;
    }

  public:
    Models(Builder& b, const render::Scene& models) : builder(b), source(models) {}

    Builder::MaterialId material(std::uint32_t index) {
        if (const auto known = materials.find(index); known != materials.end())
            return known->second;
        auto m = source.materials.at(index);
        // The monitor shows a render target, so its slot has no map of its own.
        const bool feed = m.name == "Night Shift security feed";
        const Builder::Maps maps{feed ? std::nullopt : map(m.albedo), map(m.normal), map(m.orm)};
        m.albedo = m.normal = m.orm = -1;
        finish(m);
        return materials.emplace(index, builder.material(std::move(m), maps)).first->second;
    }
    Builder::MaterialId material(std::string_view name) {
        for (std::uint32_t i = 0; i < source.materials.size(); ++i)
            if (source.materials[i].name == name)
                return material(i);
        throw std::runtime_error("The Night Shift models have no material " + std::string(name));
    }

    // Index ranges and materials of one node.
    [[nodiscard]] std::vector<std::pair<Builder::GeometryId, Builder::MaterialId>> parts(std::string_view name) {
        std::vector<std::pair<Builder::GeometryId, Builder::MaterialId>> result;
        for (const auto& draw : source.draws) {
            if (source.nodes[draw.node].name != name)
                continue;
            const auto indices = std::span(source.indices).subspan(draw.firstIndex, draw.indexCount);
            const auto [low, high] = std::ranges::minmax(indices);
            render::Geometry g;
            g.vertices.assign(source.vertices.begin() + low, source.vertices.begin() + high + 1);
            g.indices.reserve(indices.size());
            for (const auto i : indices)
                g.indices.push_back(i - low);
            result.emplace_back(builder.geometry(std::move(g)), material(draw.material));
        }
        if (result.empty())
            throw std::runtime_error("The Night Shift models have no part called " + std::string(name) +
                                     ". Build them again with examples/game/author/build.mjs");
        return result;
    }
};
} // namespace props
} // namespace shift
