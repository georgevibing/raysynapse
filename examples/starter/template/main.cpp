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

    host::World world; // The ground and every .glb in models/. game.json names the player.
    text::Fonts fonts;
    text::Fonts::Id font;
    gpu::Hud hud;
    host::FreeFlight flight;
    vec3 position{0}; // Of the player. WASD moves it.
    float heading = .5f, time = 0, resting = 0;
    Look look = standard;
    float lookTime = 0; // Seconds since the look changed.
    gpu::Pipeline pipeline;

    static gpu::Quality quality(const materials::Environment& sky) {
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
        : world(host::loadWorld(content)), font(fonts.add(host::readFile(content / "fonts/NotoSans.ttf"))),
          pipeline(world.scene, config, quality(host::makeSky())) {
        // Characters missing from the first font come from the next one.
        fonts.fallback(font, fonts.add(host::readFile(content / "fonts/NotoSansCJK-sample.ttf")));
    }
    gpu::Pipeline& renderer() override { return pipeline; }

    void update(const host::Input& input, float seconds) override {
        if (raster::switchQuality && input.pressed(host::Key::enter))
            raster::toggle(pipeline);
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
        for (std::size_t i = 0; i < world.models.size(); ++i) {
            auto& model = world.models[i];
            // The player is first. game.json lists its actions and their clips. Scenery loops its first clip.
            i ? model.loop() : model.play(speed > 0 ? "walk" : "idle");
            // A player without animation hops instead. Scenery stands behind it, left and right.
            const float hop = model.motion || i ? 0 : std::abs(std::sin(time * 9)) * .08f * speed;
            const vec3 seat(float((i + 1) / 2) * (i % 2 ? 2.4f : -2.4f), 0, -2);
            world.place(model, i ? seat : position + vec3(0, hop, 0), i ? time * .5f + float(i) : heading);
            for (auto& material : world.materials(model)) {
                material.shader = look;
                material.parameters = look == toon ? vec4(4, .6f, 0, 0) : vec4(burn(), 2.8f * model.scale, 4, 0);
            }
        }
        world.animate(seconds);
    }

    void draw(unsigned width, unsigned height) override {
        (void)fonts.beginFrame();
        hud.clear();
        // Keep each key beside its action and leave room for the longest greeting.
        const bool narrow = width < height;
        const float unit = std::min({float(height) / 720, float(width) / 400, 10.f});
        const auto write = [&](std::u8string_view words, vec2 at, float size) {
            const text::Style style{.size = size * unit, .width = float(width) - 2 * at.x * unit};
            if (style.size < 4 || style.width <= 0)
                return; // Too small to read.
            text::draw(hud, fonts, font, words, (at + vec2(0, 2)) * unit, style, {0, 0, 0, .5f});
            text::draw(hud, fonts, font, words, at * unit, style);
        };
        constexpr std::array<std::u8string_view, 6> greetings{u8"Hello!",     u8"Γειά σου!", u8"Привет!",
                                                              u8"こんにちは", u8"你好",      u8"안녕하세요"};
        write(greetings[std::size_t(time / 2) % greetings.size()], {32, 22}, 44);
        if (narrow) {
            write(u8"WASD move   Backtick fly", {34, 84}, 20);
            write(u8"1 standard   2 toon   3 dissolve", {34, 114}, 20);
        } else {
            write(u8"WASD move   1 standard   2 toon   3 dissolve   ` fly", {34, 88}, 20);
        }
        if (world.models.empty())
            write(u8"Put a .glb file in models/ and run the project again.", {34, narrow ? 154.f : 130.f}, 26);

        gpu::Lighting light;
        light.clear = {.3f, .45f, .7f, 1};
        light.direction = glm::normalize(vec3(.5f, 1, .45f)); // Toward the sun.
        light.radiance = {3.4f, 3.1f, 2.7f};
        gpu::Effects effects;
        effects.center = position; // The sun's shadow follows the player.
        effects.extent = 12;
        effects.bias = .01f;
        effects.indirect = effects.bounceRadius = effects.reflections = 0;
        effects.samples = 1;
        effects.packedMotion = true; // Animated models report how they moved, so they leave no trail.
        effects.environmentScale = .6f;
        effects.finish = {.filmic = true, .contrast = 1.05f, .saturation = 1.1f, .bloom = .15f};
        const float aspect = float(width) / float(height);
        auto shot = flight.active() ? flight.camera(aspect) : camera(aspect);
        // Keep at least the horizontal field of a 3:5 window as the player turns.
        if (aspect < .6f)
            shot.fovY = 2 * std::atan(.6f * std::tan(shot.fovY * .5f) / aspect);
        const render::ViewInput view{.camera = shot, .width = width, .height = height, .time = time,
                                     .sampling = render::Sampling::temporal};
        world.scene.updateWorld();
        pipeline.resize(width, height);
        pipeline.setHud(hud);
        pipeline.draw(view, light, effects);
    }
};

std::unique_ptr<host::Game> host::createGame(const gpu::Config& config, const std::filesystem::path& content) {
    return std::make_unique<MyGame>(config, content);
}
