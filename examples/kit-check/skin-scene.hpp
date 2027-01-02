// SPDX-License-Identifier: MIT
// The skin comparison with other renderers (reference/README.md): the slab, spheres, head and thin
// sheets that reference/skin-scene.mjs wrote, drawn by the stock path. Included by main.cpp.
#pragma once
#include "lobes.hpp"

#include <raysynapse/render/thickness.hpp>

#include <fstream>
#include <map>

namespace lobecheck {
// A mesh of reference/mesh.mjs, with a tangent for every normal.
inline render::Geometry readSceneMesh(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::array<std::uint32_t, 2> counts{};
    file.read(reinterpret_cast<char*>(counts.data()), sizeof(counts));
    std::vector<float> values(std::size_t(counts[0]) * 8);
    render::Geometry mesh;
    mesh.indices.resize(counts[1]);
    file.read(reinterpret_cast<char*>(values.data()), std::streamsize(values.size() * sizeof(float)));
    if (!file.read(reinterpret_cast<char*>(mesh.indices.data()), std::streamsize(mesh.indices.size() * 4)))
        throw std::runtime_error("No mesh " + path.string());
    for (std::size_t i = 0; i < values.size(); i += 8) {
        const auto* v = &values[i];
        const glm::vec3 n(v[3], v[4], v[5]), side = std::abs(n.y) < .9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
        mesh.vertices.push_back({{v[0], v[1], v[2]}, n, {v[6], v[7]}, glm::vec4(glm::normalize(glm::cross(side, n)), 1), glm::vec4(1)});
    }
    return mesh;
}
// Reads scene.txt and the meshes from the folder. Writes ours-<shot>.png with the blur, soft-<shot>.png
// with the softer shadow edge and plain-<shot>.png without either.
inline void drawSkinScene(const fs::path& root, const fs::path& folder, bool debug) {
    std::ifstream text(folder / "scene.txt");
    unsigned wide = 0, high = 0, shots = 0;
    if (!(text >> wide >> high >> shots) || shots > 16)
        throw std::runtime_error("No scene.txt from reference/skin-scene.mjs in " + folder.string());
    for (unsigned shot = 0; shot < shots; ++shot) {
        std::string name;
        glm::vec3 eye{}, target{}, sun{};
        float fov = 0, irradiance = 0;
        int shadows = 0;
        unsigned things = 0;
        if (!(text >> name >> eye.x >> eye.y >> eye.z >> target.x >> target.y >> target.z >> fov >> sun.x >> sun.y >> sun.z >>
              irradiance >> shadows >> things))
            throw std::runtime_error("scene.txt ends early");
        render::MeshBuilder b;
        std::map<std::string, render::MeshBuilder::GeometryId> loaded;
        for (unsigned i = 0; i < things; ++i) {
            std::string mesh;
            glm::vec3 at{}, base{};
            render::Material m;
            m.name = "Surface";
            auto& l = m.lobes;
            text >> mesh >> at.x >> at.y >> at.z >> base.x >> base.y >> base.z >> l.scatterDistance.x >> l.scatterDistance.y >>
                l.scatterDistance.z >> l.thickness;
            m.base = {base, 1};
            m.roughness = 1;
            m.lobes.specular = 0; // The comparison is about the diffuse light.
            if (l.scatterDistance.x > 0)
                l.scatter = 1;
            else
                l.scatterDistance = render::MaterialLobes{}.scatterDistance;
            if (l.thickness < 0) {
                l.thickness = -l.thickness;
                m.name = "Baked";
            }
            if (!loaded.contains(mesh))
                loaded.emplace(mesh, b.geometry(readSceneMesh(folder / (mesh + ".mesh"))));
            b.mesh(loaded.at(mesh), b.material(m), glm::translate(glm::mat4(1), at));
        }
        auto scene = b.finish();
        for (std::size_t i = 0; i < scene.draws.size(); ++i)
            if (auto& m = scene.materials[scene.draws[i].material]; m.name == "Baked") {
                scene.textures.push_back(render::thicknessMap(scene, i, m.lobes.thickness));
                m.lobes.scatterMap = int(scene.textures.size() - 1);
            }
        const render::ViewInput view{.camera = {eye, glm::normalize(target - eye), fov, float(wide) / float(high), .05f, 4},
                                     .width = wide, .height = high, .sampling = render::Sampling::single, .jitter = false};
        gpu::Config config{.width = wide, .height = high, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        gpu::Quality quality{.shadowResolution = 4096, .photometric = true};
        quality.lobes = quality.scatterBlur = true;
        gpu::Pipeline pipeline(scene, config, quality);
        gpu::Lighting lighting;
        lighting.direction = glm::normalize(sun);
        lighting.radiance = glm::vec3(irradiance);
        lighting.ambient = glm::vec3(0);
        lighting.clear = {0, 0, 0, 1};
        gpu::Effects effects{.extent = .2f, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.shadows = shadows != 0;
        effects.bias = .0002f;
        effects.penumbra = 0;
        const auto draw = [&](const char* kind, gpu::ScatterMode expected) {
            pipeline.draw(view, lighting, effects);
            if (pipeline.scatterMode() != expected)
                throw std::runtime_error("Unexpected scatter mode in " + name);
            pipeline.capture(folder / (std::string(kind) + "-" + name + ".png"));
        };
        draw("ours", gpu::ScatterMode::blur);
        effects.scatterBlur = false;
        draw("soft", gpu::ScatterMode::edge);
        effects.disableLobes = true;
        draw("plain", gpu::ScatterMode::none);
        std::cout << name << ' ' << pipeline.adapter() << std::endl;
    }
}
} // namespace lobecheck
