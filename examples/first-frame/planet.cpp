#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <glm/ext/matrix_transform.hpp>

raysynapse::render::Scene planet() {
    using namespace raysynapse::render;
    MeshBuilder b;
    auto jade = b.material({.name = "Jade", .base = {.17f, .83f, .76f, 1}, .roughness = .24f});
    auto gold = b.material({.name = "Gold", .base = {1, .52f, .14f, 1}, .roughness = .28f, .metallic = .72f});
    auto tilt = glm::rotate(glm::mat4(1), -.35f, glm::vec3(0, 0, 1));
    auto orbit = glm::rotate(tilt, 1.83f, glm::vec3(1, 0, 0));
    b.mesh(sphere(.72f, 96, 48), jade);
    b.mesh(torus(1.13f, .025f, 128), gold, orbit);
    return b.finish();
}

#include "../model-viewer/orrery.hpp"
#include <raysynapse/render/encode.hpp>
#include <raysynapse/render/paths.hpp>
#include <raysynapse/render/renderer.hpp>
#include <iostream>

int main() {
    using namespace raysynapse::render;
    const auto simple = planet();
    const auto full = model_viewer::orrery();
    const ViewInput view{.camera = {{0, 0, 6}, {0, 0, -1}, glm::radians(60.f), 16.f / 9, .1f, 100.f},
                         .width = 1280,
                         .height = 720};
    auto count = [&](const Scene& scene, bool batch) {
        Renderer<> renderer(scene);
        const auto& frame = renderer.prepare(view);
        unsigned calls = 0, objects = 0;
        encodeInstances(
            scene.draws, frame.opaque, batch, [](unsigned, unsigned) {},
            [&](unsigned, unsigned, unsigned, unsigned copies) {
                ++calls;
                objects += copies;
            });
        if (objects != scene.draws.size())
            throw std::runtime_error("Missing or repeated placement");
        return calls;
    };
    if (count(simple, false) != 2 || !full.instanceRuns)
        return 1;
    const auto single = count(full, false);
    const auto batched = count(full, true);
    std::cout << "Pocket Cosmos: " << single << " placements, " << batched << " indexed calls\n";
    if (batched + 143 > single)
        return 1;

    // Unrelated input. Exercise a path and hand-authored mesh together.
    MeshBuilder b;
    const glm::vec3 route[] = {{-1, 0, 0}, {0, 1, 0}, {1, 0, 0}};
    auto chalk = b.material({.name = "Chalk"});
    b.mesh(line(route, .015f), chalk);
    b.mesh(triangles(route), chalk);
    return count(b.finish(), true) == 2 ? 0 : 1;
}
