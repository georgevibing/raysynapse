#include <raysynapse/render/renderer.hpp>
#include <iostream>

namespace render = raysynapse::render;

int main() {
    render::Scene scene;
    scene.nodes = {{"triangle"}};
    scene.materials = {{"paper"}};
    scene.vertices = {
        {{-1, -1, 0}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, {1, 1, 1, 1}},
        {{1, -1, 0}, {0, 0, 1}, {1, 0}, {1, 0, 0, 1}, {1, 1, 1, 1}},
        {{0, 1, 0}, {0, 0, 1}, {.5f, 1}, {1, 0, 0, 1}, {1, 1, 1, 1}},
    };
    scene.indices = {0, 1, 2};
    scene.draws = {{.node = 0,
                    .material = 0,
                    .firstIndex = 0,
                    .indexCount = 3,
                    .minimum = {-1, -1, 0},
                    .maximum = {1, 1, 0}}};
    scene.updateWorld();

    render::Renderer<> renderer(scene);
    render::ViewInput view{
        .camera = {{0, 0, 3}, {0, 0, -1}, glm::radians(60.f), 16.f / 9, .1f, 100.f},
        .width = 1280,
        .height = 720,
    };
    const auto& frame = renderer.prepare(view);
    std::cout << "Opaque draws: " << frame.opaque.size() << '\n';
}
