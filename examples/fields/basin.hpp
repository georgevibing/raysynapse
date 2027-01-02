#pragma once
#include <raysynapse/device/pipeline.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <array>
#include <cmath>
#include <numbers>

namespace basin {
constexpr unsigned side = 64, count = 3 + side * side;
constexpr float length = .45f, beam = .14f;

// A kinematic test hull, built as an ordinary scene mesh. Rows go from
// the keel up across the gunwale and down the inside of the hull.
inline raysynapse::render::Scene boat() {
    raysynapse::render::Scene scene;
    scene.nodes.push_back({"Hull"});
    scene.materials.push_back({"Paint", glm::vec4(1), glm::vec3(0), .35f});
    constexpr unsigned slices = 96;
    const glm::vec4 paint{.56f, .087f, .024f, 1}, trim{.87f, .67f, .42f, 1}, wood{.25f, .095f, .035f, 1};
    const auto ring = [&](float scale, float y, glm::vec4 color) {
        const auto start = unsigned(scene.vertices.size());
        for (unsigned i = 0; i < slices; ++i) {
            const auto theta = 2 * std::numbers::pi_v<float> * float(i) / slices;
            const float c = std::cos(theta), s = std::sin(theta);
            const glm::vec3 point{scale * length * c, y + .048f * c * c, scale * beam * s * (1 - .18f * c)};
            scene.vertices.push_back({point, {}, {}, {}, color});
            if (!start)
                continue;
            const auto j = start + i, k = start + (i + 1) % slices;
            for (auto index : {j - slices, j, k, k, k - slices, j - slices})
                scene.indices.push_back(index);
        }
    };
    ring(.001f, -.163f, paint);
    ring(.44f, -.136f, paint);
    ring(.76f, -.065f, paint);
    ring(.91f, .01f, paint);
    ring(.965f, .06f, paint);
    ring(.98f, .062f, trim);
    ring(1, .083f, trim);
    ring(.92f, .083f, trim);
    ring(.9f, .06f, wood);
    ring(.73f, -.025f, wood);
    ring(.001f, -.025f, wood);
    for (size_t i = 0; i < scene.indices.size(); i += 3) {
        auto& a = scene.vertices[scene.indices[i]];
        auto& b = scene.vertices[scene.indices[i + 1]];
        auto& c = scene.vertices[scene.indices[i + 2]];
        const auto n = glm::cross(b.position - a.position, c.position - a.position);
        a.normal += n;
        b.normal += n;
        c.normal += n;
    }
    for (auto& v : scene.vertices) {
        v.normal = glm::normalize(v.normal);
        const auto axis = std::abs(v.normal.y) < .9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
        v.tangent = {glm::normalize(glm::cross(axis, v.normal)), 1.f};
    }
    scene.draws.push_back(
        {0, 0, 0, unsigned(scene.indices.size()), {-.46f, -.17f, -.17f}, {.46f, .14f, .17f}});
    scene.updateWorld();
    return scene;
}

// This array can equally come from a surveyed bed or another solver. A
// moving sill alters the shoreline independently of the incident wave.
struct Basin {
    std::array<glm::vec4, count> data{};
    Basin() {
        for (unsigned j = 0; j < side; ++j)
            for (unsigned i = 0; i < side; ++i) {
                const float x = (float(i) - 31.5f) * .14f, z = (float(j) - 31.5f) * .14f;
                const float bank = z - .4f * std::sin(2.6f * x) - .24f * std::sin(4.5f * x + 1.5f * z);
                const float base = -.175f + .18f * glm::smoothstep(.62f, 2.1f, bank) +
                                   .062f * glm::smoothstep(1.34f, 2.7f, bank) +
                                   .021f * std::sin(z * 6 + x) * std::sin(3 * x);
                const float a = x - 2.35f, b = .72f * (z - .64f);
                data[3 + i + j * side] = {base, .225f * std::exp(-1.3f * (a * a + b * b)), 0, 0};
            }
    }
    void update(raysynapse::render::Scene& scene, float time, bool coupled, bool movingBed) {
        const auto position = [](float t) {
            return glm::vec2{2.55f * std::sin(.64f * t - 1.1f), -.25f + .38f * std::sin(1.7f * t)};
        };
        const glm::vec2 p = position(time);
        scene.nodes.front().local = glm::translate(glm::mat4(1), glm::vec3(p.x, 0, p.y));
        scene.updateWorld();
        data[0] = {time, movingBed ? 1 - .88f * glm::smoothstep(.55f, 2.8f, time) : 1.f, length, beam};
        data[2] = {coupled ? .159f : 0.f, 3.f, -1.f, 0.f};
        data[1] = {position(std::max(0.f, time - 1.f / 60)), p};
    }
};
} // namespace basin
