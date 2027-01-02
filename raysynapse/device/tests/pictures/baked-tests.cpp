// SPDX-License-Identifier: MIT
// The first square has baked vertices. The second uses a per-draw value
// over the neutral tail. A live white lamp tests the fourth shadow channel.
#include "test-scene.hpp"
#include <cstdio>
#include <string>

namespace {
namespace render = raysynapse::render;
namespace gpu = raysynapse::gpu;
namespace fs = std::filesystem;

struct Places : render::ScenePolicy {
    render::BakedLight right{};
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        if (id == 1)
            style.baked = right;
    }
};

void check(const gpu::Config& config, const fs::path& output, bool compact) {
    auto scene = gpu::test::receiverAndBlocker();
    const auto square = scene.vertices;
    scene.vertices.insert(scene.vertices.end(), square.begin(), square.end());
    scene.indices.insert(scene.indices.end(), {4, 5, 6, 4, 6, 7});
    scene.draws[1].firstIndex = 6;
    // The visible left quad straddles two packed pages. Its neighbour
    // starts in the implicit neutral tail, as in the dense control.
    const unsigned first = compact ? 65536u + unsigned(render::BakedStorage::pageRows) - 2 : 0;
    scene.vertices.insert(scene.vertices.begin(), first, square.front());
    for (auto& index : scene.indices)
        index += first;
    for (unsigned i = 0; i < 2; ++i) {
        scene.materials[i].base = glm::vec4(1);
        auto& transform = scene.nodes[i].local;
        transform = glm::mat4(1);
        transform[0][0] = transform[1][1] = .5625f;
        transform[3].x = i ? 1.125f : -1.125f;
    }
    scene.updateWorld();
    const auto view = gpu::test::camera(config);
    const gpu::Lighting light{.clear = {0, 0, 0, 1}, .ambient = glm::vec3(.25f), .radiance = glm::vec3(0)};
    const gpu::Effects effects{.indirect = 0, .reflections = 0, .shadows = false};
    Places places;
    const auto draw = [&](gpu::Pipeline& pipeline, const char* name) {
        pipeline.draw(view, light, effects, places);
        const std::string prefix = compact ? "baked-compact-" : "baked-";
        pipeline.capture(output / (prefix + name + ".png"));
    };
    const glm::vec4 shade{1, 1, 1, 0};
    {
        gpu::Pipeline ordinary(scene, config, {.shadowResolution = 128, .photometric = true});
        draw(ordinary, "off");
    }
    const auto closed = render::bakeLight(glm::vec3(0), 0, shade);
    scene.baked.assign(first + 4, compact ? render::BakedLight{} : closed);
    if (compact && !scene.compactBaked())
        throw std::runtime_error("Expected compact uniform baked light pages");
    gpu::Pipeline pipeline(scene, config, {.shadowResolution = 128, .photometric = true, .bakedLight = true});
    std::printf("Baked light on %s\n", pipeline.adapter().c_str());
    const render::SceneEdit::Range left{first, 4};
    if (compact) {
        // The large, initially white stream can use a zero-stride lamp
        // binding. A single edited quad promotes it without touching its neighbour.
        draw(pipeline, "shared");
        for (unsigned i = 0; i < 4; ++i)
            scene.setBaked(first + i, closed);
        const auto upload = pipeline.edit({.vertices = {&left, 1}});
        std::printf("Lamp masks after the first edit: grew=%d, uploaded=%llu\n", int(upload.grew),
                    static_cast<unsigned long long>(upload.uploaded));
    }
    draw(pipeline, "sky");

    const auto edit = [&] {
        const auto upload = pipeline.edit({.vertices = {&left, 1}});
        if (upload.grew || upload.uploaded != 4 * (sizeof(render::Vertex) + sizeof(render::BakedLight)))
            throw std::runtime_error("Expected four vertices and their baked light to upload in place");
    };
    const auto red = render::bakeLight({1, 0, 0}, 0, shade);
    const auto blue = render::bakeLight({0, 0, 1}, 0, shade);
    scene.setBaked(first, red);
    scene.setBaked(first + 1, blue);
    scene.setBaked(first + 2, blue);
    scene.setBaked(first + 3, red);
    auto invalid = blue;
    invalid.sky = 2;
    if (compact)
        scene.setBaked(0, invalid); // Outside the submitted range. Never referenced by either draw.
    edit();
    if (compact)
        scene.setBaked(0, closed);
    draw(pipeline, "vertices");
    places.right = render::bakeLight({0, 1, 0}, 0, shade);
    draw(pipeline, "draw");
    render::lights::Light lamp{
        .position = {0, 0, 1.5f}, .range = 6, .intensity = glm::vec3(18), .bakedLamp = 3};
    pipeline.setLights({&lamp, 1});
    draw(pipeline, "blocked");
    places.right = render::bakeLight({0, 1, 0}, 0);
    draw(pipeline, "right");
    lamp.bakedLamp = -1;
    pipeline.setLights({&lamp, 1});
    draw(pipeline, "open");
    scene.setBaked(first + 1, invalid);
    try {
        edit();
        throw std::runtime_error("Accepted invalid baked sky visibility");
    } catch (const std::invalid_argument&) {
        scene.setBaked(first + 1, blue);
    }
    draw(pipeline, "rejected");
    pipeline.setLights({});
    places.right = {};
    scene.expandBaked();
    scene.baked.resize(first);
    if (compact && !scene.compactBaked())
        throw std::runtime_error("Expected the shortened baked light stream to stay compact");
    edit();
    draw(pipeline, "neutral");
}
} // namespace

int main(int argc, char** argv) try {
    const auto config = raysynapse::gpu::test::captureConfig(argc, argv);
    check(config, argv[2], false);
    check(config, argv[2], true);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Baked light: %s\n", e.what());
    return 1;
}
