// SPDX-License-Identifier: MIT
// Sound Walk: a small yard to listen to. The starter's robot rolls over grass, stone and wood past a
// fire, a hall that echoes, a drone that flies by and a sentry that changes the music. The window,
// keyboard and web page are the starter's (host/). The sound is RaySynapse::sound: docs/sound.md.
#include "host/game.hpp"
#include "host/state.hpp"
#include "host/world.hpp"
#include "raster.hpp"

#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <raysynapse/sound/sound.hpp>
#include <raysynapse/text/hud.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>

using namespace raysynapse;
using glm::vec2, glm::vec3, glm::vec4, glm::mat4;

namespace {
constexpr float walkSpeed = 5, turnSpeed = 2.2f; // Metres and radians a second.
constexpr float yard = 26;                       // Half its side, in metres.

struct Box {
    vec3 low, high;
};
// The hall: four walls, a door in the one that faces the start, and a roof.
constexpr vec3 door{0, 1.2f, -12};
constexpr std::array walls{Box{{-8, 0, -24}, {8, 4, -23.6f}}, Box{{-8, 0, -24}, {-7.6f, 4, -12}}, Box{{7.6f, 0, -24}, {8, 4, -12}},
                           Box{{-8, 0, -12.2f}, {-1.4f, 4, -11.8f}}, Box{{1.4f, 0, -12.2f}, {8, 4, -11.8f}},
                           Box{{-1.4f, 2.6f, -12.2f}, {1.4f, 4, -11.8f}}, Box{{-8.3f, 4, -24.3f}, {8.3f, 4.2f, -11.5f}}};
constexpr vec3 fireAt{-10, .7f, 0}, radioAt{5.5f, 1.1f, -21}, dripAt{-6, .1f, -21}, sentryAt{15, 1.6f, 2};

// The share of the way from a to b that is free. 1: nothing is in between.
float freeWay(vec3 a, vec3 b) {
    float nearest = 1;
    for (const auto& w : walls) {
        const vec3 way = b - a;
        float from = 0, to = nearest;
        for (int k = 0; k < 3 && from <= to; ++k) {
            if (std::abs(way[k]) < 1e-6f) {
                if (a[k] < w.low[k] || a[k] > w.high[k])
                    from = 2;
                continue;
            }
            const float p = (w.low[k] - a[k]) / way[k], q = (w.high[k] - a[k]) / way[k];
            from = std::max(from, std::min(p, q)), to = std::min(to, std::max(p, q));
        }
        if (from <= to)
            nearest = std::min(nearest, from);
    }
    return nearest;
}
bool inside(vec3 p) {
    return p.x > -7.6f && p.x < 7.6f && p.z > -23.6f && p.z < -12;
}
const char* ground(vec3 p) {
    return inside(p) ? "wood" : std::abs(p.x) < 2 || std::abs(p.z - 2) < 1.5f ? "stone" : "grass";
}
vec3 facing(float heading) {
    return {std::sin(heading), 0, std::cos(heading)};
}

render::Scene makeYard() {
    render::MeshBuilder b;
    const auto put = [&](vec3 low, vec3 high, render::MeshBuilder::MaterialId finish) {
        const vec3 size = high - low;
        (void)b.mesh(render::box(size.x, size.y, size.z), finish, glm::translate(mat4(1), (low + high) / 2.f));
    };
    const auto grass = b.material({.name = "Grass", .base = {.1f, .19f, .07f, 1}, .roughness = .95f});
    const std::array stone{b.material({.name = "Stone", .base = {.36f, .35f, .33f, 1}, .roughness = .8f}), b.material({.name = "Darker stone", .base = {.28f, .27f, .26f, 1}, .roughness = .85f})};
    const std::array wood{b.material({.name = "Wood", .base = {.33f, .19f, .1f, 1}, .roughness = .6f}), b.material({.name = "Darker wood", .base = {.26f, .14f, .07f, 1}, .roughness = .65f})};
    const auto plaster = b.material({.name = "Plaster", .base = {.62f, .55f, .47f, 1}, .roughness = .9f});
    const auto dark = b.material({.name = "Iron", .base = {.08f, .08f, .09f, 1}, .roughness = .5f});
    const auto glow = b.material({.name = "Embers", .base = {1, .4f, .1f, 1}, .emissive = {14, 4.2f, .8f}});
    const auto red = b.material({.name = "Beacon", .base = {1, .1f, .1f, 1}, .emissive = {9, .5f, .4f}});
    const auto blue = b.material({.name = "Dial", .base = {.2f, .6f, 1, 1}, .emissive = {.6f, 2.4f, 5}});
    put({-yard - 4, -.4f, -yard - 4}, {yard + 4, 0, yard + 4}, grass);
    for (int i = -12; i < int(yard); ++i) // Slabs of one metre. The wheels clack at each joint.
        put({-2, 0, i}, {2, .03f, i + 1}, stone[unsigned(i & 1)]);
    for (int i = -int(yard); i < int(yard); ++i)
        if (i < -2 || i >= 2)
            put({i, 0, .5f}, {i + 1, .03f, 3.5f}, stone[unsigned(i & 1)]);
    for (int i = 0; i < 19; ++i)
        put({-7.6f + .8f * float(i), 0, -23.6f}, {-6.8f + .8f * float(i), .04f, -12}, wood[unsigned(i & 1)]);
    for (const auto& w : walls)
        put(w.low, w.high, plaster);
    put({-10.6f, 0, -.6f}, {-9.4f, .5f, .6f}, dark), put({-10.45f, .5f, -.45f}, {-9.55f, .62f, .45f}, glow);
    put({5, 0, -21.4f}, {6, .8f, -20.6f}, wood[1]), put({5.1f, .8f, -21.2f}, {5.9f, 1.3f, -20.8f}, dark), put({5.2f, 1, -20.8f}, {5.8f, 1.2f, -20.78f}, blue);
    put({14.7f, 0, 1.7f}, {15.3f, 1.3f, 2.3f}, dark);
    (void)b.mesh(render::sphere(.3f), red, glm::translate(mat4(1), sentryAt));
    return b.finish();
}
render::Scene makeDrone() {
    render::MeshBuilder b;
    const auto dark = b.material({.name = "Hull", .base = {.12f, .13f, .15f, 1}, .roughness = .35f});
    const auto light = b.material({.name = "Light", .base = {.4f, 1, .6f, 1}, .emissive = {1, 6, 2.4f}});
    (void)b.mesh(render::box(.7f, .25f, 1), dark);
    for (const vec2 at : {vec2(-.7f, -.6f), vec2(.7f, -.6f), vec2(-.7f, .6f), vec2(.7f, .6f)})
        (void)b.mesh(render::cylinder(.38f, .38f, .05f), dark, glm::translate(mat4(1), vec3(at.x, .15f, at.y)));
    (void)b.mesh(render::sphere(.12f), light, glm::translate(mat4(1), vec3(0, -.1f, .5f)));
    return b.finish();
}

// Everything that is heard.
struct Walk {
    const sound::Driven wheels{{.file = "roll/grass", .volume = {{{0, 0}, {walkSpeed, .5f}}}, .pitch = {{{0, .7f}, {walkSpeed, 1.1f}}}}};
    const sound::Driven rotors{{.file = "drone-low", .volume = {{{3000, .8f}, {7000, .3f}}}, .pitch = {{{3000, .8f}, {7000, 1.5f}}}},
                               {.file = "drone-high", .volume = {{{3000, .05f}, {7000, .6f}}}, .pitch = {{{3000, .7f}, {7000, 1.4f}}}}};
    const sound::Music calm{.layers = {{"music/pad"}, {"music/plucks", 0}, {"music/drums", 0}}, .tempo = 120}, fight{.layers = {{"music/fight"}}, .tempo = 120};
    sound::Voice roll, drone;
    const char* under = "";
    float untilJoint = 0, untilDrip = 1;

    void start(sound::Mixer& sounds) {
        for (const char* name : {"stone/clack", "wood/clack", "drip", "spark"})
            (void)sounds.vary(name);
        for (const char* name : {"clap", "message"})
            (void)sounds.load(name);
        sounds.limit("spark", {.copies = 24}); // The nearest 24 are audible.
        sounds.level(sound::groups::music, -26);
        (void)sounds.duck(sound::groups::music, sound::groups::speech);
        (void)sounds.duck(sound::groups::effects, sound::groups::speech, {.volume = .6f});
        (void)sounds.hold(sound::groups::effects, sound::decibels(-5)); // Keeps claps and sparks from triggering the limiter for the music.
        sounds.rooms({{.at = {0, 2, -18}, .half = {7.6f, 2, 5.8f}, .blend = 2, .room = {.seconds = 2.6f, .volume = .5f, .treble = 4500, .size = 14}}});
        sounds.walls([](const vec3& from, const vec3& to) {
            if (freeWay(from, to) >= 1)
                return sound::Barrier{};
            // The sound path between inside and outside goes through the door.
            const bool open = freeWay(from, door) >= 1 && freeWay(door, to) >= 1;
            return sound::Barrier{.direct = 1, .echo = .6f, .through = open ? std::optional(door) : std::nullopt};
        });
        (void)sounds.play("fire", {.volume = .9f, .loop = true, .at = fireAt, .space = {.close = 3, .reach = 40}});
        (void)sounds.play("radio", {.volume = .8f, .loop = true, .at = radioAt, .space = {.close = 4, .reach = 50}});
        (void)sounds.play("beacon", {.volume = .7f, .loop = true, .at = sentryAt, .space = {.close = 2, .reach = 26}});
        drone = sounds.drive(rotors, 3000, {.volume = .9f, .at = vec3(0, 6, 20), .space = {.close = 7, .reach = 90, .doppler = 1}});
    }
    void update(sound::Mixer& sounds, vec3 player, float speed, vec3 flies, float revs, float seconds) {
        // The wheels: a loop for each ground, and a clack for each joint.
        if (const char* now = ground(player); now != under) {
            (void)sounds.stop(roll, .1f);
            auto here = wheels;
            here[0].file = std::string("roll/") + now;
            roll = sounds.drive(here, speed, {.fade = .1f, .at = player});
            under = now;
        }
        (void)sounds.drive(roll, speed), (void)sounds.move(roll, player);
        if (std::string_view(under) != "grass" && (untilJoint -= speed * seconds) <= 0) {
            (void)sounds.play(std::string(under) + "/clack", {.volume = .25f + .06f * speed, .at = player});
            untilJoint = std::string_view(under) == "wood" ? .8f : 1.f;
        }
        (void)sounds.drive(drone, revs), (void)sounds.move(drone, flies);
        if ((untilDrip -= seconds) <= 0) {
            (void)sounds.play("drip", {.volume = .7f, .at = dripAt});
            untilDrip = .9f + .6f * std::abs(std::sin(dripAt.x + float(++drips) * 2.4f));
        }
        // The music follows the way to the sentry, and changes on the bar.
        const float metres = glm::distance(player, vec3(sentryAt.x, 0, sentryAt.z));
        const bool close = metres < 5;
        sounds.music(close ? fight : calm, {.fade = .4f});
        if (!close) {
            (void)sounds.layer(1, glm::clamp((22 - metres) / 8, 0.f, 1.f));
            (void)sounds.layer(2, glm::clamp((14 - metres) / 6, 0.f, 1.f));
        }
    }
    unsigned drips = 0;
};
} // namespace

class SoundWalk final : public host::Game {
    stage::Stage stage;
    stage::Object hero{}, drone{};
    host::FreeFlight flight;
    mat4 fit{1};
    text::Fonts fonts;
    text::Fonts::Id font;
    gpu::Hud hud;
    sound::Mixer sounds;
    Walk heard;
    materials::Environment sky = host::makeSky();
    std::unique_ptr<gpu::Pipeline> pipeline;
    gpu::Config config;
    vec3 position{0, 0, 12}, flies{0, 6, 24};
    float heading = glm::pi<float>(), time = 0, reach = 5, storm = 0;
    int ears = 0; // As Headphones: by itself, on, off.
    bool names = false, moving = false;

    mat4 placed(vec3 at, float turn) const { return glm::rotate(glm::translate(mat4(1), at), turn, vec3(0, 1, 0)) * fit; }
    render::Perspective camera(float aspect) const {
        const vec3 target = position + vec3(0, 1.3f, 0), eye = target + (vec3(0, 1.5f, 0) - facing(heading) * 5.f) * (reach / 5);
        return {eye, glm::normalize(target - eye), .95f, aspect, .1f, 160};
    }
    // Hint for the current place.
    const char* hint() const {
        if (inside(position))
            return "Clap with Space and hear the hall answer. The radio stands at the back on the right.";
        if (glm::distance(position, vec3(fireAt.x, 0, fireAt.z)) < 7)
            return "Turn around at the fire. It stays where it is, and press 3 for headphones.";
        if (position.x > 3)
            return glm::distance(position, vec3(sentryAt.x, 0, sentryAt.z)) < 5 ? "The fight begins on the next bar. Roll away and it calms down." : "The music rises on the way to the red sentry.";
        return position.z < -6 ? "The radio is dull behind the wall and clear in front of the door." : "A fire is on the left, a hall that echoes ahead and a sentry on the right.";
    }
    void write(const render::Perspective& view, unsigned width, unsigned height) {
        hud.clear();
        (void)fonts.beginFrame();
        const float unit = std::min(float(height) / 720, float(width) / 760);
        const auto line = [&](std::string_view words, vec2 at, float size, vec4 colour = vec4(1)) {
            const text::Style style{.size = size * unit, .width = float(width) - at.x * unit};
            if (style.size < 4 || style.width <= 0)
                return; // Too small to read.
            text::draw(hud, fonts, font, words, (at + vec2(0, 2)) * unit, style, {0, 0, 0, .5f});
            text::draw(hud, fonts, font, words, at * unit, style, colour);
        };
        const auto s = sounds.state();
        const float low = float(height) / unit;
        line("Sound Walk", {32, 22}, 36);
        line(hint(), {34, 74}, 18);
        std::string headphones = ears == 1 ? "3 headphones (on)" : ears == 2 ? "3 headphones (off)" : s.headphones ? "3 headphones (found)" : "3 headphones (none found)";
        line("W S roll   A D turn   Space clap   1 message   2 sparks   " + headphones + "   4 names", {34, low - 42}, 18);
        if (!host::quiet && s.status == sound::Status::blocked)
            line("Press a key or click for sound", {34, 104}, 26, {1, .8f, .35f, 1});
        else if (s.status == sound::Status::silent || s.status == sound::Status::failed)
            line("No sound. " + std::string(s.reason), {34, 104}, 20, {1, .8f, .35f, 1});
        if (!problem.empty())
            line(problem, {34, low - 72}, 18, {1, .82f, .3f, 1});
        if (!names)
            return;
        float row = 140;
        std::string before;
        for (const auto& v : sounds.voices()) {
            const auto spot = v.at ? view.project(*v.at) : std::nullopt;
            const auto level = std::to_string(int(std::lround(v.level))) + " dB";
            if (v.heard && spot && spot->inside && spot->uv.x * float(width) > 330 * unit)
                line(v.file + "  " + level, spot->uv * vec2(width, height) / unit, 16, {.6f, 1, .7f, 1});
            else if (row < low - 90 && std::exchange(before, v.file + v.why) != v.file + v.why)
                line(v.file + "  " + (v.heard ? level : v.why), {34, row}, 15, v.heard ? vec4(1) : vec4(1, .75f, .4f, 1)), row += 20;
        }
    }
    void restart() {
        pipeline.reset();
        auto q = raster::quality(sky, stage.scene());
        q.skinning = stage.skinning();
        pipeline = std::make_unique<gpu::Pipeline>(stage.scene(), config, q);
        raster::shadows(*pipeline);
    }

  public:
    SoundWalk(const gpu::Config& c, const std::filesystem::path& content)
        : font(fonts.add(host::readFile(content / "fonts/NotoSans.ttf"))), sounds(content / "sounds", {.volume = host::quiet ? 0.f : 1.f}), config(c) {
        (void)stage.spawn(stage.load(makeYard(), "Yard"));
        drone = stage.spawn(stage.load(makeDrone(), "Drone"));
        const auto robot = stage.load(host::readFile(content / "robot.rig"), "Robot");
        vec3 low, high;
        if (!stage.bounds(robot, stage.clip(robot, "Idle"), 0, low, high))
            throw std::runtime_error("robot.rig has no clip called Idle");
        fit = glm::scale(mat4(1), vec3(1.3f / (high.y - low.y))) * glm::translate(mat4(1), -vec3((low.x + high.x) / 2, low.y, (low.z + high.z) / 2));
        hero = stage.spawn(robot, placed(position, heading));
        (void)stage.play(hero, "Idle");
        restart();
        heard.start(sounds);
    }
    gpu::Pipeline& renderer() override { return *pipeline; }
    void choose() override { restart(); }
    void state(host::StateWriter& out) const override { out.json("sound", sounds.json()); }
    void inspect(host::StateSnapshot& out) const override {
        out.hasCamera = observed.hasCamera, out.camera = observed.camera, out.lighting = observed.lighting;
        out.stats = observed.stats, out.localLights = observed.localLights, out.cascades = observed.cascades;
    }

    // Into the hall, around it and out to the sentry. Deterministic, for a test.
    host::Input script(unsigned frame) override {
        const auto bit = [](host::Key key) { return 1u << unsigned(key); };
        host::Input input;
        const unsigned at = frame % 900;
        if (at < 420 || at > 520)
            input.held |= bit(host::Key::w);
        if (at >= 420 && at < 506)
            input.held |= bit(host::Key::a);
        if (at == 60 || at == 480)
            input.edges |= bit(host::Key::space);
        if (at == 120)
            input.edges |= bit(host::Key::digit1);
        if (at == 200)
            input.edges |= bit(host::Key::digit2);
        if (at == 30)
            input.edges |= bit(host::Key::digit4);
        return input;
    }

    void update(const host::Input& input, float seconds) override {
        time += seconds;
        // W and S roll, A and D turn. Walls stop the robot.
        const bool flying = flight.update(input, seconds, camera(1));
        const vec2 move = flying ? vec2(0) : input.move();
        heading -= move.x * turnSpeed * seconds;
        const vec3 step = facing(heading) * (move.y * walkSpeed * seconds);
        const vec3 chest = position + vec3(0, .6f, 0);
        const bool go = move.y != 0 && freeWay(chest, chest + glm::normalize(step) * (.5f + glm::length(step))) >= 1;
        if (go)
            position = glm::clamp(position + step, vec3(-yard, 0, -yard), vec3(yard, 0, yard));
        if (std::exchange(moving, go) != go)
            (void)stage.play(hero, go ? "Walk" : "Idle");
        (void)stage.move(hero, placed(position, heading));

        // The drone flies past over the yard, faster on the straights.
        const float round = time * .42f;
        const vec3 last = flies;
        flies = {std::sin(round) * 34, 6 + std::sin(round * 2.3f), std::sin(round * 2) * 14 + 6};
        const vec3 way = flies - last;
        (void)stage.move(drone, glm::rotate(glm::translate(mat4(1), flies), std::atan2(way.x, way.z), vec3(0, 1, 0)));

        if (input.pressed(host::Key::space))
            (void)sounds.play("clap", {.at = position + vec3(0, 1, 0)}); // Triggers the echo of the room.
        if (input.pressed(host::Key::digit1))
            (void)sounds.play("message", {.group = sound::groups::speech}); // Speech lowers the music.
        if (input.pressed(host::Key::digit2))
            storm = 3;
        if (input.pressed(host::Key::digit3))
            ears = (ears + 1) % 3, sounds.headphones(sound::Headphones(ears));
        if (input.pressed(host::Key::digit4))
            names = !names;
        if (storm > 0) { // Six hundred sparks around the player in three seconds.
            storm -= seconds;
            for (int i = 0; i < std::max(1, int(200 * seconds)); ++i) {
                const float a = time * 97 + float(i) * 2.4f;
                (void)sounds.play("spark", {.at = position + vec3(std::sin(a), .2f, std::cos(a)) * (3 + 12 * std::abs(std::sin(a * 3.7f)))});
            }
        }
        const float revs = 5000 + 2000 * std::sin(round * 2);
        heard.update(sounds, position, go ? std::abs(move.y) * walkSpeed : 0, flies, revs, seconds);

        // The camera comes closer when a wall is behind the robot.
        const vec3 target = position + vec3(0, 1.3f, 0), back = vec3(0, 1.5f, 0) - facing(heading) * 5.f;
        const float room = 5 * std::max(freeWay(target, target + back * 1.08f) - .08f, .12f);
        reach = room < reach ? room : std::min(room, reach + 4 * seconds);
        if (flying)
            sounds.listen(flight.camera(1)); // The listener moves with the camera.
        else
            sounds.listen(camera(1), 0, position + vec3(0, 1, 0));
        sounds.update(seconds);
        if (const auto report = stage.update(seconds); !report)
            problem = report.message();
    }

    void draw(unsigned width, unsigned height) override {
        const float aspect = float(width) / float(height);
        const auto view = flight.active() ? flight.camera(aspect) : camera(aspect);
        gpu::Lighting light;
        light.clear = vec4(.17f, .2f, .32f, 1);
        light.direction = glm::normalize(vec3(-.6f, .5f, .55f));
        light.radiance = vec3(1.7f, 1.35f, 1.1f);
        gpu::Effects effects;
        effects.center = position, effects.extent = 24, effects.bias = .01f;
        effects.indirect = effects.bounceRadius = effects.reflections = 0;
        effects.samples = 1;
        effects.environmentScale = .4f;
        effects.finish = {.filmic = true, .contrast = 1.05f, .saturation = 1.1f, .bloom = raster::level().bloom};
        raster::bloom(effects, false);
        effects.contactShadows.enabled = raster::level().contactShadows;
        effects.rayShadows.enabled = raster::level().rayShadows;
        const float flicker = 1 + .16f * std::sin(time * 11) + .1f * std::sin(time * 23);
        const std::array lamps{render::lights::Light{.position = fireAt + vec3(0, .8f, 0), .range = 14, .intensity = vec3(46, 18, 5) * flicker, .radius = .2f},
                               render::lights::Light{.position = {0, 3.5f, -18}, .range = 16, .intensity = {34, 25, 16}, .radius = .2f},
                               render::lights::Light{.position = sentryAt + vec3(0, .7f, 0), .range = 9, .intensity = {22, 2, 1.6f}, .radius = .2f},
                               render::lights::Light{.position = radioAt + vec3(0, .1f, .6f), .range = 4, .intensity = {.8f, 2.4f, 5}, .radius = .1f}};
        pipeline->setLights(lamps);

        write(view, width, height);
        pipeline->resize(width, height);
        (void)stage.sync(*pipeline);
        pipeline->setHud(hud);
        const render::ViewInput input{.camera = view, .width = width, .height = height, .time = time, .sampling = render::Sampling::temporal};
        observed.draw(*pipeline, input, light, effects, stage.policy(), raster::level().cascades);
    }
};

std::unique_ptr<host::Game> host::createGame(const gpu::Config& config, const std::filesystem::path& content) {
    return std::make_unique<SoundWalk>(config, content);
}
