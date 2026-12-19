#pragma once
// Loading, placement and the free camera. Change these when your game needs more.

#include "game.hpp"

#include <engine/animation/skin-range.hpp>
#include <engine/assets/pack.hpp>
#include <engine/render/append.hpp>
#include <engine/materials/environment.hpp>
#include <engine/render/mesh.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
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

// Skeleton, shape keys and clips of one model. The player can also layer clips, aim bones and
// reach for targets. See engine/animation/README.md in the RaySynapse checkout.
struct Motion {
    engine::animation::Actor actor;
    engine::animation::Player player;
};

struct Model {
    std::string name;
    std::uint32_t node = 0; // Move this node. The model stands on it, scaled so its longest side is 1.6 m.
    std::uint32_t firstMaterial = 0, materialCount = 0;
    float scale = 1; // Metres in the world for each unit in the file.
    std::unique_ptr<Motion> motion; // Empty for a model without animation.
    // The actions game.json gives the player, each with its clip number. The build checked them.
    std::vector<std::pair<std::string, int>> actions;

    [[nodiscard]] int clipOf(std::string_view action) const {
        const auto found = std::ranges::find(actions, action, [](const auto& entry) -> std::string_view { return entry.first; });
        return found == actions.end() ? -1 : found->second;
    }
    // Loop the clip of an action and blend into it. Call every frame with the action you want.
    // Only a change has an effect. Add new actions under "player.actions" in game.json.
    void play(std::string_view action, float fadeSeconds = .2f) {
        if (!motion)
            return;
        const int clip = clipOf(action);
        if (clip < 0)
            throw std::runtime_error("No action \"" + std::string(action) + "\" for " + name +
                                     ". Add it under player.actions in game.json.");
        if (clip != motion->player.clip())
            motion->player.play(clip, true, fadeSeconds);
    }
    // Scenery loops the first clip of its file.
    void loop() {
        if (motion && motion->player.clip() != 0)
            motion->player.play(0, true, 0);
    }
};

struct World {
    engine::render::Scene scene;
    std::vector<Model> models;

    void place(const Model& model, glm::vec3 position, float heading) {
        scene.nodes[model.node].local =
            glm::rotate(glm::translate(glm::mat4(1), position), heading, glm::vec3(0, 1, 0));
    }
    // Move every animated model forward. Draw with Effects::packedMotion so they leave no trail.
    void animate(float seconds) {
        for (auto& model : models)
            if (model.motion && !(model.motion->player.advance(seconds) &&
                                  engine::animation::skinRange(scene, model.motion->actor, model.motion->player, true)))
                throw std::runtime_error("Cannot animate " + model.name);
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

struct Fit {
    glm::vec3 foot;
    float size;
};
inline Fit fit(glm::vec3 low, glm::vec3 high) {
    const auto size = high - low;
    return {{(low.x + high.x) / 2, low.y, (low.z + high.z) / 2}, std::max({size.x, size.y, size.z})};
}

inline Fit fit(engine::render::Scene& model) {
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
    return fit(low, high);
}

// Stand on the first frame of the resting clip. Take the largest pose, so a model that grows still fits.
inline Fit fit(Motion& motion, int clip) {
    auto& player = motion.player;
    bool ready = player.bind(motion.actor.rig) && player.play(clip);
    auto pose = motion.actor.rig.vertices;
    Fit result{};
    for (int i = 7; i >= 0 && ready; --i) {
        ready = player.seek(motion.actor.rig.clips[std::size_t(clip)].duration * i / 8) && player.skin(pose);
        const auto now = fit(player.minimum(), player.maximum());
        result = {now.foot, std::max(result.size, now.size)};
    }
    if (!ready)
        throw std::runtime_error("The animation cannot be played");
    return result;
}

// The build imports models/*.glb and lists the results in content/models/list.txt. The player
// named in game.json comes first, followed by its actions as action=clip.
inline World loadWorld(const std::filesystem::path& content) {
    using namespace engine::render;
    World world{makeGround(), {}};
    auto& scene = world.scene;
    std::ifstream list(content / "models/list.txt");
    if (!list)
        throw std::runtime_error("Cannot read the model list. Build the project again.");
    std::vector<std::vector<std::byte>> files;
    for (std::string line; std::getline(list, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        Model model;
        for (std::size_t at = 0; at <= line.size();) {
            const auto end = std::min(line.find('\t', at), line.size());
            const auto part = line.substr(at, end - at);
            const auto equals = part.find('=');
            if (at == 0)
                model.name = part;
            else if (equals != part.npos)
                model.actions.emplace_back(part.substr(0, equals), std::stoi(part.substr(equals + 1)));
            at = end + 1;
        }
        files.push_back(readFile(content / "models" / std::filesystem::path(std::u8string(model.name.begin(), model.name.end()))));
        world.models.push_back(std::move(model));
    }
    // Animated vertices are uploaded every frame and must follow all the fixed ones.
    for (const bool animated : {false, true})
        for (std::size_t i = 0; i < files.size(); ++i) {
            constexpr std::string_view signature = "SKIN0001";
            const auto& bytes = files[i];
            auto& model = world.models[i];
            if (std::ranges::equal(std::span(bytes).first(std::min(bytes.size(), signature.size())),
                                   std::as_bytes(std::span(signature))) != animated)
                continue;
            model.node = std::uint32_t(scene.nodes.size());
            scene.nodes.push_back({model.name, -1});
            scene.nodes.push_back({model.name + " fit", int(model.node)});
            model.firstMaterial = std::uint32_t(scene.materials.size());
            Fit space{};
            if (animated) {
                model.motion = std::make_unique<Motion>();
                auto& actor = model.motion->actor = engine::animation::appendActor(scene, bytes);
                scene.nodes[actor.node].parent = int(model.node + 1);
                for (const auto& [action, clip] : model.actions)
                    if (clip < 0 || std::size_t(clip) >= actor.rig.clips.size())
                        throw std::runtime_error("The model list does not match " + model.name + ". Build the project again.");
                space = fit(*model.motion, std::max(model.clipOf("idle"), 0));
            } else {
                auto still = engine::assets::loadScene(bytes);
                space = fit(still);
                (void)appendStatic(scene, std::move(still), int(model.node + 1));
            }
            model.scale = 1.6f / std::max(space.size, 1e-6f);
            scene.nodes[model.node + 1].local =
                glm::translate(glm::scale(glm::mat4(1), glm::vec3(model.scale)), -space.foot);
            model.materialCount = std::uint32_t(scene.materials.size()) - model.firstMaterial;
        }
    // The second pass gives every vertex a previous position equal to its first one.
    world.animate(0);
    world.animate(0);
    scene.updateWorld();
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
