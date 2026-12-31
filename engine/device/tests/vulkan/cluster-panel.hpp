// SPDX-License-Identifier: MIT
#pragma once

#include "../../vulkan/test-scene.hpp"
#include <cstring>
#include <limits>

namespace engine::gpu::test {
namespace mesh = engine::render::clusters;

// The ordinary quad, fine square, and coarse triangle have distinct tints. A bent one follows two joints, the
// first with its lower edge and the second with its upper one.
inline std::shared_ptr<mesh::Data> clusterPanel(bool tinted = true, bool bent = false) {
    auto data = std::make_shared<mesh::Data>();
    constexpr glm::vec4 bounds{0, 0, 0, 1.42f};
    data->head = {.origin = glm::vec3(-1),
                  .step = .5f,
                  .roots = 2,
                  .depth = 1,
                  .pages = 1,
                  .clusters = 2,
                  .triangles = 2};
    data->records = {{.bounds = bounds, .sphere = bounds, .error = .05f, .count = mesh::GROUP | 1},
                     {.bounds = bounds,
                      .sphere = bounds,
                      .error = (std::numeric_limits<float>::max)(),
                      .count = mesh::GROUP | 1,
                      .at = 1}};
    data->words.resize(32);
    const auto put = [&](unsigned slot, std::initializer_list<glm::uvec2> points,
                         std::initializer_list<unsigned> triangles, unsigned tint) {
        mesh::Cluster c{.bounds = bounds,
                        .sphere = bounds,
                        .error = slot ? .05f : 0.f,
                        .size = unsigned(triangles.size()) | (unsigned(points.size()) << 16),
                        .corner = unsigned(data->words.size()),
                        .finer = slot ? 0u : mesh::NONE};
        for (auto p : points)
            data->words.insert(data->words.end(), {p.x | (p.y << 21), 2u << 10, 0u, 32767u, 0u, 0u,
                                                   tinted ? tint : 0xffffffffu});
        c.triangle = unsigned(data->words.size());
        data->words.insert(data->words.end(), triangles);
        if (bent) {
            c.skin = unsigned(data->words.size()) | 1u << 16;
            for (auto p : points)
                data->words.push_back(unsigned(p.y > 0) | mesh::WHOLE << 5);
            c.own = c.made = unsigned(data->words.size()) | 2u << 16;
            data->words.push_back(1u << 16);
        }
        std::memcpy(data->words.data() + 16 * slot, &c, sizeof(c));
    };
    put(0, {{0, 0}, {4, 0}, {4, 4}, {0, 4}}, {0x020100, 0x030200}, 0xff0000ffu);
    put(1, {{0, 0}, {4, 0}, {2, 4}}, {0x020100}, 0xff00ff00u);
    data->pages = {0, unsigned(data->words.size())};
    if (bent) {
        data->body = 2;
        data->joints = {2u | 2u << 24, 2u | 2u << 24, 1u << 16};
    }
    mesh::check(*data);
    return data;
}

struct PanelCut : render::ScenePolicy {
    float error = 1;
    void configure(unsigned, const render::Material&, render::DrawStyle& style) const {
        style.clusters = error > 0 ? 0 : mesh::NONE;
        style.clusterError = error;
    }
};

// A browser sends the clusters to the graphics card behind the first frames. Those draw ordinary meshes.
inline bool clustersComing(const Pipeline& pipeline) {
    return pipeline.virtualGeometry().reason == clusters::COMING;
}
} // namespace engine::gpu::test
