#include "scene-fx.hpp"
#include <engine/render/bindings.hpp>
#include <engine/render/renderer.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cstring>
#include <iostream>

namespace {
void check(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

void reject(auto call) {
    try {
        call();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Expected invalid scene effect input to fail");
}

void run() {
    using namespace engine::render;
    const glm::vec3 center{-2.914f, .234f, 1.5885f}, volume = center + glm::vec3{0, .5f, 1.f};
    const glm::vec3 eye = center + glm::vec3{0, 0, 3.5f}, forward{0, 0, -1};
    Scene scene;
    scene.nodes.push_back({"Case", -1, glm::translate(glm::mat4{1}, center)});
    scene.materials.push_back({"Leather"});
    scene.draws.push_back({0, 0, 0, 6, {-.31f, -.2f, 0}, {.31f, .2f, 0}});
    for (glm::vec2 p : {glm::vec2{-.31f, -.2f}, {.31f, -.2f}, {.31f, .2f}, {-.31f, .2f}})
        scene.vertices.push_back({{p, 0}, {0, 0, 1}, {0, 0}, {1, 0, 0, 1}, glm::vec4{1}});
    scene.indices = {0, 1, 2, 0, 2, 3};
    scene.updateWorld();
    model_viewer::SceneEffects fx;
    fx.update(scene, eye, forward, 0);
    reject([&] { fx.prepare(scene, center + glm::vec3{0, 0, .005f}, volume); });
    check(scene.vertices.size() == 4 && scene.textures.empty() && scene.draws.size() == 1 &&
              !scene.deform.revision,
          "Off path or failed projection changed scene");
    fx.prepare(scene, center, volume);
    reject([&] { fx.prepare(scene, center, volume); });
    check(scene.draws.size() == 3 && scene.deform.firstDraw == 2 && scene.materials[1].metallic > 0 &&
              scene.materials[2].blend,
          "Expected opaque plate and dynamic alpha draw");
    const auto& tag = scene.draws.at(1);
    check(glm::length(tag.maximum - tag.minimum - glm::vec3{.17f, .09f, 0}) < 1e-5f &&
              std::abs(tag.maximum.z - center.z - .0006f) < 1e-5f,
          "Plate size or surface offset changed");
    for (std::size_t k = 4; k < scene.deform.firstVertex; ++k) {
        const auto& v = scene.vertices[k];
        check(std::abs(v.uv.y - (.5f - (v.position.y - center.y) / .09f)) < 1e-5f, "Top-left image flipped");
    }
    check(scene.textures.size() == 2 && scene.textures[0].levels == 10 && scene.textures[1].levels == 6 &&
              scene.textures[0].bytes.size() == 699052 && scene.textures[1].bytes.size() == 5460,
          "Incomplete mip chain");
    check(scene.textures[1].bytes[3] == 0 && scene.textures[1].bytes[4 * (32 * 16 + 16) + 3] > 250,
          "Visible sprite corners or hollow centre");
    const auto bindings = bindMaterials(scene);
    check(bindings[1][0] == 0 && bindings[2][0] == 1, "Material bindings lost");
    Renderer<> renderer(scene);
    fx.update(scene, eye, forward, 0);
    const auto& frame = renderer.prepare({.camera = {eye, forward, glm::radians(55.f), 16.f / 9.f, .1f, 50.f},
                                          .width = 1280,
                                          .height = 720,
                                          .time = 0});
    check(frame.opaque.size() == 2 && frame.transparent.size() == 1, "Effects missing from rendered frame");
    const auto baseline = scene.vertices;
    const auto indices = scene.indices;
    const auto revision = scene.deform.revision;
    for (unsigned frameId = 1; frameId <= 480; ++frameId) {
        const glm::vec3 direction = frameId % 2 ? forward : -forward;
        fx.update(scene, eye, direction, float(frameId) / 60);
        float previous = std::numeric_limits<float>::max();
        for (std::size_t k = scene.deform.firstVertex; k < scene.vertices.size(); ++k) {
            const auto& v = scene.vertices[k];
            const float depth = glm::dot(v.position - eye, direction);
            check(depth <= previous + 1e-5f, "Particles rendered out of order");
            previous = depth;
            check(glm::all(glm::lessThanEqual(glm::abs(v.position - volume), glm::vec3{2, 1.3f, .75f})),
                  "Mote escaped the culling volume");
        }
    }
    const auto restored = [&] {
        return !std::memcmp(baseline.data(), scene.vertices.data(), sizeof(Vertex) * baseline.size());
    };
    check(!restored() && scene.indices == indices && scene.deform.revision == revision + 480 &&
              scene.vertices.size() == baseline.size(),
          "Dynamic geometry missing, topology changed or revision stale");
    fx.update(scene, eye, forward, 0);
    reject([&] { fx.update(scene, eye, forward, -1); });
    check(restored() && scene.deform.revision == revision + 481, "Reversal did not restore exact geometry");
}
} // namespace

int main() {
    try {
        run();
        std::cout << "Model viewer scene effects passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
