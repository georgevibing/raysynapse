// Your game. Change this file first. Window, input and loading code is in host/.
#include "host/game.hpp"
#include "host/hud.hpp"
#include "host/world.hpp"
#include "moves.hpp"
#include "raster.hpp"

#include <algorithm>
#include <cmath>

using namespace engine;
using glm::vec2, glm::vec3, glm::vec4;

class MyGame final : public host::Game {
    enum Look { standard = -1, toon = 0, dissolve = 1, wobble = 2 };

    gpu::Config config;
    std::filesystem::path content;
    std::unique_ptr<host::World> world; // The ground and every .glb in models/, as game.json arranges them.
    std::vector<stage::Object> copies; // Left behind with Space.
    Moves moves; // How the player blends Idle, Walk and Turn and follows the camera. See moves.hpp.
    host::Overlay hud;
    host::FreeFlight flight;
    vec3 position{0}; // Of the player. WASD moves it.
    float heading = .5f, time = 0, resting = 0;
    Look look = standard;
    bool motionFilter = false;
    host::OutputSwitch output; // 5 switches HDR, 6 automatic exposure.
    stage::UpdateReport animation;
    float lookTime = 0; // Seconds since the look changed.
    materials::Environment sky = host::makeSky(); // Lights the shadows. The renderer reads it while it draws.
    std::unique_ptr<gpu::Pipeline> pipeline;

    gpu::Quality quality() const {
        auto q = raster::quality(sky);
        q.shaders = {"toon", "dissolve", "wobble"};
        return q;
    }
    // 0 is whole and 1 is gone. The model burns away and returns.
    float burn() const { return .5f - .5f * std::cos(lookTime * 1.2f); }
    static constexpr float reach = .06f; // Of the wobble, per metre of model size.
    render::Perspective camera(float aspect) const {
        const vec3 eye = position + vec3(0, 2.1f, 4.2f), target = position + vec3(0, .85f, 0);
        return {eye, glm::normalize(target - eye), .75f, aspect, .05f, 120};
    }

  public:
    MyGame(const gpu::Config& config, const std::filesystem::path& content)
        : config(config), content(content), world(std::make_unique<host::World>(content)),
          hud(content), pipeline(std::make_unique<gpu::Pipeline>(world->stage.scene(), config, quality())) {
        raster::shadows(*pipeline);
    }
    gpu::Pipeline& renderer() override { return *pipeline; }
    // A preset change rebuilds the renderer with the new shadows.
    void choose() override {
        host::restartRenderer(pipeline, *world, config, [&] { return quality(); });
        raster::shadows(*pipeline);
    }

    // ./dev calls this when you save a model, a shader or game.json while the game runs.
    // Position, camera and look stay. A file that cannot be used throws and nothing changes.
    void reload(host::Saved saved) override {
        world->reload(content, saved != host::Saved::values); // Unchanged models keep their copies.
        std::erase_if(copies, [&](auto copy) { return !world->stage.alive(copy); }); // Gone with the model they copied.
        if (saved == host::Saved::shaders) {
            host::restartRenderer(pipeline, *world, config, [&] { return quality(); });
            raster::shadows(*pipeline);
        }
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
        choose(host::Key::digit5, wobble);
        if (input.pressed(host::Key::digit4)) {
            motionFilter = !motionFilter;
            pipeline->reset(); // A fair comparison starts without history from the other setting.
        }
        output.update(input, seconds);

        // Backtick flies the camera. Press it again to return.
        const bool flying = flight.update(input, seconds, camera(1));
        const vec2 move = flying ? vec2(0) : input.move();
        const float speed = glm::length(move), was = heading;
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
        const vec3 eye = (flying ? flight.camera(1) : camera(1)).eye;
        const float turning = seconds > 0 ? (heading - was) / seconds : 0; // Radians per second, left positive.
        for (std::size_t i = 0; i < world->models.size(); ++i) {
            auto& model = world->models[i];
            // A player without animation hops instead. Scenery stands where game.json puts it.
            const float hop = model.animated || i ? 0 : std::abs(std::sin(time * 9)) * .08f * speed;
            const vec3 at = i ? model.at : position + vec3(0, hop, 0);
            world->place(model, at, i ? model.turn : heading);
            // The player is first. game.json lists its actions and their clips. Scenery loops its first clip.
            if (i)
                world->loop(model);
            else if (!moves.drive(*world, model, world->placed(model, at, heading), seconds, speed, turning, eye))
                world->play(model, speed > 0 ? "walk" : "idle");
            for (auto& material : world->materials(model)) {
                material.shader = look;
                material.parameters = look == toon       ? vec4(4, .6f, 0, 0)
                                      : look == wobble ? vec4(reach * model.scale, 3 / model.scale, 1.5f, 0)
                                                       : vec4(burn(), 2.8f * model.scale, 4, 0);
                // How far wobble.slang can move a vertex. Culling and shadows grow by it.
                material.displacement = look == wobble ? reach * model.scale : 0;
            }
        }
        animation = world->animate(seconds); // A rejected pose freezes only the affected copy.
    }

    void draw(unsigned width, unsigned height) override {
        gpu::Lighting light; // Sky and sun come from "scene" in game.json.
        light.clear = vec4(world->sky, 1);
        light.direction = glm::normalize(world->sunToward);
        light.radiance = world->sunLight;
        gpu::Effects effects;
        effects.center = position; // The sun map follows the player. Cascades follow the camera.
        effects.extent = 12;
        effects.bias = .01f;
        effects.indirect = effects.bounceRadius = effects.reflections = 0;
        effects.samples = 1;
        effects.packedMotion = true; // Animated models report how they moved, so they leave no trail.
        effects.environmentScale = .6f;
        effects.finish = {.filmic = true, .contrast = 1.05f, .saturation = 1.1f, .bloom = raster::level().bloom};
        effects.finish.coverageBloom = effects.guardHistory = motionFilter;
        // Medium and High meter the view (raster.hpp). Mean metering pulls every scene to mid-grey, so a bright
        // scene needs positive compensation: this one meters at EV100 1.57 and was lit for EV100 -0.26, so +1.8 EV.
        effects.exposure = output.exposure(raster::level().autoExposure, 1.8f);
        output.apply(*pipeline);
        const float aspect = float(width) / float(height);
        auto shot = flight.active() ? flight.camera(aspect) : camera(aspect);
        // Keep at least the horizontal field of a 3:5 window as the player turns.
        if (aspect < .6f)
            shot.fovY = 2 * std::atan(.6f * std::tan(shot.fovY * .5f) / aspect);
        const render::ViewInput view{.camera = shot, .width = width, .height = height, .time = time,
                                     .sampling = render::Sampling::temporal};
        pipeline->resize(width, height);
        pipeline->setHud(hud.draw(width, height, time, world->text, motionFilter, animation, problem,
                                  output.status(*pipeline, raster::level().autoExposure)));
        (void)world->stage.sync(*pipeline); // Send what was loaded, spawned or removed since the last frame.
        pipeline->draw(view, light, effects, world->stage.policy());
    }
};

std::unique_ptr<host::Game> host::createGame(const gpu::Config& config, const std::filesystem::path& content) {
    return std::make_unique<MyGame>(config, content);
}
