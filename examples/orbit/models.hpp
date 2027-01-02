// SPDX-License-Identifier: MIT
// Reads lagoon.pack, the compiled form of lagoon.glb. Models are found by the node names
// that author/lagoon.py gives them. CPU only.
#pragma once

#include <raysynapse/assets/pack.hpp>
#include <raysynapse/render/mesh.hpp>

#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace tidal::art {

// One mesh with a run of indices for every material it uses.
struct Model {
    raysynapse::render::Geometry shape;
    std::vector<std::uint32_t> sections;
    std::vector<std::string> finishes;
};

class Models {
    raysynapse::render::Scene source;

  public:
    explicit Models(const std::filesystem::path& file) : source(raysynapse::assets::loadScene(file)) {}

    [[nodiscard]] Model model(std::string_view name) const {
        Model out;
        constexpr auto fresh = std::numeric_limits<std::uint32_t>::max();
        std::vector<std::uint32_t> moved(source.vertices.size(), fresh);
        for (const auto& draw : source.draws) {
            const auto& node = source.nodes[draw.node];
            if (node.name != name)
                continue;
            for (std::uint32_t i = 0; i < draw.indexCount; ++i) {
                const auto from = source.indices[draw.firstIndex + i];
                if (moved[from] == fresh) {
                    moved[from] = std::uint32_t(out.shape.vertices.size());
                    auto v = source.vertices[from];
                    // Compact files store positions in a small grid that the node scales back.
                    v.position = glm::vec3(node.world * glm::vec4(v.position, 1));
                    out.shape.vertices.push_back(v);
                }
                out.shape.indices.push_back(moved[from]);
            }
            out.sections.push_back(draw.indexCount);
            out.finishes.push_back(source.materials[draw.material].name);
        }
        if (out.sections.empty())
            throw std::runtime_error("lagoon.pack has no model named " + std::string(name) +
                                     ". Export lagoon.glb again with author/lagoon.py");
        return out;
    }
    [[nodiscard]] const raysynapse::render::Texture& texture(std::string_view name) const {
        for (const auto& t : source.textures)
            if (t.name == name)
                return t;
        throw std::runtime_error("lagoon.pack has no map named " + std::string(name) +
                                 ". Pack lagoon.glb again with author/compact.mjs");
    }
};

namespace detail {
inline std::unique_ptr<Models>& opened() {
    static std::unique_ptr<Models> models;
    return models;
}
} // namespace detail
// Call open() once before the first scene. Later scenes share what it read.
inline void open(const std::filesystem::path& pack) {
    if (!detail::opened())
        detail::opened() = std::make_unique<Models>(pack);
}
inline const Models& models() {
    if (!detail::opened())
        throw std::logic_error("Open lagoon.pack before building the lagoon");
    return *detail::opened();
}
} // namespace tidal::art
