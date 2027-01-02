#pragma once
// Loading, placement and the free camera. Change them when the game needs more.

#include "game.hpp"

#ifdef GAME_STREAM_MODELS
#include <raysynapse/assets/pages.hpp>
#endif
#include <raysynapse/materials/environment.hpp>
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/stage/level.hpp>
#include <raysynapse/stage/stage.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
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

// A build may rewrite every pack, even if only one file changed. Remember the length and
// an FNV-1a fingerprint of the content without keeping a second copy of the pack in RAM.
struct PackStamp {
    std::size_t bytes = 0;
    std::uint64_t hash = 14695981039346656037ull;
    PackStamp() = default;
    explicit PackStamp(std::span<const std::byte> data) : bytes(data.size()) {
        for (auto b : data)
            hash = (hash ^ std::to_integer<unsigned char>(b)) * 1099511628211ull;
    }
    bool operator==(const PackStamp&) const = default;
};

// Opens the streamed detail that GAME_STREAM_MODELS in CMakeLists.txt stores beside a model or level. Null when it has
// none.
inline std::shared_ptr<raysynapse::render::clusters::Source> openPages([[maybe_unused]] std::filesystem::path file, [[maybe_unused]] const PackStamp& stamp) {
#ifdef GAME_STREAM_MODELS
    file.extension() == ".level" ? file += ".pages" : file.replace_extension(".pages");
#ifdef __EMSCRIPTEN__
    // Fetched from the web host, not from game.data. The address changes with the model, so the browser cache never
    // serves an outdated file.
    std::string address;
    for (const char c : file.relative_path().string())
        address += c == '%' ? "%25" : c == '#' ? "%23" : c == '?' ? "%3F" : std::string(1, c);
    return raysynapse::assets::openPages(address + "?" + std::to_string(stamp.hash));
#else
    if (std::filesystem::exists(file))
        return raysynapse::assets::openPages(file);
#endif
#endif
    return nullptr;
}

// One model of game.json and the copy of it the game shows.
struct Model {
    std::string name;
    PackStamp stamp;
    raysynapse::stage::Model model;   // The file. world.stage.spawn(model.model) adds another copy at any time.
    raysynapse::stage::Object object; // The copy game.json placed. Move, tint, hide or remove it through world.stage.
    float size = 1.6f;   // Size of the longest side in metres.
    float scale = 1;     // Metres in the world for each unit in the file.
    glm::vec3 at{0};     // Position of scenery from game.json. Unused for the player.
    float turn = 0;      // Radians around the vertical.
    glm::vec3 foot{0};   // Resting foot origin in model units, used to recover world placement.
    glm::mat4 fit{1};    // From the file's units to metres, standing on the origin.
    bool animated = false;
    // Actions that game.json gives the player, each with its clip index, validated by the build.
    std::vector<std::pair<std::string, int>> actions;
    std::vector<raysynapse::render::Material> authored; // Materials as the file has them.

    [[nodiscard]] int clipOf(std::string_view action) const {
        const auto found = std::ranges::find(actions, action, [](const auto& entry) -> std::string_view { return entry.first; });
        return found == actions.end() ? -1 : found->second;
    }
};

// A line of text from game.json. Positions are in units of a window 720 tall.
struct Words {
    std::u8string words;
    glm::vec2 at{0};
    float size = 20;
    int when = 0; // 0 always, 1 only in a wide window, 2 only in a narrow one.
    [[nodiscard]] bool shown(bool narrow) const { return when == 0 || (when == 2) == narrow; }
};

// content/models/scene.txt, written by the build from game.json. See publish.mjs in the renderer.
struct Description {
    struct Placed {
        std::string name;
        float size = 1.6f;
        glm::vec3 at{0};
        float turn = 0;
        std::vector<std::pair<std::string, int>> actions;
    };
    struct Finish {
        std::string model, name;
        unsigned mask = 0; // 1 colour, 2 roughness, 4 metallic, 8 glow.
        glm::vec4 colour{1};
        float roughness = 0, metallic = 0;
        glm::vec3 glow{0};
        std::optional<raysynapse::render::Wetting> wetting{};
    };
    glm::vec3 sky{.3f, .45f, .7f}, sunToward{.5f, 1, .45f}, sunLight{3.4f, 3.1f, 2.7f};
    std::vector<Placed> models;
    std::vector<Finish> finishes;
    std::vector<Words> text;
    std::string level; // The level file, from "level" in game.json. Empty without one.
};

inline Description readDescription(const std::filesystem::path& content) {
    std::ifstream in(content / "models/scene.txt");
    Description out;
    std::string line;
    if (!std::getline(in, line) || line.rfind("scene 1", 0) != 0)
        throw std::runtime_error("Cannot read the scene. Build the project again.");
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        std::vector<std::string> part; // Tabs separate the kind, the numbers and the names.
        for (std::size_t at = 0; at <= line.size();) {
            const auto end = std::min(line.find('\t', at), line.size());
            part.push_back(line.substr(at, end - at));
            at = end + 1;
        }
        if (part.size() < 2)
            continue;
        std::istringstream numbers(part[1]);
        std::vector<float> n(std::istream_iterator<float>(numbers), {});
        const auto need = [&](std::size_t count, std::size_t names) {
            if (n.size() != count || part.size() < 2 + names)
                throw std::runtime_error("The scene file is damaged. Build the project again.");
        };
        if (part[0] == "sky") {
            need(3, 0);
            out.sky = {n[0], n[1], n[2]};
        } else if (part[0] == "sun") {
            need(6, 0);
            out.sunToward = {n[0], n[1], n[2]};
            out.sunLight = {n[3], n[4], n[5]};
        } else if (part[0] == "model") {
            need(5, 1);
            Description::Placed placed{part[2], n[0], {n[1], n[2], n[3]}, n[4], {}};
            for (std::size_t i = 3; i < part.size(); ++i)
                if (const auto equals = part[i].find('='); equals != part[i].npos)
                    placed.actions.emplace_back(part[i].substr(0, equals), std::stoi(part[i].substr(equals + 1)));
            out.models.push_back(std::move(placed));
        } else if (part[0] == "material") {
            need(10, 2);
            out.finishes.push_back({part[2], part[3], unsigned(n[0]), {n[1], n[2], n[3], n[4]}, n[5], n[6], {n[7], n[8], n[9]}});
            if (part.size() > 4) { // One digit, a value of raysynapse::render::Wetting.
                if (part[4].size() != 1 || part[4][0] < '0' || part[4][0] > '3')
                    throw std::runtime_error("The scene file is damaged. Build the project again.");
                out.finishes.back().wetting = raysynapse::render::Wetting(part[4][0] - '0');
            }
        } else if (part[0] == "level") {
            need(0, 1);
            out.level = part[2];
        } else if (part[0] == "text") {
            need(4, 1);
            out.text.push_back({std::u8string(part[2].begin(), part[2].end()), {n[1], n[2]}, n[3], int(n[0])});
        }
    }
    return out;
}

// Synthetic environment: a soft sky over a grey floor, for ambient light and reflections.
inline raysynapse::materials::Environment makeSky() {
    constexpr unsigned width = 64, height = 32;
    std::vector<glm::vec3> pixels(width * height);
    for (unsigned y = 0; y < height; ++y) {
        const float up = std::cos((float(y) + .5f) / height * glm::pi<float>()); // 1 overhead, -1 below.
        const auto sky = glm::mix(glm::vec3(.75f, .85f, 1), glm::vec3(.16f, .3f, .62f), std::sqrt(std::max(up, 0.f)));
        const auto color = glm::mix(glm::vec3(.2f, .2f, .19f), sky, glm::smoothstep(-.08f, .06f, up));
        std::fill_n(pixels.begin() + y * width, width, color);
    }
    return raysynapse::materials::bakeEnvironment(width, height, pixels, 32, 64);
}

// Checkerboard tiles that make movement visible.
inline raysynapse::render::Scene makeGround() {
    using namespace raysynapse::render;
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

// The content of the scene. The stage loads, places and removes models while the game runs; no capacity is set in
// advance. See docs/stage.md in the RaySynapse repository.
struct World {
    raysynapse::stage::Stage stage;
    std::vector<Model> models; // The player first, then the scenery.
    // From game.json. ./dev updates them while the game runs. A level with a sun replaces the sun.
    glm::vec3 sky{.3f, .45f, .7f}, sunToward{.5f, 1, .45f}, sunLight{3.4f, 3.1f, 2.7f};
    std::vector<Words> text;
    // The level game.json names, built from levels/ (docs/levels.md). Null without one. Its
    // objects are on the stage, its point and spot lights go to the renderer in light().
    std::unique_ptr<raysynapse::stage::Level> level;
    std::string levelName;
    raysynapse::stage::Object ground; // The tiles. Hidden while a level is shown.
    std::size_t view = 0;         // 0 follows the player. n shows the level's camera n. C cycles.

    // The build imports the models in models/ and levels/*.glb and describes the scene in content/models/scene.txt.
    explicit World(const std::filesystem::path& content) {
        ground = stage.spawn(stage.load(makeGround(), "ground"));
        reload(content, true);
    }

    // Where the level starts the player: its node with the custom property spawn = "player".
    void start(glm::vec3& position, float& heading) const {
        if (!level)
            return;
        for (const auto i : level->having("spawn"))
            if (const auto& node = level->nodes()[i]; node.is("spawn", "player")) {
                const auto facing = glm::mat3(node.world) * glm::vec3(0, 0, 1);
                position = {node.position().x, 0, node.position().z}, heading = std::atan2(facing.x, facing.z);
                return;
            }
    }
    // Sends the point and spot lights of the level. Unchanged lists cost a comparison.
    void light(raysynapse::gpu::Pipeline& pipeline) const {
        pipeline.setLights(level ? level->lights() : std::span<const raysynapse::render::lights::Light>{});
    }
    // C cycles from the player's camera through the cameras of the level and back.
    void nextView() { view = level && level->cameras() ? (view + 1) % (level->cameras() + 1) : 0; }
    // Call once per frame and after a reload or a new renderer. C selects the next camera, and the level lights go to
    // the renderer.
    void update(const Input& input, raysynapse::gpu::Pipeline& pipeline) {
        if (input.pressed(Key::c))
            nextView();
        light(pipeline);
    }
    void look(const Input& input) {
        if (input.pressed(Key::c))
            nextView();
    }
    // Sends what was loaded, spawned or removed since the last call, then the level's lamps.
    auto sync(raysynapse::gpu::Pipeline& pipeline) {
        auto edit = stage.sync(pipeline);
        light(pipeline);
        return edit;
    }
    [[nodiscard]] std::optional<raysynapse::render::Perspective> levelView(float aspect) const {
        if (!level || view == 0 || view > level->cameras())
            return std::nullopt;
        return level->camera(view - 1, aspect);
    }

    // Where a copy of the model stands at a position, turned around the vertical.
    [[nodiscard]] static glm::mat4 placed(const Model& model, glm::vec3 position, float heading) {
        return glm::rotate(glm::translate(glm::mat4(1), position), heading, glm::vec3(0, 1, 0)) * model.fit;
    }
    void place(const Model& model, glm::vec3 position, float heading) {
        (void)stage.move(model.object, placed(model, position, heading));
    }
    // Blends into the clip of an action and loops it. Call it every frame with the current action; only a change has an
    // effect. New actions are added under "player.actions" in game.json.
    void play(const Model& model, std::string_view action, float fadeSeconds = .2f) {
        auto* player = stage.player(model.object);
        if (!player)
            return; // The model has no animation.
        const int clip = model.clipOf(action);
        if (clip < 0)
            throw std::runtime_error("No action \"" + std::string(action) + "\" for " + model.name +
                                     ". Add it under player.actions in game.json.");
        if (clip != player->clip())
            (void)player->play(clip, true, fadeSeconds);
    }
    // Scenery loops the first clip of its file.
    void loop(const Model& model) {
        if (auto* player = stage.player(model.object); player && player->clip() != 0)
            (void)player->play(0, true, 0);
    }
    // Move every animated model forward. Draw with Effects::packedMotion so they leave no trail.
    raysynapse::stage::UpdateReport animate(float seconds) { return stage.update(seconds); }
    // Shared by every copy of the model.
    std::span<raysynapse::render::Material> materials(const Model& model) { return stage.materials(model.model); }

    // Applies a saved model or game.json. With files false only values in game.json changed. New models are loaded
    // beside the old ones first, so an unusable file throws before anything changes.
    void reload(const std::filesystem::path& content, bool files) {
        const auto description = readDescription(content);
        if (!files && restyle(description))
            return;
        // A new or changed level is built beside the old one, so a level that cannot be used
        // throws before anything changed.
        std::unique_ptr<raysynapse::stage::Level> fresh;
        PackStamp stamp;
        bool change = description.level != levelName;
        if (!description.level.empty()) {
            const auto file = content / "models" / std::filesystem::path(std::u8string(description.level.begin(), description.level.end()));
            const auto bytes = readFile(file);
            stamp = PackStamp(bytes);
            if (change || stamp != levelStamp) {
                fresh = std::make_unique<raysynapse::stage::Level>(raysynapse::stage::readLevel(bytes, description.level, openPages(file, stamp)));
                (void)fresh->build(stage);
                change = true;
            }
        }
        std::vector<bool> kept(models.size());
        std::vector<Model> next;
        try {
            next = admit(content, description, kept);
        } catch (...) {
            if (fresh)
                (void)fresh->clear(stage);
            throw;
        }
        for (std::size_t i = 0; i < models.size(); ++i)
            if (!kept[i])
                (void)stage.unload(models[i].model);
        models = std::move(next);
        if (change) {
            if (level)
                (void)level->clear(stage);
            level = std::move(fresh), levelName = description.level, levelStamp = stamp;
            view = level && view <= level->cameras() ? view : 0;
            (void)stage.show(ground, !level);
        }
        (void)restyle(description);
    }

  private:
    PackStamp levelStamp;

    std::vector<Model> admit(const std::filesystem::path& content, const Description& description,
                             std::vector<bool>& kept) {
        // Match repeated placements of a file in order. Never give two placements the same object.
        std::unordered_map<std::string_view, std::vector<std::size_t>> previous;
        for (std::size_t i = models.size(); i-- > 0;)
            previous[models[i].name].push_back(i);
        std::vector<Model> next;
        next.reserve(description.models.size());
        std::vector<raysynapse::stage::Model> added;
        added.reserve(description.models.size());
        try {
            for (const auto& placed : description.models) {
                const auto file = std::filesystem::path(std::u8string(placed.name.begin(), placed.name.end()));
                const auto bytes = readFile(content / "models" / file);
                const PackStamp stamp(bytes);
                auto& model = next.emplace_back();
                auto& indices = previous[placed.name];
                if (!indices.empty()) {
                    const auto i = indices.back();
                    indices.pop_back();
                    if (models[i].stamp == stamp && stage.alive(models[i].object)) {
                        model = models[i]; // Retain playback, the Space copies and their handles.
                        kept[i] = true;
                        if (model.size == placed.size && model.actions == placed.actions)
                            continue;
                    }
                }
                model.name = placed.name, model.size = placed.size, model.actions = placed.actions;
                if (!stage.loaded(model.model)) {
                    model.stamp = stamp;
                    model.model = stage.load(bytes, model.name, openPages(content / "models" / file, stamp));
                    added.push_back(model.model);
                    model.animated = stage.animated(model.model);
                }
                const int clips = int(stage.clips(model.model));
                for (const auto& [action, clip] : model.actions)
                    if (clip < 0 || clip >= clips)
                        throw std::runtime_error("The model list does not match " + model.name + ". Build the project again.");
                glm::vec3 low, high;
                (void)stage.bounds(model.model, low, high);
                Fit space = fit(low, high);
                // Place the feet by the first frame of the idle clip. Scale by the largest of eight poses of that clip,
                // so that a model that grows in it still fits.
                const int rest = std::max(model.clipOf("idle"), 0);
                for (int i = 7; i >= 0 && clips; --i) {
                    if (!stage.bounds(model.model, rest, stage.duration(model.model, rest) * i / 8, low, high))
                        throw std::runtime_error("The idle clip of " + model.name + " does not fit its skeleton. Export the model again.");
                    const auto now = fit(low, high);
                    space = {now.foot, i == 7 ? now.size : std::max(space.size, now.size)};
                }
                model.scale = model.size / std::max(space.size, 1e-6f);
                model.foot = space.foot;
                model.fit = glm::translate(glm::scale(glm::mat4(1), glm::vec3(model.scale)), -space.foot);
                if (!stage.alive(model.object)) {
                    model.object = stage.spawn(model.model, model.fit);
                    const auto materials = stage.materials(model.model);
                    model.authored.assign(materials.begin(), materials.end());
                }
            }
        } catch (...) {
            for (const auto model : added)
                (void)stage.unload(model);
            throw;
        }
        return next;
    }
    // Take the values that need no new geometry: sky, sun, text, positions and material values.
    // False when the models themselves changed and have to be loaded again.
    bool restyle(const Description& d) {
        if (d.models.size() != models.size() || d.level != levelName)
            return false;
        for (std::size_t i = 0; i < models.size(); ++i)
            if (d.models[i].name != models[i].name || d.models[i].size != models[i].size || d.models[i].actions != models[i].actions)
                return false;
        sky = d.sky, sunToward = d.sunToward, sunLight = d.sunLight, text = d.text;
        if (level && level->sun()) // First directional light of the level, in lux.
            sunToward = level->sun()->toward, sunLight = level->sun()->light;
        for (std::size_t i = 0; i < models.size(); ++i)
            models[i].at = d.models[i].at, models[i].turn = d.models[i].turn;
        for (auto& model : models) {
            const auto materials = stage.materials(model.model);
            for (std::size_t m = 0; m < materials.size(); ++m) {
                auto& material = materials[m];
                const auto& from = model.authored[m];
                material.base = from.base, material.roughness = from.roughness, material.metallic = from.metallic,
                material.emissive = from.emissive, material.wetting = from.wetting;
                for (const auto& finish : d.finishes) {
                    if (finish.model != model.name || finish.name != material.name)
                        continue;
                    if (finish.mask & 1)
                        material.base = finish.colour;
                    if (finish.mask & 2)
                        material.roughness = finish.roughness;
                    if (finish.mask & 4)
                        material.metallic = finish.metallic;
                    if (finish.mask & 8)
                        material.emissive = finish.glow;
                    if (finish.wetting)
                        material.wetting = *finish.wetting;
                }
            }
        }
        return true;
    }
};

// A saved shader is compiled into the renderer, so the renderer is recreated for the same stage. A window supports one
// renderer at a time, so the old one is destroyed first.
template <class MakeQuality>
void restartRenderer(std::unique_ptr<raysynapse::gpu::Pipeline>& pipeline, World& world, const raysynapse::gpu::Config& config,
                     MakeQuality&& quality) {
    pipeline.reset();
    try {
        pipeline = std::make_unique<raysynapse::gpu::Pipeline>(world.stage.scene(), config, quality());
    } catch (const std::exception& error) {
        throw Lost(error.what()); // No renderer is left. The game closes with this message.
    }
}

// Free flight. Backtick toggles it from the current view, WASD moves, Q and E change the height and dragging looks
// around.
class FreeFlight {
    bool on = false;
    glm::vec3 eye{0};
    float yaw = 0, pitch = 0;

    [[nodiscard]] glm::vec3 forward() const {
        return {std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw)};
    }

  public:
    [[nodiscard]] bool active() const { return on; }
    bool update(const Input& input, float seconds, const raysynapse::render::Perspective& from) {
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
    [[nodiscard]] raysynapse::render::Perspective camera(float aspect) const {
        return {eye, forward(), .9f, aspect, .05f, 120};
    }
};
} // namespace host
