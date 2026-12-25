// SPDX-License-Identifier: MIT
#pragma once
#include "busy.hpp"
#include "dense-light.hpp"

namespace denselight {
// kit-check --dense-light-cost: milliseconds of the probes on the graphics card and of a whole draw on the processor,
// at 1920 x 1080, while the camera sways. The trees are built in the first frame with probes.
inline void cost(const std::filesystem::path& programs, const std::filesystem::path& folder) {
    const Scene::Models models(folder);
    costcheck::Busy busy;
    const auto middle = [](std::vector<double>& v, double share) {
        std::ranges::sort(v);
        return v[std::size_t(share * double(v.size() - 1))];
    };
    std::cout << "scene,draws,probes ms,probes p95,scene ms,frame ms,draw cpu ms,cpu p95,cpu most,build ms,limited\n";
    for (const auto& [name, look] : {std::pair{"rooms", Check::Look{}}, {"boxes", Check::Look{.keep = Keep::boxes}}, {"bricks", Check::Look{.place = Place::bricks}},
                                     {"bricks", Check::Look{.place = Place::bricks, .draws = 1024}}, {"high", Check::Look{.place = Place::high}},
                                     {"high", Check::Look{.place = Place::high, .draws = 1024}}}) {
        Scene place(models, look.place, look.keep, false);
        auto quality = Check::quality(look);
        quality.benchmark = true;
        gpu::Pipeline pipeline(place.scene, gpu::Config{.width = 1920, .height = 1080, .shaderDirectory = programs}, quality);
        Policy policy;
        policy.place = &place;
        gpu::Effects e;
        e.extent = 40;
        e.bounceRadius = e.reflections = 0;
        e.samples = 1;
        e.shadows = false;
        const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = vec3(0), .radiance = vec3(0)};
        std::vector<double> probes, scenes, frames, draws;
        double build = 0;
        for (int i = 0; i < 460; ++i) {
            auto camera = place.lit;
            camera.aspect = 1920.f / 1080;
            camera.eye += glm::normalize(glm::cross(camera.forward, vec3(0, 1, 0))) * std::sin(float(i) * .05f);
            e.diffuseLight = i < 10 ? gpu::DiffuseLight::off : gpu::DiffuseLight::probes;
            busy();
            const auto from = std::chrono::steady_clock::now();
            pipeline.draw({.camera = camera, .width = 1920, .height = 1080, .time = float(i) / 60, .jitter = false}, light, e, policy);
            const double spent = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
            pipeline.benchmarkWait();
            if (i == 10)
                build = spent;
            if (i < 60)
                continue;
            const auto sample = pipeline.benchmarkSample();
            probes.push_back(sample.lightMs), scenes.push_back(sample.sceneMs), frames.push_back(sample.gpuMs), draws.push_back(spent);
        }
        std::cout << name << ',' << look.draws << ',' << middle(probes, .5) << ',' << middle(probes, .95) << ',' << middle(scenes, .5) << ',' << middle(frames, .5) << ','
                  << middle(draws, .5) << ',' << middle(draws, .95) << ',' << draws.back() << ',' << build << ',' << pipeline.diffuseLimited()
                  << std::endl; // Each row when it is done, to tell which ones another program disturbed.
    }
}
} // namespace denselight
