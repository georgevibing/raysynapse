#pragma once
// Converts models and terrain that are drawn into ground.
//
//     map.add(raysynapse::navigation::meshOf(house), {.at = {12, 0, 4}});
//     map.add(raysynapse::navigation::meshOf(hills)); // The render::Heights that Terrain draws, at its place.
//
// CMake: RaySynapse::navigation. Nothing else is linked for it.

#include "../render/scene.hpp"
#include "../render/terrain.hpp"
#include "navigation.hpp"

#include <algorithm>
#include <stdexcept>

namespace raysynapse::navigation {
struct Mesh {
    std::vector<glm::vec3> points;
    std::vector<std::uint32_t> indices; // Without any, every three points are a triangle.
    // `kind` and `walkable` are those of Triangles. The mesh has to live until Map::add() returns.
    [[nodiscard]] Triangles as(std::uint8_t kind, bool walkable = true) const { return {points, indices, kind, walkable}; }
    operator Triangles() const { return as(0); }
};
// The triangles of a model, with every part at its place. `at` is where the model is, with any scale.
[[nodiscard]] inline Mesh meshOf(const render::Scene& model, const glm::mat4& at = glm::mat4(1)) {
    Mesh out;
    std::vector<std::uint32_t> seen;
    for (const auto& draw : model.draws) {
        if (!draw.indexCount)
            continue;
        const auto place = at * model.nodes.at(draw.node).world;
        const auto indices = std::span(model.indices).subspan(draw.firstIndex, draw.indexCount);
        const auto [low, high] = std::ranges::minmax(indices);
        seen.assign(high - low + std::size_t(1), UINT32_MAX);
        const bool mirrored = glm::determinant(glm::mat3(place)) < 0;
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3)
            for (const auto corner : {0, mirrored ? 2 : 1, mirrored ? 1 : 2}) {
                const auto index = indices[i + std::size_t(corner)];
                auto& known = seen[index - low];
                if (known == UINT32_MAX) {
                    known = std::uint32_t(out.points.size());
                    out.points.push_back(glm::vec3(place * glm::vec4(glm::vec3(model.vertices.at(index).position), 1)));
                }
                out.indices.push_back(known);
            }
    }
    if (out.indices.empty())
        throw std::invalid_argument("Navigation: The model has no triangles to walk on");
    return out;
}
// The same for a static model on an raysynapse::stage::Stage: map.add(meshOf(stage, house), {.at = {12, 0, 4}}).
template <class Stage, class Model>
    requires requires(const Stage& stage, Model model) { stage.faces(model, [](glm::vec3, glm::vec3, glm::vec3, std::uint32_t) {}); }
[[nodiscard]] Mesh meshOf(const Stage& stage, Model model) {
    Mesh out;
    if (!stage.faces(model, [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, std::uint32_t) { out.points.insert(out.points.end(), {a, b, c}); }) || out.points.empty())
        throw std::invalid_argument("Navigation: The model does not exist, is animated or has no triangles");
    return out;
}
// The ground that raysynapse/stage/terrain.hpp draws, at Heights::origin and split along the same lines.
[[nodiscard]] inline Mesh meshOf(const render::Heights& ground) {
    const auto count = std::size_t(ground.columns) * ground.rows;
    const bool coded = !ground.codes.empty();
    if (ground.columns < 2 || ground.rows < 2 || (coded ? ground.codes.size() : ground.metres.size()) < count)
        throw std::invalid_argument("Navigation: The terrain needs 2 or more columns and rows, and a height for each sample");
    Mesh out;
    out.points.reserve(count), out.indices.reserve((count - ground.columns - ground.rows + 1) * 6);
    for (std::uint32_t row = 0; row < ground.rows; ++row)
        for (std::uint32_t column = 0; column < ground.columns; ++column) {
            const auto i = std::size_t(row) * ground.columns + column;
            out.points.push_back(ground.origin + glm::vec3(float(column) * ground.spacing, coded ? float(ground.codes[i]) * ground.metresPerCode : ground.metres[i], float(row) * ground.spacing));
        }
    for (std::uint32_t row = 0; row + 1 < ground.rows; ++row)
        for (std::uint32_t column = 0; column + 1 < ground.columns; ++column) {
            const auto a = row * ground.columns + column, b = a + 1, c = a + ground.columns, d = c + 1;
            out.indices.insert(out.indices.end(), {a, c, d, a, d, b});
        }
    return out;
}
} // namespace raysynapse::navigation
