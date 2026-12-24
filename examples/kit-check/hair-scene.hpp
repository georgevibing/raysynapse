// SPDX-License-Identifier: MIT
// The hair comparison with other renderers (reference/README.md): the two tresses that
// reference/hair-scene.mjs wrote, drawn by the stock path. Included by main.cpp.
#pragma once
#include "skin-scene.hpp"

namespace lobecheck {
// Writes ours-<shot>.png with hair and plain-<shot>.png with the surface that draws without lobes.
inline void drawHairScene(const fs::path& root, const fs::path& folder, bool debug) {
    std::ifstream text(folder / "scene.txt");
    unsigned wide = 0, high = 0, shots = 0;
    float reach = 0, across = 0, tilt = 0, ior = 0, fov = 0;
    glm::vec3 from{}, target{};
    if (!(text >> wide >> high >> shots >> reach >> across >> tilt >> ior >> from.x >> from.y >> from.z >> target.x >> target.y >> target.z >> fov) ||
        shots > 64)
        throw std::runtime_error("No scene.txt from reference/hair-scene.mjs in " + folder.string());
    const std::vector<glm::vec3> white(64 * 32, glm::vec3(1));
    const auto room = materials::bakeEnvironment(64, 32, white, 32, 64);
    for (unsigned shot = 0; shot < shots; ++shot) {
        std::string name, strands;
        glm::vec3 colour{}, sun{};
        float roughness = 0, irradiance = 0, even = 0;
        if (!(text >> name >> strands >> colour.r >> colour.g >> colour.b >> roughness >> sun.x >> sun.y >> sun.z >> irradiance >> even))
            throw std::runtime_error("scene.txt ends early");
        render::MeshBuilder b;
        render::Material m;
        m.name = "Hair";
        m.base = glm::vec4(colour, 1);
        m.roughness = roughness;
        m.lobes.ior = ior;
        m.lobes.hair = reach;
        m.lobes.hairAcross = across;
        m.lobes.hairTilt = tilt;
        auto mesh = readSceneMesh(folder / (strands + ".mesh"));
        const auto kept = mesh.vertices;
        render::recomputeFrames(mesh); // For the tangents. The file has the normals.
        for (std::size_t i = 0; i < kept.size(); ++i) {
            auto& v = mesh.vertices[i];
            v.normal = kept[i].normal;
            v.tangent = glm::vec4(glm::normalize(glm::vec3(v.tangent) - v.normal * glm::dot(v.normal, glm::vec3(v.tangent))), v.tangent.w);
        }
        b.mesh(b.geometry(mesh), b.material(m), glm::mat4(1));
        auto scene = b.finish();
        const render::ViewInput view{.camera = {from, glm::normalize(target - from), fov, float(wide) / float(high), .05f, 4},
                                     .width = wide, .height = high, .sampling = render::Sampling::single, .jitter = false};
        gpu::Config config{.width = wide, .height = high, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        gpu::Quality quality{.shadowResolution = 2048, .photometric = true};
        quality.lobes = true;
        if (even > 0)
            quality.environment = &room;
        gpu::Pipeline pipeline(scene, config, quality);
        gpu::Lighting lighting;
        lighting.direction = glm::normalize(sun);
        lighting.radiance = glm::vec3(irradiance);
        lighting.ambient = glm::vec3(0);
        lighting.clear = {0, 0, 0, 1};
        gpu::Effects effects{.extent = .07f, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.environmentScale = even;
        effects.bias = .0001f;
        effects.penumbra = 0;
        for (const bool plain : {false, true}) {
            effects.disableLobes = plain;
            pipeline.draw(view, lighting, effects);
            pipeline.capture(folder / ((plain ? "plain-" : "ours-") + name + ".png"));
        }
        std::cout << name << std::endl;
    }
}
} // namespace lobecheck
