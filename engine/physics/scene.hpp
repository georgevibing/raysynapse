#pragma once
// Shapes from a model that the game draws anyway. The origin and the axes are those of the model.
//
//     const auto crate = engine::physics::hull(model);           // For what falls.
//     const auto house = engine::physics::mesh(model);           // For what stands.

#include "../render/scene.hpp"
#include "../render/terrain.hpp"
#include "physics.hpp"

#include <algorithm>
#include <span>
#include <stdexcept>
#include <vector>

namespace engine::physics {
// The corners and triangles of a model, with every part at its place.
struct Triangles {
    std::vector<glm::vec3> points;
    std::vector<std::uint32_t> indices;
    std::vector<std::uint32_t> materials; // Scene::materials of each triangle.
};
[[nodiscard]] inline Triangles trianglesOf(const render::Scene& model) {
    Triangles out;
    std::vector<std::uint32_t> seen;
    for (const auto& draw : model.draws) {
        if (!draw.indexCount)
            continue;
        const auto& place = model.nodes.at(draw.node).world;
        const auto indices = std::span(model.indices).subspan(draw.firstIndex, draw.indexCount);
        const auto [low, high] = std::ranges::minmax(indices);
        seen.assign(high - low + std::size_t(1), UINT32_MAX);
        const bool mirrored = glm::determinant(glm::mat3(place)) < 0;
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
            for (const auto corner : {0, mirrored ? 2 : 1, mirrored ? 1 : 2}) {
                auto& at = seen[indices[i + std::size_t(corner)] - low];
                if (at == UINT32_MAX) {
                    at = std::uint32_t(out.points.size());
                    out.points.push_back(glm::vec3(place * glm::vec4(glm::vec3(model.vertices.at(indices[i + std::size_t(corner)]).position), 1)));
                }
                out.indices.push_back(at);
            }
            out.materials.push_back(draw.material);
        }
    }
    if (out.indices.empty())
        throw std::invalid_argument("Physics: The model has no triangles to make a shape of");
    return out;
}
// Its triangles, for levels. `materials` can have the material of each of Scene::materials.
[[nodiscard]] inline Shape mesh(const Triangles& made, std::span<const Id> materials = {}) {
    std::vector<Id> each;
    if (!materials.empty())
        for (const auto of : made.materials) {
            if (of >= materials.size())
                throw std::invalid_argument("Physics: The model uses its material " + std::to_string(of) + " and " + std::to_string(materials.size()) + " were given");
            each.push_back(materials[of]);
        }
    return mesh(made.points, made.indices, each);
}
// The box around it. The cheapest of them.
[[nodiscard]] inline Shape box(const Triangles& made, Made material = {}) {
    if (made.points.empty())
        throw std::invalid_argument("Physics: The model has no triangles to make a shape of");
    glm::vec3 low(made.points[0]), high(low);
    for (const auto& point : made.points)
        low = glm::min(low, point), high = glm::max(high, point);
    const auto middle = .5f * (low + high);
    return box(glm::max(high - low, glm::vec3(.01f)), material).moved({.at = middle});
}
// Upright, around all of it. For a post, a barrel or a tree.
[[nodiscard]] inline Shape cylinder(const Triangles& made, Made material = {}) {
    if (made.points.empty())
        throw std::invalid_argument("Physics: The model has no triangles to make a shape of");
    auto low = made.points.front(), high = low;
    for (const auto point : made.points)
        low = glm::min(low, point), high = glm::max(high, point);
    const auto middle = (low + high) * .5f;
    float radius = 0;
    for (const auto point : made.points)
        radius = std::max(radius, glm::length(glm::vec2(point.x - middle.x, point.z - middle.z)));
    return cylinder(std::max(high.y - low.y, .01f), std::max(radius, .005f), material).moved({.at = middle});
}
// The tightest wrapping without dents. Something as flat as a sheet of paper gets a thin box.
[[nodiscard]] inline Shape hull(const Triangles& made, Made material = {}) {
    const auto around = box(made, material);
    const auto size = around.maximum() - around.minimum();
    return std::min({size.x, size.y, size.z}) < .02f ? around : hull(std::span<const glm::vec3>(made.points), material);
}
[[nodiscard]] inline Shape mesh(const render::Scene& model, std::span<const Id> materials = {}) { return mesh(trianglesOf(model), materials); }
[[nodiscard]] inline Shape hull(const render::Scene& model, Made material = {}) { return hull(trianglesOf(model), material); }
[[nodiscard]] inline Shape box(const render::Scene& model, Made material = {}) { return box(trianglesOf(model), material); }
[[nodiscard]] inline Shape cylinder(const render::Scene& model, Made material = {}) { return cylinder(trianglesOf(model), material); }
// The ground that engine/stage/terrain.hpp draws, split along the same lines. Heights::origin is its place, so add it to
// BodySettings::at.
[[nodiscard]] inline Shape heights(const render::Heights& ground, std::span<const Id> materials = {}) {
    if (ground.codes.empty())
        return heights(ground.metres, ground.columns, ground.rows, ground.spacing, materials);
    std::vector<float> metres;
    metres.reserve(ground.codes.size());
    for (const auto code : ground.codes)
        metres.push_back(float(code) * ground.metresPerCode);
    return heights(metres, ground.columns, ground.rows, ground.spacing, materials);
}
} // namespace engine::physics
