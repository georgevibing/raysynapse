#pragma once
// Loading, placement and the free camera. Change these when your game needs more.

#include "game.hpp"

#include <engine/assets/pack.hpp>
#include <engine/render/append.hpp>
#include <engine/materials/environment.hpp>
#include <engine/render/mesh.hpp>

#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace host {
inline std::vector<std::byte> readFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("Cannot read " + path.filename().string() + ". Build the project again.");
    const std::vector<char> raw(std::istreambuf_iterator<char>(in), {});
    const auto bytes = std::as_bytes(std::span(raw));
    return {bytes.begin(), bytes.end()};
}

struct Model {
    std::string name;
    std::uint32_t node = 0; // Move this node. The model stands on it, scaled so its longest side is 1.6 m.
    std::uint32_t firstMaterial = 0, materialCount = 0;
};

struct World {
    engine::render::Scene scene;
    std::vector<Model> models;

    void place(const Model& model, glm::vec3 position, float heading) {
        scene.nodes[model.node].local =
            glm::rotate(glm::translate(glm::mat4(1), position), heading, glm::vec3(0, 1, 0));
    }
    std::span<engine::render::Material> materials(const Model& model) {
        return std::span(scene.materials).subspan(model.firstMaterial, model.materialCount);
    }
};

// A soft sky over a grey floor. It lights shadows and gives metal something to reflect.
inline engine::materials::Environment makeSky() {
    constexpr unsigned width = 64, height = 32;
    std::vector<glm::vec3> pixels(width * height);
    for (unsigned y = 0; y < height; ++y) {
        const float up = std::cos((float(y) + .5f) / height * glm::pi<float>()); // 1 overhead, -1 below.
        const auto sky = glm::mix(glm::vec3(.75f, .85f, 1), glm::vec3(.16f, .3f, .62f), std::sqrt(std::max(up, 0.f)));
        const auto color = glm::mix(glm::vec3(.2f, .2f, .19f), sky, glm::smoothstep(-.08f, .06f, up));
        std::fill_n(pixels.begin() + y * width, width, color);
    }
    return engine::materials::bakeEnvironment(width, height, pixels, 32, 64);
}

// Square tiles in two tones, so movement is visible.
inline engine::render::Scene makeGround() {
    using namespace engine::render;
    constexpr int half = 10;
    constexpr float size = 2;
    MeshBuilder builder;
    for (const int tone : {0, 1}) {
        Geometry tiles;
        for (int z = -half; z < half; ++z)
            for (int x = -half; x < half; ++x) {
                if (((x + z) & 1) != tone)
                    continue;
                const auto first = std::uint32_t(tiles.vertices.size());
                for (const glm::vec2 corner : {glm::vec2(0, 0), glm::vec2(0, 1), glm::vec2(1, 1), glm::vec2(1, 0)})
                    tiles.vertices.push_back({{(float(x) + corner.x) * size, 0, (float(z) + corner.y) * size},
                                              {0, 1, 0},
                                              corner,
                                              {1, 0, 0, 1},
                                              glm::vec4(1)});
                for (const unsigned i : {0u, 1u, 2u, 0u, 2u, 3u})
                    tiles.indices.push_back(first + i);
            }
        const float shade = tone ? .27f : .36f;
        const auto finish =
            builder.material({.name = "Ground", .base = {shade, shade * 1.05f, shade, 1}, .roughness = .9f});
        builder.mesh(std::move(tiles), finish);
    }
    return builder.finish();
}

// CMake imports models/*.glb and lists the results in content/models/list.txt.
inline World loadWorld(const std::filesystem::path& content) {
    using namespace engine::render;
    World world{makeGround(), {}};
    std::ifstream list(content / "models/list.txt");
    if (!list)
        throw std::runtime_error("Cannot read the model list. Build the project again.");
    for (std::string name; std::getline(list, name);) {
        if (!name.empty() && name.back() == '\r')
            name.pop_back();
        if (name.empty())
            continue;
        auto model = engine::assets::loadScene(content / "models" /
                                               std::filesystem::path(std::u8string(name.begin(), name.end())));
        model.updateWorld();
        glm::vec3 low(std::numeric_limits<float>::max()), high(-low);
        for (const auto& draw : model.draws)
            for (int corner = 0; corner < 8; ++corner) {
                const glm::vec3 p(corner & 1 ? draw.maximum.x : draw.minimum.x,
                                  corner & 2 ? draw.maximum.y : draw.minimum.y,
                                  corner & 4 ? draw.maximum.z : draw.minimum.z);
                const auto q = glm::vec3(model.nodes[draw.node].world * glm::vec4(p, 1));
                low = glm::min(low, q);
                high = glm::max(high, q);
            }
        const auto size = high - low;
        const float scale = 1.6f / std::max({size.x, size.y, size.z, 1e-6f});
        const glm::vec3 foot((low.x + high.x) / 2, low.y, (low.z + high.z) / 2);
        auto& nodes = world.scene.nodes;
        const auto pivot = std::uint32_t(nodes.size());
        nodes.push_back({name, -1});
        nodes.push_back({name + " fit", int(pivot),
                         glm::translate(glm::scale(glm::mat4(1), glm::vec3(scale)), -foot)});
        const auto range = appendStatic(world.scene, std::move(model), int(pivot + 1));
        world.models.push_back({name, pivot, range.firstMaterial, range.materialCount});
    }
    world.scene.updateWorld();
    return world;
}

// Backtick flies from the current view and back. WASD moves, Q and E change height, dragging looks.
class FreeFlight {
    bool on = false;
    glm::vec3 eye{0};
    float yaw = 0, pitch = 0;

    [[nodiscard]] glm::vec3 forward() const {
        return {std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw)};
    }

  public:
    [[nodiscard]] bool active() const { return on; }
    bool update(const Input& input, float seconds, const engine::render::Perspective& from) {
        if (input.pressed(Key::backtick)) {
            on = !on;
            eye = from.eye;
            yaw = std::atan2(from.forward.x, -from.forward.z);
            pitch = std::asin(std::clamp(from.forward.y, -1.f, 1.f));
        }
        if (!on)
            return false;
        yaw += input.look.x;
        pitch = std::clamp(pitch + input.look.y, -1.5f, 1.5f);
        const auto move = input.move();
        const float rise = float(input.down(Key::e)) - float(input.down(Key::q));
        const auto way = glm::vec3(std::cos(yaw), 0, std::sin(yaw)) * move.x + forward() * move.y +
                         glm::vec3(0, rise, 0);
        eye += way * ((input.down(Key::shift) ? 15.f : 5.f) * seconds);
        return true;
    }
    [[nodiscard]] engine::render::Perspective camera(float aspect) const {
        return {eye, forward(), .9f, aspect, .05f, 120};
    }
};
} // namespace host
