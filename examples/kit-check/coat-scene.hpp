// SPDX-License-Identifier: MIT
// The clear coat comparison with other renderers (reference/README.md): the spheres, the flaked
// panels and the studio light that reference/coat-scene.mjs wrote, drawn by the stock path.
// Included by main.cpp.
#pragma once
#include "lobes.hpp"

#include <fstream>

namespace lobecheck {
// Reads scene.txt, flakes.rgba and studio.f32 from the folder. Writes ours-sun.png, ours-studio.png,
// ours-panelsun.png and ours-panelstudio.png there.
inline void drawCoatScene(const fs::path& root, const fs::path& folder, bool debug) {
    std::ifstream text(folder / "scene.txt");
    float size = 0, distance = 0, fov = 0, irradiance = 0;
    glm::vec3 sun{};
    std::size_t count = 0;
    if (!(text >> size >> distance >> fov >> sun.x >> sun.y >> sun.z >> irradiance >> count) || count > 256)
        throw std::runtime_error("No scene.txt from reference/coat-scene.mjs in " + folder.string());
    render::MeshBuilder b;
    const auto sphere = b.geometry(render::sphere(size, 192, 96));
    const auto read = [&](glm::vec3& centre) {
        glm::vec3 base{};
        render::Material m;
        m.name = "Coat";
        if (!(text >> centre.x >> centre.y >> centre.z >> base.x >> base.y >> base.z >> m.metallic >> m.roughness >> m.coat >>
              m.lobes.coatRoughness))
            throw std::runtime_error("scene.txt ends early");
        m.base = {base, 1};
        return m;
    };
    for (std::size_t i = 0; i < count; ++i) {
        glm::vec3 centre{};
        const auto m = b.material(read(centre));
        b.mesh(sphere, m, glm::translate(glm::mat4(1), centre));
    }
    const std::size_t balls = count;
    float wideness = 0, tallness = 0, lean = 0;
    render::Texture flakes{"Flakes", 256, 256, 1, render::Format::rgba8, std::vector<std::uint8_t>(256 * 256 * 4)};
    std::ifstream tilt(folder / "flakes.rgba", std::ios::binary);
    if (!(text >> count >> wideness >> tallness >> lean) || count > 256 ||
        !tilt.read(reinterpret_cast<char*>(flakes.bytes.data()), std::streamsize(flakes.bytes.size())))
        throw std::runtime_error("No panels from reference/coat-scene.mjs in " + folder.string());
    const auto map = b.texture(std::move(flakes));
    const glm::vec3 up(0, std::cos(lean), -std::sin(lean)), out(0, std::sin(lean), std::cos(lean));
    for (std::size_t i = 0; i < count; ++i) {
        glm::vec3 centre{};
        const auto m = b.material(read(centre), {.normal = map});
        std::vector<render::Vertex> corners;
        for (const glm::vec2 uv : {glm::vec2(0, 1), glm::vec2(1, 1), glm::vec2(1, 0), glm::vec2(0, 0)})
            corners.push_back({centre + glm::vec3((uv.x - .5f) * wideness, 0, 0) + up * ((.5f - uv.y) * tallness), out, uv,
                               {1, 0, 0, 1}, glm::vec4(1)});
        b.mesh(b.geometry({std::move(corners), {0, 1, 2, 0, 2, 3}}), m);
    }
    auto scene = b.finish();

    constexpr unsigned wide = 512, high = 256;
    std::vector<glm::vec3> panorama(std::size_t(wide) * high);
    std::ifstream light(folder / "studio.f32", std::ios::binary);
    if (!light.read(reinterpret_cast<char*>(panorama.data()), std::streamsize(panorama.size() * sizeof(glm::vec3))))
        throw std::runtime_error("No studio.f32 from reference/coat-scene.mjs in " + folder.string());
    const auto studio = materials::bakeEnvironment(wide, high, panorama, 256, 1024);

    const glm::vec3 eye(0, 0, distance);
    const render::ViewInput view{.camera = {eye, {0, 0, -1}, fov, float(W) / H, .1f, 40},
                                 .width = W, .height = H, .sampling = render::Sampling::single, .jitter = false};
    for (const bool lit : {true, false}) {
        gpu::Config config{.width = W, .height = H, .shaderDirectory = root / "shaders", .canvas = "#view", .repeatable = true};
        config.debug = debug;
        gpu::Quality quality{.photometric = true};
        quality.lobes = true;
        if (!lit)
            quality.environment = &studio;
        for (const bool panels : {false, true}) {
        for (std::size_t i = 0; i < scene.draws.size(); ++i)
            scene.nodes[scene.draws[i].node].visible = (i >= balls) == panels;
        scene.updateWorld();
        gpu::Pipeline pipeline(scene, config, quality);
        gpu::Lighting lighting;
        lighting.direction = glm::normalize(sun);
        lighting.radiance = glm::vec3(lit ? irradiance : 0);
        lighting.ambient = glm::vec3(0);
        lighting.clear = {0, 0, 0, 1};
        gpu::Effects effects{.extent = 8, .indirect = 0, .feedback = 0, .reflections = 0, .samples = 1};
        effects.shadows = false; // The other renderers draw each sphere on its own.
        pipeline.draw(view, lighting, effects);
        pipeline.capture(folder / (std::string("ours-") + (panels ? "panel" : "") + (lit ? "sun.png" : "studio.png")));
        }
    }
}
} // namespace lobecheck
