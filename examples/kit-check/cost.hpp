#pragma once
// Indicative GPU cost of materialVertex. Build with -DKIT_CHECK_COST=ON and run
// kit-check --cost. Ten copies of a 100,489-vertex strip, small on screen, are drawn with the
// stock surface, with still.slang (the same surface without materialVertex) and with wave.slang.
// The D3D12 timestamps split the shadow passes (light) from the camera pass (scene). Divide by
// ten for one 100k-vertex mesh. The GPU is shared, so read the differences as indicative only.
#ifdef RAYSYNAPSE_STUDIO_BENCHMARK
#include "vertex.hpp"

#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>

#include <algorithm>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <vector>

namespace vertex {
inline void cost(const std::filesystem::path& shaders) {
    for (const bool pages : {false, true}) {
        render::MeshBuilder b;
        auto red = render::Material{.name = "Strip", .base = {.8f, .1f, .08f, 1}, .roughness = .6f};
        red.doubleSided = true;
        red.displacement = amplitude;
        const auto material = b.material(red);
        const auto strip = b.geometry(render::plane(4, 4, 316, 316));
        for (int copy = 0; copy < 10; ++copy)
            (void)b.mesh(strip, material, glm::translate(glm::mat4(1), {float(copy % 5) * 1.5f - 3, float(copy / 5) * 2 - 1, 0}));
        auto scene = b.finish();
        gpu::Quality quality{.photometric = true, .shadowPages = pages ? 24u : 0u};
        quality.shaders = {"wave", "still"};
        quality.benchmark = true;
        gpu::Pipeline pipeline(scene, {.width = width, .height = height, .shaderDirectory = shaders, .repeatable = true}, quality);
        if (pages) {
            render::shadows::Options options;
            options.directional = true;
            pipeline.setShadowPages(options);
        }
        gpu::Lighting light;
        light.direction = glm::normalize(glm::vec3(.5f, 1, .35f));
        light.radiance = glm::vec3(2);
        gpu::Effects fx{.extent = 6, .indirect = 0, .reflections = 0, .samples = 1};
        render::ViewInput view{.camera = {{0, 0, 30}, {0, 0, -1}, .8f, float(width) / height, .1f, 100},
                               .width = width, .height = height, .sampling = render::Sampling::temporal};
        auto& m = scene.materials[scene.draws[0].material];
        const char* names[] = {"stock", "still", "wave"};
        std::vector<double> light3[3], scene3[3];
        for (int round = 0; round < 4; ++round)
            for (int which = 0; which < 3; ++which) {
                m.shader = which == 0 ? -1 : which == 1 ? 1 : 0;
                for (int frame = 0; frame < 120; ++frame) {
                    view.time += 1.f / 60;
                    m.parameters = {amplitude, wavenumber, speed, phase - speed * view.time};
                    pipeline.draw(view, light, fx);
                    pipeline.benchmarkWait();
                    if (frame < 20)
                        continue;
                    const auto sample = pipeline.benchmarkSample();
                    light3[which].push_back(sample.lightMs);
                    scene3[which].push_back(sample.sceneMs);
                }
            }
        const auto median = [](std::vector<double> v) {
            std::ranges::sort(v);
            return v[v.size() / 2];
        };
        std::cout << (pages ? "shadow pages" : "sun map") << ", 10 x 100,489 vertices, median of 400 frames, ms\n" << std::fixed
                  << std::setprecision(3);
        for (int which = 0; which < 3; ++which)
            std::cout << "  " << names[which] << "  light " << median(light3[which]) << "  scene "
                      << median(scene3[which]) << '\n';
    }
}
} // namespace vertex
#endif
