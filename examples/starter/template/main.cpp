// Your game. Change this file first. Window, input and loading code is in host/.
#include "host/game.hpp"
#include "host/world.hpp"
#include "raster.hpp"

#include <engine/text/hud.hpp>

#include <algorithm>
#include <array>
#include <cmath>

using namespace engine;
using glm::vec2, glm::vec3, glm::vec4;

class MyGame final : public host::Game {
    enum Look { standard = -1, toon = 0, dissolve = 1 };

    gpu::Config config;
    std::filesystem::path content;
    std::unique_ptr<host::World> world; // The ground and every .glb in models/, as game.json arranges them.
    std::vector<stage::Object> copies; // Left behind with Space.
    text::Fonts fonts;
    text::Fonts::Id font;
    gpu::Hud hud;
    host::FreeFlight flight;
    vec3 position{0}; // Of the player. WASD moves it.
    float heading = .5f, time = 0, resting = 0;
    Look look = standard;
    float lookTime = 0; // Seconds since the look changed.
    materials::Environment sky = host::makeSky(); // Lights the shadows. The renderer reads it while it draws.
    std::unique_ptr<gpu::Pipeline> pipeline;

    gpu::Quality quality() const {
        auto q = raster::quality(sky);
        q.shaders = {"toon", "dissolve"};
        return q;
    }
    // 0 is whole and 1 is gone. The model burns away and returns.
    float burn() const { return .5f - .5f * std::cos(lookTime * 1.2f); }
    render::Perspective camera(float aspect) const {
        const vec3 eye = position + vec3(0, 2.1f, 4.2f), target = position + vec3(0, .85f, 0);
        return {eye, glm::normalize(target - eye), .75f, aspect, .05f, 120};
    }

  public:
    MyGame(const gpu::Config& config, const std::filesystem::path& content)
        : config(config), content(content), world(std::make_unique<host::World>(content)),
          font(fonts.add(host::readFile(content / "fonts/NotoSans.ttf"))),
          pipeline(std::make_unique<gpu::Pipeline>(world->stage.scene(), config, quality())) {
        // Characters missing from the first font come from the next one.
        fonts.fallback(font, fonts.add(host::readFile(content / "fonts/NotoSansCJK-sample.ttf")));
    }
    gpu::Pipeline& renderer() override { return *pipeline; }
    // The player chose another quality in the browser. The renderer starts again with it.
    void choose() override { host::restartRenderer(pipeline, *world, config, [&] { return quality(); }); }

    // ./dev calls this when you save a model, a shader or game.json while the game runs.
    // Position, camera and look stay. A file that cannot be used throws and nothing changes.
    void reload(host::Saved saved) override {
        world->reload(content, saved != host::Saved::values); // New models arrive without a pause.
        std::erase_if(copies, [&](auto copy) { return !world->stage.alive(copy); }); // Gone with the model they copied.
        if (saved == host::Saved::shaders)
            host::restartRenderer(pipeline, *world, config, [&] { return quality(); });
    }
    // Kept when a C++ edit restarts the game. Add what your game must not lose.
    std::vector<float> save() const override { return {position.x, position.z, heading, float(look), time}; }
    void restore(std::span<const float> saved) override {
        if (saved.size() == 5)
            position = {saved[0], 0, saved[1]}, heading = saved[2], look = Look(int(saved[3])), time = saved[4];
    }

    void update(const host::Input& input, float seconds) override {
        if (raster::switchQuality && input.pressed(host::Key::enter))
            raster::toggle(*pipeline);
        time += seconds;
        lookTime += seconds;
        const auto choose = [&](host::Key key, Look next) {
            if (input.pressed(key)) {
                look = next;
                lookTime = 0;
            }
        };
        choose(host::Key::digit1, standard);
        choose(host::Key::digit2, toon);
        choose(host::Key::digit3, dissolve);

        // Backtick flies the camera. Press it again to return.
        const bool flying = flight.update(input, seconds, camera(1));
        const vec2 move = flying ? vec2(0) : input.move();
        const float speed = glm::length(move);
        if (speed > 0) {
            const vec3 way(move.x, 0, -move.y);
            position = glm::clamp(position + way * (4 * seconds), vec3(-14, 0, -14), vec3(14, 0, 14));
            const float turn = std::remainder(std::atan2(way.x, way.z) - heading, glm::two_pi<float>());
            heading += turn * std::min(1.f, 10 * seconds);
            resting = 0;
        } else if ((resting += seconds) > 1) {
            heading += .6f * seconds; // Show every side while nobody plays.
        }
        // Space puts a copy of the player behind it and removes the oldest of eight. The stage
        // adds and removes models at any time. See docs/stage.md in the RaySynapse repository.
        if (!flying && input.pressed(host::Key::space)) {
            const auto& player = world->models.front();
            const vec3 behind = position - vec3(std::sin(heading), 0, std::cos(heading)) * 1.2f;
            copies.push_back(world->stage.spawn(player.model, world->placed(player, behind, heading)));
            (void)world->stage.tint(copies.back(), vec3(.5f, .75f, 1));
            if (copies.size() > 8) {
                (void)world->stage.remove(copies.front());
                copies.erase(copies.begin());
            }
        }
        for (std::size_t i = 0; i < world->models.size(); ++i) {
            auto& model = world->models[i];
            // The player is first. game.json lists its actions and their clips. Scenery loops its first clip.
            i ? world->loop(model) : world->play(model, speed > 0 ? "walk" : "idle");
            // A player without animation hops instead. Scenery stands where game.json puts it.
            const float hop = model.animated || i ? 0 : std::abs(std::sin(time * 9)) * .08f * speed;
            world->place(model, i ? model.at : position + vec3(0, hop, 0), i ? model.turn : heading);
            for (auto& material : world->materials(model)) {
                material.shader = look;
                material.parameters = look == toon ? vec4(4, .6f, 0, 0) : vec4(burn(), 2.8f * model.scale, 4, 0);
            }
        }
        world->animate(seconds);
    }

    void draw(unsigned width, unsigned height) override {
        (void)fonts.beginFrame();
        hud.clear();
        // Keep each key beside its action and leave room for the longest greeting.
        const bool narrow = width < height;
        const float unit = std::min({float(height) / 720, float(width) / 400, 10.f});
        const auto write = [&](std::u8string_view words, vec2 at, float size, vec4 colour = vec4(1)) {
            const text::Style style{.size = size * unit, .width = float(width) - 2 * at.x * unit};
            if (style.size < 4 || style.width <= 0)
                return; // Too small to read.
            text::draw(hud, fonts, font, words, (at + vec2(0, 2)) * unit, style, {0, 0, 0, .5f});
            text::draw(hud, fonts, font, words, at * unit, style, colour);
        };
        constexpr std::array<std::u8string_view, 6> greetings{u8"Hello!",     u8"Γειά σου!", u8"Привет!",
                                                              u8"こんにちは", u8"你好",      u8"안녕하세요"};
        write(greetings[std::size_t(time / 2) % greetings.size()], {32, 22}, 44);
        for (const auto& line : world->text) // The "text" lines of game.json.
            if (line.shown(narrow))
                write(line.words, line.at, line.size);
        if (!problem.empty()) // ./dev could not use the last save. The game runs on with what it had.
            write(std::u8string(problem.begin(), problem.end()), {34, 560}, 18, {1, .82f, .3f, 1});

        gpu::Lighting light; // Sky and sun come from "scene" in game.json.
        light.clear = vec4(world->sky, 1);
        light.direction = glm::normalize(world->sunToward);
        light.radiance = world->sunLight;
        gpu::Effects effects;
        effects.center = position; // The sun's shadow follows the player.
        effects.extent = 12;
        effects.bias = .01f;
        effects.indirect = effects.bounceRadius = effects.reflections = 0;
        effects.samples = 1;
        effects.packedMotion = true; // Animated models report how they moved, so they leave no trail.
        effects.environmentScale = .6f;
        effects.finish = {.filmic = true, .contrast = 1.05f, .saturation = 1.1f, .bloom = raster::level().bloom};
        const float aspect = float(width) / float(height);
        auto shot = flight.active() ? flight.camera(aspect) : camera(aspect);
        // Keep at least the horizontal field of a 3:5 window as the player turns.
        if (aspect < .6f)
            shot.fovY = 2 * std::atan(.6f * std::tan(shot.fovY * .5f) / aspect);
        const render::ViewInput view{.camera = shot, .width = width, .height = height, .time = time,
                                     .sampling = render::Sampling::temporal};
        pipeline->resize(width, height);
        pipeline->setHud(hud);
        (void)world->stage.sync(*pipeline); // Send what was loaded, spawned or removed since the last frame.
        pipeline->draw(view, light, effects, world->stage.policy());
    }
};

std::unique_ptr<host::Game> host::createGame(const gpu::Config& config, const std::filesystem::path& content) {
    return std::make_unique<MyGame>(config, content);
}
