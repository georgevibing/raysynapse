// SPDX-License-Identifier: MIT
// The eye comparison with other renderers (reference/README.md): the ball that reference/eye-scene.mjs
// wrote, drawn by the stock path. Included by main.cpp.
#pragma once
#include "lobe-eye.hpp"
#include "skin-scene.hpp"

#include <raysynapse/render/cornea.hpp>

namespace lobecheck {
// Writes ours-<shot>.png with the eye and painted-<shot>.png without the cornea, as a stock surface.
inline void drawEyeScene(const fs::path& root, const fs::path& folder, bool debug) {
    std::ifstream text(folder / "scene.txt");
    unsigned wide = 0, high = 0, shots = 0, size = 0;
    float uv = 0, depth = 0, ior = 0, roughness = 0;
    if (!(text >> wide >> high >> shots >> size >> uv >> depth >> ior >> roughness) || shots > 16)
        throw std::runtime_error("No scene.txt from reference/eye-scene.mjs in " + folder.string());
    render::MeshBuilder b;
    render::Material m;
    m.name = "Eye";
    m.roughness = roughness;
    m.lobes.ior = ior;
    auto mesh = readSceneMesh(folder / "eye.mesh");
    const auto kept = mesh.vertices;
    render::recomputeFrames(mesh); // For the tangents. The file has the normals.
    for (std::size_t i = 0; i < kept.size(); ++i) {
        auto& v = mesh.vertices[i];
        v.normal = kept[i].normal;
        v.tangent = glm::vec4(glm::normalize(glm::vec3(v.tangent) - v.normal * glm::dot(v.normal, glm::vec3(v.tangent))), v.tangent.w);
    }
    auto shape = m.lobes;
    shape.iris = uv;
    shape.corneaShape = render::corneaShape(mesh.vertices, mesh.indices, shape);
    b.mesh(b.geometry(mesh), b.material(m), glm::mat4(1));
    auto scene = b.finish();
    std::vector<std::uint8_t> bytes(std::size_t(size) * size * 4);
    if (!std::ifstream(folder / "eye.rgba", std::ios::binary).read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size())))
        throw std::runtime_error("No eye.rgba in " + folder.string());
    scene.textures.push_back(averaged("Eye", size, std::move(bytes)));
    auto& eye = scene.materials[scene.draws[0].material];
    eye.albedo = int(scene.textures.size() - 1);
    auto painted = scene;
    eye.lobes = shape;
    eye.lobes.irisDepth = depth;
    eye.lobes.limbus = .03f; // The reference ends its cornea with a sharp edge.
    // Even light from all sides, for the last picture.
    const std::vector<glm::vec3> white(64 * 32, glm::vec3(1));
    const auto room = materials::bakeEnvironment(64, 32, white, 32, 64);
    for (unsigned shot = 0; shot < shots; ++shot) {
        std::string name;
        glm::vec3 from{}, target{}, sun{};
        float fov = 0, irradiance = 0, even = 0;
        if (!(text >> name >> from.x >> from.y >> from.z >> target.x >> target.y >> target.z >> fov >> sun.x >> sun.y >> sun.z >> irradiance >> even))
            throw std::runtime_error("scene.txt ends early");
        const render::ViewInput view{.camera = {from, glm::normalize(target - from), fov, float(wide) / float(high), .05f, 4},
                                     .width = wide, .height = high, .sampling = render::Sampling::single, .jitter = false};
        for (const bool real : {true, false}) {
            gpu::Config config{.width = wide, .height = high, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
            config.debug = debug;
            gpu::Quality quality{.shadowResolution = 4096, .photometric = true};
            quality.lobes = true;
            if (even > 0)
                quality.environment = &room;
            gpu::Pipeline pipeline(real ? scene : painted, config, quality);
            gpu::Lighting lighting;
            lighting.direction = glm::normalize(sun);
            lighting.radiance = glm::vec3(irradiance);
            lighting.ambient = glm::vec3(0);
            lighting.clear = {0, 0, 0, 1};
            gpu::Effects effects{.extent = .02f, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
            effects.environmentScale = even;
            effects.bias = .00005f;
            effects.penumbra = 0;
            pipeline.draw(view, lighting, effects);
            pipeline.capture(folder / ((real ? "ours-" : "painted-") + name + ".png"));
        }
        std::cout << name << std::endl;
    }
}
} // namespace lobecheck
