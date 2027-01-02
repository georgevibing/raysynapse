#pragma once

#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <numbers>

namespace model_viewer {
// Position-based colour keeps the longitude seam continuous.
inline raysynapse::render::Geometry enamel(raysynapse::render::Geometry globe) {
    for (auto& vertex : globe.vertices) {
        const auto n = vertex.normal;
        const float u = n.y + .08f * std::sin(5 * n.x + 3 * n.z + std::sin(8 * n.y)) +
                        .012f * std::sin(18 * n.z + 11 * n.x);
        const float vein = .5f + .5f * std::sin(47 * u + 2 * std::sin(7 * u));
        const float band = .5f + .5f * std::sin(10 * u + 2 * std::sin(5 * n.x));
        const float mix = .56f * band + .44f * vein * vein;
        vertex.color = glm::vec4(glm::mix(glm::vec3(.07f, .06f, .29f), glm::vec3(1, .98f, .95f), mix), 1);
    }
    return globe;
}

inline raysynapse::render::Scene orrery(bool batch = true) {
    using namespace raysynapse::render;
    MeshBuilder b;
    auto jade = b.material({.name = "Jade", .base = {.17f, .83f, .76f, 1}, .roughness = .24f});
    auto gold =
        b.material({.name = "Brass", .base = {1, .52f, .14f, 1}, .roughness = .28f, .metallic = .72f});
    auto tilt = glm::rotate(glm::mat4(1), -.35f, glm::vec3(0, 0, 1));
    auto orbit = glm::rotate(tilt, 1.83f, glm::vec3(1, 0, 0));
    b.mesh(enamel(sphere(.72f, 256, 160)), jade, tilt);
    b.mesh(torus(1.13f, .025f, 128), gold, orbit);

    // All decoration below uses ordinary geometry and the viewer's stock lights.
    constexpr float tau = 2 * std::numbers::pi_v<float>;
    const auto at = [](float x, float y, float z) {
        return glm::translate(glm::mat4(1), glm::vec3{x, y, z});
    };
    const auto spin = [](float angle) { return glm::rotate(glm::mat4(1), angle, glm::vec3(0, 0, 1)); };
    const auto flat = glm::rotate(glm::mat4(1), tau / 4, glm::vec3(1, 0, 0));
    const auto ink =
        b.material({.name = "Indigo", .base = {.018f, .031f, .09f, 1}, .roughness = .29f, .metallic = .38f});
    const auto sun = b.material(
        {.name = "Sun", .base = {1, .26f, .04f, 1}, .emissive = {3.5f, .64f, .09f}, .unlit = true});
    const auto pearl = b.material({.name = "Ivory", .base = {1, .86f, .67f, 1}, .roughness = .32f});
    const auto light = b.material({.name = "Ice", .emissive = {.25f, 1.8f, 2.4f}});
    const auto copper =
        b.material({.name = "Copper", .base = {.95f, .16f, .06f, 1}, .roughness = .24f, .metallic = .45f});

    // Enamel globe inlaid with fine gold lines.
    for (float latitude : {-.48f, -.42f, 0.f, .54f}) {
        const float h = .72f * std::sin(latitude);
        b.mesh(torus(.72f * std::cos(latitude), .007f, 128, 8), gold, tilt * at(0, h, 0) * flat);
    }
    b.mesh(torus(1.28f, .009f, 160, 10), gold, orbit);
    b.mesh(torus(.98f, .012f, 160, 10), light, orbit);
    b.mesh(torus(1.43f, .025f, 160), gold);
    b.mesh(torus(1.49f, .009f, 160, 10), gold);
    b.mesh(torus(1.34f, .012f, 160, 10), gold, glm::rotate(glm::mat4(1), .92f, glm::vec3(0, 1, 0)));
    const auto solar = b.group(spin(2.14f) * at(1.43f, 0, .08f));
    b.mesh(sphere(.154f, 48, 24), sun, glm::mat4(1), solar);
    b.mesh(torus(.183f, .012f, 64, 10), gold, glm::mat4(1), solar);
    auto ray = b.geometry(cone(.022f, .1f, 8));
    for (int i = 0; i < 16; ++i)
        b.mesh(ray, gold, spin(tau * i / 16) * at(0, .229f, 0), solar);
    b.mesh(sphere(.135f), pearl, orbit * spin(-.48f) * at(1.28f, 0, 0));
    b.mesh(sphere(.10f), copper, orbit * spin(2.88f) * at(1.13f, 0, 0));
    b.mesh(octahedron(.095f), light, at(0, 1.49f, 0));

    // The graduation marks share one box and a single material.
    auto tick = b.geometry(box(.048f, .012f, .021f));
    for (int i = 0; i < 144; ++i) {
        const float length = i % 12 == 0 ? 2.8f : i % 3 == 0 ? 1.6f : 1.f;
        b.mesh(tick, gold,
               spin(tau * i / 144) * at(1.422f - .024f * length, 0, 0) *
                   glm::scale(glm::mat4(1), glm::vec3(length, 1, 1)));
    }
    const auto stud = b.geometry(sphere(.033f, 16, 8));
    for (int i = 0; i < 24; ++i)
        b.mesh(stud, pearl, spin(tau * i / 24) * at(1.49f, 0, 0));

    // Stepped plinth, turned stem and fluted rim.
    b.mesh(cylinder(.97f, 1.04f, .17f, 96), ink, at(0, -1.69f, 0));
    b.mesh(cylinder(.66f, .84f, .1f, 96), ink, at(0, -1.565f, 0));
    b.mesh(cylinder(.12f, .29f, .33f, 64), gold, at(0, -1.37f, 0));
    b.mesh(cylinder(.042f, .042f, .54f), gold, at(0, -.96f, 0));
    for (float y : {-1.765f, -1.62f, -1.53f, -1.21f}) {
        const float radius = y < -1.7f ? 1.04f : y < -1.6f ? .98f : y < -1.5f ? .69f : .13f;
        b.mesh(torus(radius, .021f, 128, 12), gold, at(0, y, 0) * flat);
    }
    const auto flute = b.geometry(box(.014f, .1f, .036f));
    for (int i = 0; i < 120; ++i)
        b.mesh(flute, gold,
               glm::rotate(glm::mat4(1), tau * i / 120, glm::vec3(0, 1, 0)) * at(0, -1.69f, 1.008f) *
                   glm::rotate(glm::mat4(1), -.39f, glm::vec3(1, 0, 0)));

    auto scene = b.finish();
    scene.preserveOpaqueOrder = true; // Keep depth ties identical in the single-draw control.
    scene.instanceRuns = batch;
    return scene;
}
} // namespace model_viewer
