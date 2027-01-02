// Game code: start here. The window, input and loading code is in host/.
#include "actions.hpp"
#include "host/game.hpp"
#include "host/hud.hpp"
#include "host/state.hpp"
#include "host/world.hpp"
#include "looks.hpp"
#include "moves.hpp"
#include "raster.hpp"
#include "views.hpp"

#include <raysynapse/input/input.hpp>
#include <raysynapse/sound/sound.hpp>

#include <algorithm>
#include <cmath>

using namespace raysynapse;
using glm::vec2, glm::vec3, glm::vec4;

class MyGame final : public host::Game {
    using Look = looks::Look;
    static constexpr float walkSpeed = 4.f, arenaLimit = 14.f; // Speed in m/s. Half the side of the arena in metres.

    gpu::Config config;
    std::filesystem::path content;
    std::unique_ptr<host::World> world; // The ground or the level, and every model in models/, as game.json arranges them.
    std::vector<stage::Object> copies; // Copies of the player, oldest first. Space adds one.
    Moves moves; // Animation of the player: blends Idle, Walk and Turn and turns the head to the camera. See moves.hpp.
    input::Actions player{*host::devices, actions()}; // Keyboard, gamepad and touch. See actions.hpp.
    host::Overlay hud;
    sound::Mixer sounds; // Plays the files in sounds/ by name. See docs/sound.md in the RaySynapse repository.
    sound::Voice motor;
    vec3 position{0}; // World position of the player in metres.
    float heading = .5f, time = 0, resting = 0;
    Look look = looks::standard;
    raster::Controls controls;
    stage::UpdateReport animation;
    float lookTime = 0; // Seconds since the look changed.
    materials::Environment sky = host::makeSky(); // Image-based ambient light, read while the pipeline is constructed.
    std::unique_ptr<gpu::Pipeline> pipeline;
    std::unique_ptr<Views> views; // The follow camera, the cameras of the level and free flight. See views.hpp.

    gpu::Quality quality() const { return raster::prepared(sky, world->stage.scene()); }

  public:
    MyGame(const gpu::Config& config, const std::filesystem::path& content)
        : config(config), content(content), world(std::make_unique<host::World>(content)),
          hud(content), sounds(content / "sounds", {.volume = host::quiet ? 0.f : 1.f}),
          pipeline(std::make_unique<gpu::Pipeline>(world->stage.scene(), config, quality())) {
        raster::select(*pipeline);
        hud.prompts(player);     // {copy} in game.json shows "Space", "A" or "Cross".
        world->start(position, heading); // The level's node with spawn = "player", if it has one.
        views = std::make_unique<Views>(*world, copies);
        views->update({}, *world, position, 0); // draw() can run before the first update().
    }
    gpu::Pipeline& renderer() override { return *pipeline; }
    void inspect(host::StateSnapshot& out) const override { host::fillState(out, *world, observed, moves.stateName(), views->cameras.why()); }
    void state(host::StateWriter& out) const override { out.json("sound", sounds.json()); }
    void choose() override { controls.choose(*pipeline, problem); }

    // ./dev calls this after a model, a shader, a sound or game.json is saved while the game runs.
    // Position, camera and look are kept. An unusable file throws and nothing changes.
    void reload(host::Saved saved) override {
        if (saved == host::Saved::sounds) {
            sounds.reload(); // Takes effect the next time each sound is played.
            return;
        }
        world->reload(content, saved != host::Saved::values); // Unchanged models keep their copies.
        std::erase_if(copies, [&](auto copy) { return !world->stage.alive(copy); }); // Handles of removed models.
        const auto& scene = world->stage.scene();
        if (saved == host::Saved::shaders || raster::needsLobes(*pipeline, scene) || raster::needsReflections(*pipeline, scene))
            controls.reload(pipeline, *world, config, sky);
    }
    // State that survives the restart after a C++ edit. Extend it together with restore().
    std::vector<float> save() const override { return {position.x, position.z, heading, float(look), time}; }
    void restore(std::span<const float> saved) override {
        if (saved.size() == 5)
            position = {saved[0], 0, saved[1]}, heading = saved[2], look = Look(int(saved[3])), time = saved[4];
        views->hero.teleport(position); // Cut the camera instead of easing it. A respawn needs the same call.
    }

    void update(const host::Input& input, float seconds) override {
        player.update();
        controls.update(input, seconds, *pipeline);
        time += seconds;
        lookTime += seconds;
        const auto choose = [&](Do action, Look next) {
            if (player.pressed(action)) {
                look = next;
                lookTime = 0;
                sounds.play("look", {.volume = .5f, .pitch = 1 + .2f * float(next)});
            }
        };
        choose(Do::standard, looks::standard);
        choose(Do::toon, looks::toon);
        choose(Do::dissolve, looks::third(look));
        world->update(input, *pipeline); // Level cameras (key C) and level lights.

        const bool flying = views->flies(input);
        const vec2 move = flying ? vec2(0) : player.stick(Do::move);
        const float speed = glm::length(move), was = heading;
        if (speed > 0) {
            const vec3 way = views->way(move);
            position = glm::clamp(position + way * (walkSpeed * seconds), vec3(-arenaLimit, 0, -arenaLimit),
                                  vec3(arenaLimit, 0, arenaLimit));
            const float turn = std::remainder(std::atan2(way.x, way.z) - heading, glm::two_pi<float>());
            heading += turn * std::min(1.f, 10 * seconds);
            resting = 0;
        } else if ((resting += seconds) > 1) {
            heading += .6f * seconds; // Turntable rotation after one second without input.
        }
        // The copy action puts a copy of the player behind it and removes the oldest of eight. The stage
        // adds and removes models at any time. See docs/stage.md in the RaySynapse repository.
        if (!flying && player.pressed(Do::copy)) {
            const auto& hero = world->models.front();
            const vec3 behind = position - vec3(std::sin(heading), 0, std::cos(heading)) * 1.2f;
            copies.push_back(world->stage.spawn(hero.model, world->placed(hero, behind, heading)));
            (void)world->stage.tint(copies.back(), vec3(.5f, .75f, 1));
            sounds.play("copy", {.at = behind});
            if (copies.size() > 8) {
                (void)world->stage.remove(copies.front());
                copies.erase(copies.begin());
            }
        }
        // Looping motor sound. Its volume and pitch follow the walking speed.
        if (!sounds.playing(motor))
            motor = sounds.play("motor", {.volume = 0, .loop = true, .at = position});
        sounds.volume(motor, .35f * speed, .12f);
        sounds.pitch(motor, .7f + .4f * speed, .2f);
        sounds.move(motor, position);
        views->update(input, *world, position, seconds);
        // The camera sets the direction of a sound and the player its distance. In free flight the camera sets both.
        const auto shot = views->cameras.frame(1, 1);
        sounds.listen(shot.camera, shot.number, flying ? std::nullopt : std::optional(position));
        sounds.update(seconds);
        const vec3 eye = views->cameras.shown().eye;
        const float turning = seconds > 0 ? (heading - was) / seconds : 0; // Radians per second, left positive.
        for (std::size_t i = 0; i < world->models.size(); ++i) {
            auto& model = world->models[i];
            // Procedural hop for a player without animation. Scenery keeps its position from game.json.
            const float hop = model.animated || i ? 0 : std::abs(std::sin(time * 9)) * .08f * speed;
            const vec3 at = i ? model.at : position + vec3(0, hop, 0);
            world->place(model, at, i ? model.turn : heading);
            // The player is first. game.json lists its actions and their clips. Scenery loops its first clip.
            if (i)
                world->loop(model);
            else if (!moves.drive(*world, model, world->placed(model, at, heading), seconds, speed, turning, eye))
                world->play(model, speed > 0 ? "walk" : "idle");
            for (auto& material : world->materials(model))
                looks::apply(material, look, lookTime, model.scale); // See looks.hpp.
        }
        animation = world->animate(seconds); // A rejected pose freezes only the affected copy.
    }

    void draw(unsigned width, unsigned height) override {
        const auto light = raster::lighting(*world);
        auto effects = raster::frame(position, controls.motionFilter, controls.output, *pipeline);
        const auto shot = views->cameras.frame(width, height);
        effects.finish.blur(shot.blur); // No effect unless the shot sets a lens stop or a shutter.
        const render::ViewInput view{.camera = shot.camera, .width = width, .height = height, .time = time,
                                     .sampling = render::Sampling::temporal, .shot = shot.number};
        pipeline->resize(width, height);
        (void)world->stage.sync(*pipeline); // Send what was loaded, spawned or removed before HUD and draw.
        if (!host::quiet && sounds.state().status == sound::Status::blocked) // Until the first user gesture.
            hud.text("Click, tap or press a key for sound", {34, host::Overlay::safeTop}, 18, vec4(1, 1, 1, .8f));
        pipeline->setHud(hud.draw(width, height, time, world->text, controls.motionFilter, animation, problem,
                                  controls.status(*pipeline)));
        observed.draw(*pipeline, view, light, effects, world->stage.policy(), raster::level().cascades);
    }
};

std::unique_ptr<host::Game> host::createGame(const gpu::Config& config, const std::filesystem::path& content) {
    return std::make_unique<MyGame>(config, content);
}
