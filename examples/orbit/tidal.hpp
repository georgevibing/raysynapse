// SPDX-License-Identifier: MIT
// Tidal Relay presentation. Mirrors the rules into pooled World actors, moves the water with
// them, adds spray, steam and HUD and draws through the photometric Pipeline.
#pragma once

#include "gardens.hpp"
#include "overlay.hpp"
#include "reef.hpp"
#include "rules.hpp"
#include "water.hpp"

#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/materials/environment.hpp>
#include <raysynapse/render/gameplay.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace tidal {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;
namespace play = raysynapse::render::game;
using glm::mat4;
using glm::vec3;
using glm::vec4;

struct Controls {
    Input input;
    bool fly = false;       // Press edge. Enters or leaves free flight.
    float rise = 0;         // Flight only, in [-1, 1].
    vec2 look{0};           // Flight only, radians right and up since the last frame.
    bool steer = false;     // Head for cursor while held.
    vec2 cursor{.5f};       // Normalized, top left origin.
    bool touch = false;     // The player uses a finger. Only the words on screen change.
    bool autopilot = false; // Replaces input with the rules' own pilot.
};
// Files the game reads once. samples is 1 or 4 per pixel.
struct Setup {
    std::filesystem::path assets;
    bool flex = false;
    unsigned samples = 4;
};

class Game {
  public:
    // A window of nullptr renders offscreen on Windows.
    Game(const gpu::Config& config, std::uint32_t seed, const Setup& setup)
        : rules_(seed), art_(scenery(setup)), overlay_(setup.assets / "Fredoka-SemiBold.ttf", icons_), width_(config.width),
          height_(config.height), samples_(setup.samples) {
        art::pour(art_);
        surface_.assign(art_.scene.vertices.begin() + art_.firstVertex, art_.scene.vertices.end());
        gardens_.emplace(art_.scene, render::MeshStream::Prefix{art_.firstDraw, art_.firstVertex}, art::lagoon);
        world_.emplace(art_.scene);
        tugPool_ = world_->pool(art_.tug);
        buoyPool_ = world_->pool(art_.buoys);
        guestPool_ = world_->pool(art_.guests);
        mantaPool_ = world_->pool(art_.mantas);
        pulsePool_ = world_->pool(art_.pulses);
        ropePool_ = world_->pool(art_.ropes);
        fishPool_ = world_->pool(art_.fish);
        motePool_ = world_->pool(art_.motes);
        steamPool_ = world_->pool(art_.steam);
        collarPool_ = world_->pool(art_.collars);
        custom_.assign(art_.scene.draws.size(), std::nullopt);
        tug_ = world_->spawn(tugPool_, mat4(1));
        heading_ = rules_.tug.heading;
        const auto& c = art::palette();
        for (std::size_t i = 0; i < fish_.size(); ++i) {
            auto& f = fish_[i];
            const auto school = i / 8;
            f.lane = {6.2f + 1.9f * float(school) + dice_(-.55f, .55f), 4.f + .95f * float(school) + dice_(-.45f, .45f)};
            f.phase = float(school) * 1.3f + dice_(0, .34f);
            f.speed = school % 2 ? .13f : -.11f;
            f.actor = world_->spawn(fishPool_, mat4(1));
            play::Style look;
            look.tint = std::array{c.orange, c.yellow, vec3(.75f, .85f, .95f), c.coral, vec3(.35f, .62f, 1)}[school % 5];
            world_->style(f.actor, look);
        }
        for (auto& p : steam_)
            p.age = p.life = 1;
        present(0);
        gpu::Quality quality{.shadowResolution = 2048,
                             .sceneSamples = samples_,
                             .photometric = true,
                             .reversedDepth = false,
                             .materialMaps = true};
        quality.shaders = art::shaders;
        const auto environment = sky(); // Read by the constructor only
        quality.environment = &environment;
        pipe_ = std::make_unique<gpu::Pipeline>(art_.scene, config, quality);
    }
    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;

    // Advances and draws one frame. A zero extent draws nothing.
    void frame(Controls controls, float dt, unsigned width, unsigned height) {
        if (!width || !height)
            return;
        if (width != width_ || height != height_) {
            pipe_->resize(width, height);
            width_ = width;
            height_ = height;
        }
        dt = std::isfinite(dt) ? std::clamp(dt, 0.f, maxFrame) : 0.f;
        touch_ = controls.touch;
        if (controls.fly)
            toggleFlight();
        if (flying_) {
            fly(controls, dt);
        } else {
            if (controls.autopilot)
                controls.input = rules_.autopilot();
            else if (controls.steer)
                steer(controls);
            const auto before = rules_.phase;
            const float clock = rules_.time;
            rules_.step(controls.input, dt);
            if (before != Phase::title && rules_.time < clock)
                wash_ = 1, art_.trail.clear(); // A restart moves everything at once. The screen fades in from water.
            react();
        }
        const bool still = flying_ || rules_.paused;
        gardens_->tick(still ? 0.f : dt, stress_, *pipe_);
        present(still ? 0.f : dt);
        wash_ = std::max(0.f, wash_ - dt * 2.2f);
        draw();
        ++frames_;
    }

    void stress(bool enabled) { stress_ = enabled; }
    [[nodiscard]] bool flexEnabled() const { return art_.wings.has_value(); }
    [[nodiscard]] const Rules& rules() const { return rules_; }
    [[nodiscard]] bool flying() const { return flying_; }
    [[nodiscard]] std::string adapter() const { return pipe_->adapter(); }
    [[nodiscard]] unsigned actors() const {
        unsigned sum = 0;
        for (const auto& p : {tugPool_, buoyPool_, guestPool_, mantaPool_, pulsePool_, ropePool_, fishPool_, motePool_, steamPool_, collarPool_})
            sum += world_->live(p);
        return sum;
    }
    [[nodiscard]] std::uint64_t spawned() const { return spawned_; }

    // One JSON object with numbers, booleans and fixed names only.
    [[nodiscard]] std::string status() const {
        constexpr std::array names{"title", "play", "clear", "won", "lost"};
        const auto flag = [](bool v) { return v ? "true" : "false"; };
        std::string s = "{\"phase\":\"";
        s += names[std::size_t(rules_.phase)];
        const auto number = [&](const char* key, auto value) {
            s += std::string(",\"") + key + "\":" + std::to_string(value);
        };
        s += '"';
        number("tide", rules_.tide + 1);
        number("score", rules_.score);
        number("best", rules_.best);
        number("delivered", rules_.delivered);
        number("quota", rules_.quota());
        number("rescued", rules_.rescued);
        number("totalRescued", rules_.totalRescued);
        number("towed", rules_.towed);
        number("hull", rules_.hull);
        number("secondsLeft", int(std::ceil(rules_.left)));
        number("actors", actors());
        number("spawned", spawned_);
        number("frames", frames_);
        number("samples", samples_);
        number("flex", int(flexEnabled()));
        gardens_->report(number);
        s += std::string(",\"paused\":") + flag(rules_.paused) + ",\"flying\":" + flag(flying_) +
             ",\"orthographic\":" + flag(!flying_) + "}";
        return s;
    }
#ifndef __EMSCRIPTEN__
    void capture(const std::filesystem::path& path) const { pipe_->capture(path); }
#endif

  private:
    // One pooled actor for one rules slot. It outlives the rule object by a moment, so a
    // buoy sinks, a manta dives and a wave runs out instead of vanishing.
    struct Slot {
        play::Actor actor;
        std::uint32_t serial = 0;
        vec2 at{0}, velocity{0};
        float heading = 0, age = 0, leaving = 0, kick = 0, kickSpeed = 0;
        vec2 rule{0};     // Where the rules have it. A towed buoy is drawn a little further back.
        vec2 offset{0};
        float slide = 0;  // From the place of the rules to the place on the drawn line
        bool tied = false, up = false;
    };
    struct Guest { // A delivered buoy on its way into the lantern.
        play::Actor actor;
        vec3 from{0};
        float age = 0;
        bool alive = false;
    };
    struct Mote {
        play::Actor actor;
        vec3 at{0}, velocity{0}, tint{1};
        float age = 0, life = 1, size = .1f, drag = 1, glow = 0;
    };
    struct Puff {
        play::Actor actor;
        vec3 at{0}, velocity{0};
        float age = 1, life = 1, size = .1f;
        bool alive = false;
    };
    struct Fish {
        play::Actor actor;
        vec2 lane{1};
        float phase = 0, speed = 0;
    };
    struct Line {
        play::Actor actor;
        vec3 reach{0}; // From the front end to the back end, as last seen
        float drawn = 0;
        bool alive = false;
    };
    struct Collar {
        play::Actor actor;
        bool alive = false;
    };
    struct Mine {
        float kick = 0, kickSpeed = 0;
        vec2 aside{0};
    };
    // Adds the per draw values of ropes and rings to the pool rules.
    struct Look : play::Policy {
        const std::vector<std::optional<vec4>>* custom;
        unsigned floor; // The sea floor lies below everything and shades nothing.
        void configure(unsigned id, const render::Material& m, render::DrawStyle& style) const {
            play::Policy::configure(id, m, style);
            if (id == floor)
                style.castsShadow = false;
            if (id < custom->size() && (*custom)[id])
                style.parameters = *(*custom)[id];
        }
    };

    Rules rules_;
    unsigned icons_ = 0;
    art::Scenery art_;
    Overlay overlay_;
    bool touch_ = false;
    unsigned width_, height_, samples_;
    std::optional<Gardens> gardens_;
    bool stress_ = false;
    std::optional<play::World> world_;
    play::Pool tugPool_, buoyPool_, guestPool_, mantaPool_, pulsePool_, ropePool_, fishPool_, motePool_, steamPool_,
        collarPool_;
    play::Actor tug_;
    std::array<Slot, maxBuoys> buoys_{};
    std::array<Slot, maxMantas> mantas_{};
    std::array<Slot, maxPulses> pulses_{};
    std::array<Line, maxTow> ropes_{};
    std::array<Guest, art::guestCount> guests_{};
    std::array<Fish, art::fishCount> fish_{};
    std::array<Puff, art::steamCount> steam_{};
    std::array<Mine, ventSites.size()> mines_{};
    std::array<Collar, art::collarCount> collars_{};
    std::vector<Mote> motes_;
    std::vector<std::optional<vec4>> custom_;
    std::vector<render::Vertex> surface_;
    std::array<Popup, popupLimit> popups_{};
    int award_ = 0;
    art::Dice dice_{77777};
    float clock_ = 0, squash_ = 0, squashSpeed_ = 0, shake_ = 0, relayPop_ = 0, lensTurn_ = 0;
    float turnRate_ = 0, heading_ = 0, lean_ = 0, leanSpeed_ = 0, pitch_ = 0, pitchSpeed_ = 0, pace_ = 0;
    float keyTurn_ = 0, keySpin_ = 0, keyWind_ = 0;
    float steamDue_ = 0, fizzDue_ = 0, sprayDue_ = 0, banner_ = 0;
    float harbour_ = .1f, arrival_ = 0, ended_ = 0, farewell_ = 0, wash_ = 0;
    bool flying_ = false;
    vec3 eye_{0};
    float yaw_ = 0, tilt_ = 0;
    std::uint64_t spawned_ = 0, frames_ = 0;
    std::unique_ptr<gpu::Pipeline> pipe_; // Last, so it releases the scene first.

    art::Scenery scenery(const Setup& setup) {
        art::open(setup.assets / "lagoon.pack");
        auto out = art::build(setup.flex);
        icons_ = unsigned(out.scene.textures.size());
        out.scene.textures.push_back(Overlay::iconSheet());
        return out;
    }
    // A clear sky with a bright horizon and the green of the lagoon below. Brass and glass show it.
    static raysynapse::materials::Environment sky() {
        constexpr unsigned width = 64, height = 32;
        std::vector<vec3> pixels(std::size_t(width) * height);
        const auto sun = glm::normalize(sunward);
        for (unsigned y = 0; y < height; ++y)
            for (unsigned x = 0; x < width; ++x) {
                const float phi = 2 * pi * ((float(x) + .5f) / width - .5f), theta = pi * (float(y) + .5f) / height;
                const vec3 d(std::cos(phi) * std::sin(theta), std::cos(theta), std::sin(phi) * std::sin(theta));
                const auto high = glm::mix(vec3(1.05f, 1.12f, 1.15f), vec3(.20f, .42f, .78f), std::pow(std::max(d.y, 0.f), .55f));
                const auto low = glm::mix(vec3(.42f, .62f, .60f), vec3(.04f, .20f, .21f), std::sqrt(std::max(-d.y, 0.f)));
                pixels[y * width + x] = glm::mix(low, high, glm::smoothstep(-.06f, .05f, d.y)) +
                                        vec3(1.6f, 1.35f, 1.f) * std::pow(std::max(glm::dot(d, sun), 0.f), 24.f);
            }
        return raysynapse::materials::bakeEnvironment(width, height, pixels, 32, 64);
    }
    // Drawn sizes of the tug and the buoys. The rules keep their own radii.
    static constexpr float bulk = 1.27f, buoyant = 1.2f;
    static constexpr vec3 sunward{-.5139f, .7977f, -.3154f}; // Also in shaders/water.slang

    static mat4 pose(vec3 p, float heading, vec3 scale) {
        return glm::scale(glm::rotate(glm::translate(mat4(1), p), -heading, vec3(0, 1, 0)), scale);
    }
    static vec3 lift(vec2 p, float y) { return {p.x, y, p.y}; }
    static vec2 facing(float heading) { return {std::cos(heading), std::sin(heading)}; }
    static float back(float t) { // Rises past 1 and settles
        t = std::clamp(t, 0.f, 1.f) - 1;
        return 1 + t * t * (2.4f * t + 1.4f);
    }
    render::Node& child(const play::Actor& actor, unsigned index) {
        return art_.scene.nodes[world_->node(actor) + 1 + index];
    }
    void parameters(const play::Actor& actor, vec4 value) {
        const auto node = world_->node(actor);
        for (std::size_t i = 0; i < art_.firstDraw; ++i)
            if (art_.scene.draws[i].node == node)
                custom_[i] = value;
    }
    [[nodiscard]] float sea(vec2 p) const {
        return art_.water->surface(p) + .035f * std::sin(clock_ * 1.3f + p.x * .55f) + .025f * std::sin(clock_ * 1.05f + p.y * .62f);
    }

    void mote(vec3 p, vec3 velocity, vec3 tint, float life, float size, float drag = 1.5f, float glow = 0) {
        const auto actor = world_->trySpawn(motePool_, glm::scale(glm::translate(mat4(1), p), vec3(.01f)));
        if (!actor) // A full pool drops decoration and never gameplay.
            return;
        motes_.push_back({*actor, p, velocity, tint, 0, life, size, drag, glow});
        ++spawned_;
    }
    // Drops that fly up and fall back into the water.
    void spray(vec2 p, int count, float speed, float rise, vec3 tint, float size, float glow = 0, float y = .1f) {
        for (int i = 0; i < count; ++i) {
            const float angle = dice_(0, 2 * pi), push = speed * dice_(.3f, 1), up = rise * dice_(.45f, 1.f);
            const float radius = size * dice_(.45f, 1.1f), life = dice_(.55f, 1.05f);
            mote(lift(p + vec2(std::cos(angle), std::sin(angle)) * .2f, y), {std::cos(angle) * push, up, std::sin(angle) * push}, tint, life,
                 radius, .7f, glow);
        }
    }
    void puff(vec3 p, vec3 velocity, float size, float life) {
        for (auto& s : steam_) {
            if (s.alive)
                continue;
            const auto actor = world_->trySpawn(steamPool_, glm::scale(glm::translate(mat4(1), p), vec3(.01f)));
            if (!actor)
                return;
            s = {*actor, p, velocity, 0, life, size, true};
            ++spawned_;
            return;
        }
    }
    // One line over the tug and one over the relay. News replaces what stood there.
    void say(std::string text, vec3 tint) { popups_[0] = {lift(rules_.tug.at, 1.f), std::move(text), tint, 0}; }
    void award(int points) {
        auto& p = popups_[1];
        award_ = p.age < 1.f ? award_ + points : points; // A tow that unloads adds up in one number.
        p = {{0, art::lensHeight + .7f, 0}, "+" + std::to_string(award_), {1, .84f, .42f}, 0};
    }

    // The place on screen of the towed buoy that the rules have at p.
    [[nodiscard]] vec2 drawn(vec2 p) const {
        vec2 out = p;
        float best = .8f;
        for (const auto& b : buoys_)
            if (b.serial && b.tied && glm::length(b.rule - p) < best)
                best = glm::length(b.rule - p), out = b.at;
        return out;
    }
    // Shade, foam and ripples where something floats. size is half the drawn square.
    void collar(std::size_t slot, vec2 p, float hull, float strength, vec2 size, float heading = 0, float lamp = 0, float alarm = 0) {
        auto& c = collars_[slot];
        if (strength < .02f) {
            if (c.alive)
                world_->destroy(c.actor);
            c = {};
            return;
        }
        const auto m = pose(lift(p, sea(p) + .015f), heading, {size.x, 1, size.y});
        if (!c.alive)
            c = {world_->spawn(collarPool_, m), true};
        world_->move(c.actor, m);
        parameters(c.actor, {clock_, hull, strength, glm::fract(float(slot) * .37f) + std::floor(10 * std::clamp(lamp, 0.f, 9.f)) +
                                  100 * std::floor(10 * std::clamp(alarm, 0.f, 9.f))});
    }

    void react() {
        const auto& c = art::palette();
        const vec3 gold(1, .84f, .42f), white(1, .98f, .93f), rose(1, .52f, .44f), lilac(.86f, .72f, 1), mint(.62f, 1, .93f);
        auto& water = *art_.water;
        for (const auto& e : rules_.events()) {
            switch (e.kind) {
            case Kind::pickup:
                spray(e.at, 9, 1.6f, 2.6f, c.foam, .055f);
                water.splash(e.at, .55f, .07f, .5f);
                say(std::to_string(e.value) + (e.value == 1 ? " light" : " lights"), mint);
                squashSpeed_ += 2;
                break;
            case Kind::deliver: {
                const auto from = drawn(e.at);
                for (auto& g : guests_)
                    if (!g.alive) {
                        const auto actor = world_->trySpawn(guestPool_, pose(lift(from, 0), 0, vec3(1)));
                        if (actor)
                            g = {*actor, lift(from, .05f), 0, true}, ++spawned_;
                        break;
                    }
                spray(from, 7, 1.4f, 2.4f, c.foam, .05f);
                water.splash(from, .5f, .06f, .4f);
                award(e.value);
                break;
            }
            case Kind::severed:
                spray(e.at, 12, 2.6f, 2.8f, c.foam, .06f);
                water.splash(e.at, .5f, .06f, .6f);
                say("Line cut", rose);
                break;
            case Kind::hit:
                spray(e.at, 34, 4.4f, 4.6f, c.foam, .09f);
                spray(e.at, 12, 5, 3.6f, c.coral, .06f, .8f);
                water.splash(e.at, .95f, .20f, 1.2f);
                shake_ = 1;
                squashSpeed_ -= 6;
                leanSpeed_ += dice_(0, 1) < .5f ? -9.f : 9.f;
                pitchSpeed_ += 5;
                break;
            case Kind::dash:
                water.splash(e.at - facing(rules_.tug.heading) * .9f, .7f, .16f, 1.2f);
                spray(e.at - facing(rules_.tug.heading) * .9f, 20, 2.6f, 3.4f, c.foam, .07f);
                for (int i = 0; i < 4; ++i) {
                    const float x = dice_(-.3f, .3f), z = dice_(-.3f, .3f), up = dice_(1.1f, 2.f), size = dice_(.18f, .28f);
                    puff(funnel(), {x, up, z}, size, .9f + .1f * float(i));
                }
                keySpin_ = 34;
                squashSpeed_ += 5;
                pitchSpeed_ += 4.5f;
                break;
            case Kind::ride:
                spray(e.at, 30, 4, 4.4f, lilac, .08f, .6f);
                water.splash(e.at, .8f, .15f, 1);
                say("Wave ride +50", lilac);
                pitchSpeed_ += 4;
                break;
            case Kind::shelter:
                say("Sheltered", mint);
                break;
            case Kind::pulse:
                spray(e.at, 26, 2.8f, 4.2f, c.foam, .085f);
                spray(e.at, 10, 2.2f, 3.6f, c.violet, .06f, 1.2f, .7f);
                water.splash(e.at, 1.f, .26f, 1.25f);
                for (std::size_t i = 0; i < mines_.size(); ++i)
                    if (glm::length(ventSites[i] - e.at) < .5f)
                        mines_[i].kickSpeed = -5.5f;
                break;
            case Kind::tide:
                banner_ = 2.4f;
                break;
            case Kind::clear:
            case Kind::won:
                for (int i = 0; i < 6; ++i) {
                    const float a = 2 * pi * float(i) / 6;
                    spray(vec2(std::cos(a), std::sin(a)) * 2.5f, 8, 1.8f, 6.5f, i % 2 ? gold : white, .075f, .5f);
                }
                relayPop_ = 1.4f;
                water.splash({0, 2.6f}, 1.f, .12f, .4f);
                break;
            case Kind::lost:
                shake_ = std::max(shake_, .7f);
                break;
            }
        }
    }
    [[nodiscard]] vec3 funnel() const { return lift(rules_.tug.at - facing(rules_.tug.heading) * .15f * bulk, 1.12f * bulk); }

    void present(float dt) {
        clock_ += dt;
        banner_ = std::max(0.f, banner_ - dt);
        shake_ = std::max(0.f, shake_ - dt * 2.4f);
        relayPop_ = std::max(0.f, relayPop_ - dt * 1.5f);
        const bool over = rules_.phase == Phase::won || rules_.phase == Phase::lost;
        ended_ = over ? std::min(1.f, ended_ + dt * 2.2f) : 0;
        farewell_ = std::clamp(farewell_ + dt * (over ? .6f : -1.6f), 0.f, 1.f);
        if (rules_.phase != Phase::title)
            arrival_ = std::min(1.f, arrival_ + dt / 1.5f);
        for (const auto m : art_.timed)
            art_.scene.materials[m].parameters.x = clock_;

        moveTug(dt);
        moveBuoys(dt);
        moveGuests(dt);
        moveRopes(dt);
        moveMantas(dt);
        movePulses(dt);
        moveMines(dt);
        moveRelay(dt);
        for (auto& f : fish_) {
            const float angle = f.phase + clock_ * f.speed;
            const vec2 p{std::cos(angle) * f.lane.x, std::sin(angle) * f.lane.y};
            const vec2 way = vec2{-std::sin(angle) * f.lane.x, std::cos(angle) * f.lane.y} * (f.speed < 0 ? -1.f : 1.f);
            const float wiggle = .22f * std::sin(clock_ * 9 + f.phase * 20);
            world_->move(f.actor, pose(lift(p, -.42f + .06f * std::sin(clock_ + f.phase * 9)), std::atan2(way.y, way.x) + wiggle, vec3(1.15f)));
        }
        animateMotes(dt);
        animateSteam(dt);

        art_.water->step(dt);
        const auto sheet = art_.water->mesh();
        const auto ribbon = art_.trail.vertices();
        const auto tail = std::copy_backward(ribbon.begin(), ribbon.end(), surface_.end());
        std::copy_backward(sheet.begin(), sheet.end(), tail);
        if (art_.wings && world_->live(mantaPool_)) {
            art_.wings->pose(clock_);
            const auto wings = art_.wings->vertices();
            std::copy(wings.begin(), wings.end(), surface_.begin());
        }
        gardens_->publishVertices(surface_);
        world_->update();
        for (auto& p : popups_)
            p.age += dt;
        popups_[0].at = lift(rules_.tug.at, 1.f); // Rides above the boat
    }

    void moveTug(float dt) {
        const auto& tug = rules_.tug;
        const float speed = glm::length(tug.velocity);
        const float turn = dt > 0 ? std::remainder(tug.heading - heading_, 2 * pi) / dt : 0;
        const float thrust = dt > 0 ? (speed - pace_) / dt : 0;
        heading_ = tug.heading;
        pace_ = speed;
        turnRate_ = glm::mix(turnRate_, turn, std::min(1.f, dt * 14));
        const float wantLean = std::clamp(-turn * (.02f + speed * .012f), -.42f, .42f);
        const float wantPitch = std::clamp(thrust * .009f, -.16f, .24f) + std::min(speed * .010f, .1f);
        for (int i = 0; i < 4; ++i) { // Short steps keep the springs stable after a stall.
            const float h = dt / 4;
            squashSpeed_ += (-190 * squash_ - 13 * squashSpeed_) * h;
            squash_ = std::clamp(squash_ + squashSpeed_ * h, -.22f, .22f);
            leanSpeed_ += ((wantLean - lean_) * 90 - 9 * leanSpeed_) * h;
            lean_ = std::clamp(lean_ + leanSpeed_ * h, -.6f, .6f);
            pitchSpeed_ += ((wantPitch - pitch_) * 80 - 9 * pitchSpeed_) * h;
            pitch_ = std::clamp(pitch_ + pitchSpeed_ * h, -.35f, .4f);
        }
        const bool sunk = rules_.phase == Phase::lost && rules_.hull == 0;
        const float sink = sunk ? ended_ : 0;
        const bool blink = tug.invulnerable > .12f && !sunk && std::sin(clock_ * 30) > 0;
        play::Style style;
        style.flash = blink ? vec3(.20f, .035f, .015f) : vec3(0);
        const auto way = facing(tug.heading);
        const vec2 side(-way.y, way.x);
        const float fore = sea(tug.at + way * .8f), aft = sea(tug.at - way * .8f), port = sea(tug.at - side * .45f),
                    starboard = sea(tug.at + side * .45f);
        const float y = .07f + (fore + aft) * .5f - .75f * sink * sink;
        auto m = pose(lift(tug.at, y), tug.heading, vec3(1));
        m = glm::rotate(m, pitch_ + (fore - aft) * .55f - .5f * sink, vec3(0, 0, 1));
        m = glm::rotate(m, lean_ + (port - starboard) * .5f + .05f * std::sin(clock_ * 2.1f) + .7f * sink, vec3(1, 0, 0));
        m = glm::scale(m, bulk * vec3(1 + squash_, 1 - .5f * squash_, 1 - .6f * squash_));
        world_->move(tug_, m);
        world_->style(tug_, style);
        collar(maxBuoys + ventSites.size(), tug.at, .60f, (1 - sink) * (1 - .6f * std::min(speed / 6, 1.f)), {1.62f * bulk, .82f * bulk}, tug.heading);

        // The key winds up in clicks while the spring charges and whirls when it lets go.
        keySpin_ *= std::exp(-3.2f * dt);
        const bool winding = rules_.charge < 1 && rules_.running();
        if (keySpin_ < 1.5f && winding)
            keyWind_ += dt * 3.2f;
        const float click = std::floor(keyWind_) + glm::smoothstep(.0f, .45f, keyWind_ - std::floor(keyWind_));
        keyTurn_ = std::remainder(keyTurn_ + (keySpin_ + (winding ? 0.f : .35f)) * dt, 2 * pi);
        const float strain = winding ? .03f * std::sin(clock_ * 40) * (1 - (keyWind_ - std::floor(keyWind_))) : 0;
        child(tug_, 1).local = glm::rotate(art::at({-.68f, .31f, 0}), keyTurn_ - click * pi / 4 + strain, vec3(0, 1, 0));

        if (dt > 0)
            art_.trail.follow(
                tug.at - way * .35f * bulk, side, .34f * speed, sunk || rules_.phase == Phase::title ? 0.f : std::min(speed / 6.5f, 1.f),
                turnRate_, dt, [&](vec2 p) { return sea(p); },
                [&](vec2 p) {
                    float open = 1;
                    for (const auto& b : buoys_)
                        if (b.serial && b.tied)
                            open *= glm::smoothstep(.36f, .70f, glm::length(p - b.at));
                    for (std::size_t i = 0; i < ventSites.size(); ++i)
                        open *= glm::smoothstep(.6f, 1.1f, glm::length(p - ventSites[i] - mines_[i].aside));
                    return open;
                });
        if (rules_.phase != Phase::title && !sunk) {
            auto& water = *art_.water;
            const float force = tug.dash > 0 ? 1.7f : 1.f;
            water.hull(tug.at + way * .35f, tug.velocity, .62f, 1.5f * force, 2.2f, dt);
            water.hull(tug.at - way * 1.1f, tug.velocity, .34f, .3f, 2.4f * force, dt);
        }
        if (rules_.running() && !rules_.paused) {
            steamDue_ += dt * (1.6f + speed * .35f);
            if (steamDue_ >= 1) {
                steamDue_ -= std::floor(steamDue_);
                const float x = dice_(-.12f, .12f), z = dice_(-.12f, .12f), size = dice_(.17f, .27f);
                puff(funnel(), vec3(x, .95f, z) + lift(tug.velocity, 0) * .25f, size, 1.5f);
            }
            if (speed > 4) { // The bow throws a little spray to both sides.
                sprayDue_ = std::min(sprayDue_ + dt * (tug.dash > 0 ? 90.f : speed * 1.6f), 8.f);
                for (; sprayDue_ >= 1; sprayDue_ -= 1) {
                    const float hand = dice_(0, 1) < .5f ? -1.f : 1.f, out = dice_(.8f, 1.9f), up = dice_(.9f, 2.f), size = dice_(.022f, .05f),
                                life = dice_(.3f, .6f);
                    mote(lift(tug.at + way * .75f + side * hand * .32f, .12f),
                         lift(tug.velocity * .45f + side * hand * out, up), art::palette().foam, life, size, .8f);
                }
            }
        }
    }

    void moveBuoys(float dt) {
        const auto& c = art::palette();
        auto& water = *art_.water;
        for (std::size_t i = 0; i < buoys_.size(); ++i) {
            const auto& b = rules_.buoys[i];
            auto& slot = buoys_[i];
            const bool alive = b.state != Float::none;
            const bool home = slot.serial && !alive && slot.tied; // Delivered. A guest has taken over.
            if (slot.serial && (home || (alive && slot.serial != b.serial) || slot.leaving > 1)) {
                world_->destroy(slot.actor);
                slot = {};
            }
            if (alive && !slot.serial) {
                slot.actor = world_->spawn(buoyPool_, pose(lift(b.at, -1.4f), 0, vec3(1)));
                slot.serial = b.serial;
                ++spawned_;
            }
            if (!slot.serial) {
                collar(i, {}, 0, 0, {});
                continue;
            }
            const bool tied = b.state == Float::towed;
            if (alive) {
                slot.velocity = dt > 0 && slot.age > 0 ? glm::mix(slot.velocity, (b.at - slot.rule) / dt, .25f) : vec2(0);
                if (tied && !slot.tied)
                    slot.kickSpeed += 4.2f; // Hops as the line catches it
                slot.rule = b.at;
                slot.tied = tied;
                slot.leaving = 0;
                slot.slide = std::clamp(slot.slide + (tied ? dt : -dt) * 2.2f, 0.f, 1.f);
                if (tied) {
                    std::size_t place = 0;
                    while (place + 1 < std::size_t(rules_.towed) && std::size_t(rules_.tow[place]) != i)
                        ++place;
                    slot.offset = along(1.10f * bulk + .86f + 1.20f * float(place)) - b.at;
                }
                slot.at = b.at + slot.offset * glm::smoothstep(0.f, 1.f, slot.slide);
            } else {
                slot.leaving += dt * 1.4f;
            }
            slot.age += dt;
            for (int k = 0; k < 2; ++k) {
                slot.kickSpeed += (-70 * slot.kick - 7 * slot.kickSpeed) * dt * .5f;
                slot.kick += slot.kickSpeed * dt * .5f;
            }
            // Rises out of the deep water, and sinks again when it is not collected.
            const float rise = tied ? 1.f : std::clamp((slot.age - .1f * float(i % 5)) * 1.5f, 0.f, 1.f);
            if (!slot.up && rise > .55f) {
                slot.up = true;
                if (!tied && slot.age < 3) {
                    water.splash(slot.at, .5f, .07f, .7f);
                    spray(slot.at, 6, 1.1f, 2.f, c.foam, .045f);
                }
            }
            const float drown = alive ? 0 : slot.leaving * slot.leaving;
            const float bob = std::sin(clock_ * 2.3f + float(i) * 1.7f);
            const float y = sea(slot.at) + .035f * bob - 1.5f * (1 - back(rise)) - 1.7f * drown + std::max(slot.kick, -.25f);
            const float speed = glm::length(slot.velocity);
            const auto pull = speed > .05f ? slot.velocity / speed : vec2(1, 0);
            const float drag = tied ? std::min(speed * .03f, .26f) : 0;
            const vec3 axis(-pull.y, 0, pull.x); // Tips the lantern back against the pull
            auto m = glm::translate(mat4(1), lift(slot.at, y));
            m = glm::rotate(m, drag + .30f * slot.kick, axis);
            m = glm::rotate(m, .09f * std::sin(clock_ * 1.7f + float(i)), vec3(1, 0, 0));
            m = glm::rotate(m, .07f * std::sin(clock_ * 1.4f + float(i) * 2.1f), vec3(0, 0, 1));
            m = glm::rotate(m, float(i) * 1.1f + (tied ? 0.f : clock_ * .25f), vec3(0, 1, 0));
            m = glm::scale(m, vec3(glm::mix(buoyant, 1.f, slot.slide)));
            collar(i, slot.at, .40f, glm::smoothstep(.5f, 1.f, rise) * (1 - std::min(drown * 3, 1.f)) * (tied ? .7f : 1.f), vec2(1.18f), 0,
                   alive ? 1.f : 0.f);
            const float left = buoyLife - b.age;
            play::Style style;
            if (alive && !tied && left < 5)
                style.flash = vec3(.55f, .13f, .05f) * (.5f + .5f * std::sin(clock_ * (left < 2 ? 18.f : 9.f)));
            else if (slot.kick > .02f)
                style.flash = c.amber * std::min(slot.kick * 2, .5f);
            world_->move(slot.actor, m);
            world_->style(slot.actor, style);
            if (tied && rules_.running())
                water.hull(slot.at, slot.velocity, .34f, .35f, .5f, dt);
        }
    }

    // A point on the drawn line, s units behind the middle of the tug.
    [[nodiscard]] vec2 along(float s) const {
        vec2 a = rules_.tug.at, way = -facing(rules_.tug.heading);
        for (int i = 0; i < rules_.towed; ++i) {
            const auto b = rules_.buoys[rules_.tow[std::size_t(i)]].at;
            const float step = glm::length(b - a);
            if (step > 1e-3f)
                way = (b - a) / step;
            if (s <= step)
                return a + way * s;
            s -= step;
            a = b;
        }
        return a + way * s;
    }

    void moveGuests(float dt) {
        const vec3 lens(0, art::lensHeight, 0);
        for (auto& g : guests_) {
            if (!g.alive)
                continue;
            g.age += dt / .8f;
            if (g.age >= 1) { // The relay answers when the light arrives.
                world_->destroy(g.actor);
                g = {};
                relayPop_ = std::min(relayPop_ + .7f, 1.4f);
                for (int i = 0; i < 9; ++i) {
                    const float a = dice_(0, 2 * pi), push = dice_(1.2f, 2.8f), up = dice_(.6f, 2.6f), size = dice_(.03f, .065f);
                    mote(lens, {std::cos(a) * push, up, std::sin(a) * push}, vec3(1, .84f, .42f), .8f, size, 1.4f, 1.4f);
                }
                continue;
            }
            const float t = glm::smoothstep(0.f, 1.f, g.age);
            vec3 p = glm::mix(g.from, lens, t);
            p.y += 1.5f * std::sin(pi * t);
            const float size = buoyant * (1 - .62f * t * t);
            auto m = glm::rotate(glm::translate(mat4(1), p), g.age * 7, vec3(.2f, 1, .1f));
            play::Style style;
            style.flash = art::palette().amber * (.8f * t * t);
            world_->move(g.actor, glm::scale(m, vec3(size)));
            world_->style(g.actor, style);
        }
    }

    void moveRopes(float dt) {
        const auto& tug = rules_.tug;
        const auto way = facing(tug.heading);
        vec3 front = lift(tug.at - way * 1.02f * bulk, .44f * bulk + sea(tug.at - way) - pitch_ * .9f);
        for (std::size_t i = 0; i < ropes_.size(); ++i) {
            auto& r = ropes_[i];
            const bool tied = int(i) < rules_.towed;
            if (tied && !r.alive) {
                r.actor = world_->spawn(ropePool_, mat4(1));
                r.alive = true;
                r.drawn = 0;
                ++spawned_;
            }
            if (!r.alive)
                continue;
            r.drawn = std::clamp(r.drawn + (tied ? dt * 6 : -dt * 5), 0.f, 1.f);
            if (!tied && r.drawn <= 0) {
                world_->destroy(r.actor);
                r = {};
                continue;
            }
            vec3 end = front + r.reach;
            vec3 onward = end;
            if (tied) {
                const auto slot = rules_.tow[i];
                const auto at = buoys_[slot].at;
                const auto to = unit(vec2(front.x, front.z) - at);
                const float y = .16f + sea(at) + std::max(buoys_[slot].kick, -.2f);
                end = lift(at + to * .43f, y);
                onward = lift(at - to * .43f, y);
                r.reach = end - front;
            }
            const auto reach = r.reach * std::max(r.drawn, .02f);
            const float span = std::max(.04f, glm::length(reach)), full = i ? .36f : .46f;
            // A loose line hangs into the water. A loaded one is straight and trembles.
            const float slack = std::clamp(1.1f - span / full, 0.f, .5f) * r.drawn;
            const float sag = .30f * std::sqrt(slack) + (slack < .02f ? .008f * std::sin(clock_ * 55 + float(i)) : 0);
            const auto along = reach / span;
            const auto side = glm::normalize(glm::cross(along, vec3(0, 1, 0)) + vec3(0, 0, 1e-5f));
            const mat4 m(vec4(reach, 0), vec4(glm::cross(side, along), 0), vec4(side, 0), vec4(front + reach * .5f, 1));
            world_->move(r.actor, m);
            parameters(r.actor, {clock_, 0, sag, 0});
            front = onward;
        }
    }

    void moveMantas(float dt) {
        for (std::size_t i = 0; i < mantas_.size(); ++i) {
            const auto& b = rules_.mantas[i];
            auto& slot = mantas_[i];
            if (slot.serial && ((b.alive && slot.serial != b.serial) || slot.leaving > 1)) {
                world_->destroy(slot.actor);
                slot = {};
            }
            if (b.alive && !slot.serial) {
                slot.actor = world_->spawn(mantaPool_, pose(lift(b.at, -1.5f), b.heading, vec3(1)));
                slot.serial = b.serial;
                slot.heading = b.heading;
                ++spawned_;
            }
            if (!slot.serial)
                continue;
            if (b.alive) {
                slot.velocity = dt > 0 && slot.age > 0 ? (b.at - slot.at) / dt : facing(b.heading) * b.speed;
                slot.at = b.at;
            } else {
                slot.leaving += dt * 1.1f;
                slot.at += slot.velocity * dt;
            }
            const float turn = dt > 0 ? std::remainder(b.heading - slot.heading, 2 * pi) / dt : 0;
            slot.kick = glm::mix(slot.kick, std::clamp(turn * .32f, -.5f, .5f), std::min(1.f, dt * 6));
            slot.heading = b.alive ? b.heading : slot.heading;
            slot.age += dt;
            const float beat = slot.age * 4.4f + b.phase + float(i) * .4f;
            const float rise = back(std::clamp(slot.age * .9f, 0.f, 1.f)), dive = slot.leaving * slot.leaving;
            // They break the surface and leap over a hull in their way.
            const float over = 1 - glm::smoothstep(.7f, 2.3f, glm::length(slot.at - rules_.tug.at));
            slot.slide = glm::mix(slot.slide, over, std::min(1.f, dt * 12));
            const float y = .30f + 1.15f * slot.slide + .10f * std::sin(beat - .8f) - 1.5f * (1 - rise) - 2.f * dive;
            auto m = pose(lift(slot.at, y), slot.heading, vec3(1.12f));
            m = glm::rotate(m, .10f * std::cos(beat) - .7f * slot.leaving, vec3(0, 0, 1));
            m = glm::rotate(m, slot.kick, vec3(1, 0, 0));
            world_->move(slot.actor, m);
            const float flap = .46f * std::sin(beat);
            child(slot.actor, 1).local = glm::rotate(mat4(1), flap, vec3(1, 0, 0));
            child(slot.actor, 2).local = glm::rotate(mat4(1), -flap, vec3(1, 0, 0));
            if (b.alive && std::sin(beat) < 0) { // The down stroke touches the water.
                const vec2 side(-std::sin(slot.heading), std::cos(slot.heading));
                art_.water->hull(slot.at + side * .85f, slot.velocity, .28f, .25f, .8f, dt);
                art_.water->hull(slot.at - side * .85f, slot.velocity, .28f, .25f, .8f, dt);
            }
        }
    }

    void movePulses(float dt) {
        for (std::size_t i = 0; i < pulses_.size(); ++i) {
            const auto& p = rules_.pulses[i];
            auto& slot = pulses_[i];
            if (slot.serial && ((p.alive && slot.serial != p.serial) || slot.leaving > 1)) {
                world_->destroy(slot.actor);
                slot = {};
            }
            if (p.alive && !slot.serial) {
                slot.actor = world_->spawn(pulsePool_, mat4(1));
                slot.serial = p.serial;
                ++spawned_;
            }
            if (!slot.serial)
                continue;
            if (p.alive) {
                slot.at = p.at;
                slot.age = p.radius;
            } else {
                slot.leaving += dt * 2.5f;
                slot.age += 5.2f * dt;
            }
            const float r = std::max(.15f, slot.age), left = p.alive ? std::clamp((p.reach - p.radius) / 1.6f, 0.f, 1.f) : 0.f;
            const float fade = p.alive ? .35f + .65f * left : .35f * (1 - slot.leaving);
            const float band = std::min(1.5f, .4f + r * .55f);
            play::Style style;
            style.opacity = std::clamp(fade, .01f, .999f);
            // The band ends just outside the radius that can hit.
            world_->move(slot.actor, pose(lift(slot.at, .07f), 0, vec3(r - .28f * band, 1, r - .28f * band)));
            world_->style(slot.actor, style);
            parameters(slot.actor, {clock_, band / std::max(.1f, r - .28f * band), .20f * fade, 1});
            if (p.alive)
                art_.water->ring(slot.at, r, .42f, .20f * fade, .35f * fade, dt);
        }
    }

    void moveMines(float dt) {
        const auto& c = art::palette();
        for (std::size_t i = 0; i < mines_.size(); ++i) {
            auto& mine = mines_[i];
            const float charge = rules_.ventCharge(i), clock = clock_ + float(i) * 2.2f;
            for (int k = 0; k < 2; ++k) {
                mine.kickSpeed += (-46 * mine.kick - 5 * mine.kickSpeed) * dt * .5f;
                mine.kick += mine.kickSpeed * dt * .5f;
            }
            // A chained mine gives way to a hull that brushes it.
            const auto gap = ventSites[i] - rules_.tug.at;
            const float near = glm::length(gap), shove = std::max(0.f, 1.65f - near);
            mine.aside = glm::mix(mine.aside, unit(gap) * shove, std::min(1.f, dt * 9));
            const auto p = ventSites[i] + mine.aside;
            const float shiver = charge * charge;
            const float y = .05f + sea(p) + .05f * std::sin(clock * 1.6f) + .20f * charge + .30f * std::max(mine.kick, -1.6f) - .35f * shove;
            auto m = glm::translate(mat4(1), lift(p, y) + vec3(std::sin(clock_ * 71), 0, std::cos(clock_ * 63)) * (.035f * shiver));
            m = glm::rotate(m, .12f * std::sin(clock * 1.1f) + .07f * shiver * std::sin(clock_ * 57), vec3(1, 0, 0));
            m = glm::rotate(m, .10f * std::sin(clock * 1.4f), vec3(0, 0, 1));
            m = glm::rotate(m, clock * .15f, vec3(0, 1, 0));
            art_.scene.nodes[art_.mines[i]].local = m;
            collar(maxBuoys + i, p, .47f / (1 + .35f * charge), 1, vec2(1.5f * (1 + .35f * charge)), 0, 0,
                   2.4f * charge * (.6f + .4f * std::sin(clock_ * (14 + 26 * charge))) + 1.5f * std::max(0.f, -mine.kick));
            const float throb = charge > 0 ? charge * (.65f + .35f * std::sin(clock_ * (14 + 26 * charge))) : 0;
            const float calm = rules_.vents[i].active ? .75f + .2f * std::sin(clock * 2) : .4f;
            const float flare = std::max(0.f, -mine.kick) * 6;
            art_.scene.materials[art_.mineEyes[i]].emissive =
                glm::mix(c.violet, vec3(1, .62f, .95f), std::min(1.f, throb)) * (calm + 9 * throb + flare);
            if (charge > 0 && dt > 0) {
                art_.water->hull(p + vec2(std::sin(clock_ * 31), std::cos(clock_ * 27)) * .2f, vec2(std::sin(clock_ * 40), std::cos(clock_ * 37)) * 3.f,
                                 .8f, 1.1f * charge, 1.8f * charge, dt);
                fizzDue_ = std::min(fizzDue_ + dt * 26 * charge, 6.f);
                for (; fizzDue_ >= 1; fizzDue_ -= 1) {
                    const float a = dice_(0, 2 * pi), up = dice_(1.2f, 2.6f), size = dice_(.02f, .045f);
                    mote(lift(p + vec2(std::cos(a), std::sin(a)) * .68f, .08f), {std::cos(a) * .5f, up, std::sin(a) * .5f}, c.foam, .5f, size, .5f);
                }
            }
        }
    }

    void moveRelay(float dt) {
        const auto& c = art::palette();
        const float pop = std::min(relayPop_, 1.f);
        lensTurn_ = std::remainder(lensTurn_ + dt * (.7f + 5 * pop), 2 * pi);
        art_.scene.nodes[art_.lens].local = glm::rotate(art::at({0, art::lensHeight, 0}, vec3(art::tower)), lensTurn_, vec3(0, 1, 0));
        art_.scene.materials[art_.lensMaterial].emissive = c.yellow * (1.7f + .15f * std::sin(clock_ * 2.4f) + 9 * pop);
        // The harbour line wakes when there is something to deliver.
        auto& dock = art_.scene.materials[art_.dockMaterial];
        const float close = 1 - glm::smoothstep(dockRadius, dockRadius + 6, glm::length(rules_.tug.at));
        const float want = rules_.towed > 0 ? .25f + .75f * close : .05f;
        harbour_ += (want - harbour_) * std::min(1.f, dt * 2.5f);
        const float ready = harbour_ * (1 + .22f * std::sin(clock_ * 3.2f));
        dock.base.a = std::min(1.f, .85f * ready + .5f * pop);
        dock.emissive = vec3(1, .80f, .42f) * (.75f * ready + 1.1f * pop);
        dock.parameters.y = .52f + .08f * ready;
    }

    void animateMotes(float dt) {
        for (std::size_t i = 0; i < motes_.size();) {
            auto& m = motes_[i];
            m.age += dt;
            const bool fell = m.at.y < -.02f && m.velocity.y < 0;
            if (m.age >= m.life || fell) {
                world_->destroy(m.actor);
                m = motes_.back();
                motes_.pop_back();
                continue;
            }
            m.velocity *= std::exp(-m.drag * dt);
            m.velocity.y -= 9.5f * dt;
            m.at += m.velocity * dt;
            const float t = m.age / m.life;
            const float size = std::max(.004f, m.size * std::min(1.f, 10 * t + .3f) * std::sqrt(std::max(0.f, 1 - t)));
            // Drops stretch along their flight.
            const float speed = glm::length(m.velocity);
            const auto up = speed > .1f ? m.velocity / speed : vec3(0, 1, 0);
            const auto side = glm::normalize(glm::cross(up, std::abs(up.y) < .9f ? vec3(0, 1, 0) : vec3(1, 0, 0)));
            const float length = 1 + std::min(speed * .16f, 1.1f);
            const mat4 frame(vec4(side * size, 0), vec4(up * size * length, 0), vec4(glm::cross(side, up) * size, 0), vec4(m.at, 1));
            play::Style style;
            style.tint = m.tint;
            style.flash = m.tint * m.glow;
            world_->move(m.actor, frame);
            world_->style(m.actor, style);
            ++i;
        }
    }
    void animateSteam(float dt) {
        const auto wind = vec3(.35f, 0, .12f);
        for (auto& p : steam_) {
            if (!p.alive)
                continue;
            p.age += dt;
            if (p.age >= p.life) {
                world_->destroy(p.actor);
                p.alive = false;
                continue;
            }
            p.velocity = glm::mix(p.velocity, wind + vec3(0, .45f, 0), std::min(1.f, dt * 1.6f));
            p.at += p.velocity * dt;
            const float t = p.age / p.life;
            play::Style style;
            style.opacity = std::clamp(.8f * std::min(1.f, t * 9) * (1 - t), .002f, .99f);
            world_->move(p.actor, glm::scale(glm::translate(mat4(1), p.at), vec3(p.size * (.7f + 2.6f * std::sqrt(t)))));
            world_->style(p.actor, style);
        }
    }

    void toggleFlight() {
        flying_ = !flying_;
        if (!flying_)
            return; // The overhead lens is derived every frame, so it returns
                    // exactly.
        const auto lens = overhead();
        eye_ = lens.eye + lens.forward * 24.f;
        yaw_ = 0;
        tilt_ = std::asin(std::clamp(lens.forward.y, -1.f, 1.f));
    }
    [[nodiscard]] vec3 ahead() const {
        return glm::normalize(vec3(std::sin(yaw_) * std::cos(tilt_), std::sin(tilt_), -std::cos(yaw_) * std::cos(tilt_)));
    }
    void fly(const Controls& controls, float dt) {
        const auto safe = [](float v) { return std::isfinite(v) ? v : 0.f; };
        yaw_ = std::remainder(yaw_ + safe(controls.look.x), 2 * pi);
        tilt_ = std::clamp(tilt_ + safe(controls.look.y), -1.5f, 1.5f);
        const vec3 side(std::cos(yaw_), 0, std::sin(yaw_));
        const float rate = 11 * dt;
        eye_ += (ahead() * -safe(controls.input.move.y) + side * safe(controls.input.move.x) +
                 vec3(0, 1, 0) * std::clamp(safe(controls.rise), -1.f, 1.f)) *
                rate;
        eye_ = glm::clamp(eye_, vec3(-45, .35f, -35), vec3(45, 45, 45));
    }
    [[nodiscard]] float aspect() const { return float(width_) / float(height_); }
    [[nodiscard]] render::Perspective overhead() const {
        const auto forward = glm::normalize(vec3(0, -1, -.70f));
        const float jolt = shake_ * shake_ * .26f;
        // An upright phone shows 22 of the 33 units and follows the tug, so everything stays readable.
        const float upright = glm::smoothstep(1.f, .7f, aspect());
        const float wide = std::max(18.6f, glm::mix(33.f, 22.f, upright) / aspect());
        const vec3 play(rules_.tug.at.x * glm::mix(.06f, .37f, upright), 0, rules_.tug.at.y * .04f - .35f);
        // The title looks closer at the relay and the tug. The view opens when play begins.
        const float t = glm::smoothstep(0.f, 1.f, arrival_);
        const float close = aspect() > 1.2f ? 11.f : 15.f / aspect();
        const vec3 still(aspect() > 1.2f ? -close * aspect() * .19f : 0.f, 0, aspect() > 1.2f ? 1.0f : 4.8f + .1f * close);
        // A finished run ends on the relay.
        const float over = glm::smoothstep(0.f, 1.f, farewell_);
        const vec3 focus = glm::mix(glm::mix(still, play, t), vec3(0, 0, 1.6f), over) + vec3(std::sin(clock_ * 61), 0, std::sin(clock_ * 47 + 1)) * jolt;
        return {focus - forward * 45.f, forward, glm::radians(40.f), aspect(), .1f, 110.f, {0, 1, 0}, glm::mix(close, wide, t) * (1 - .22f * over)};
    }
    [[nodiscard]] render::Perspective lens() const {
        if (!flying_)
            return overhead();
        return {eye_, ahead(), glm::radians(55.f), aspect(), .05f, 170.f};
    }
    void steer(Controls& controls) const {
        const auto p = controls.cursor;
        if (!finite(p))
            return;
        const auto ray = overhead().ray(std::clamp(p.x, 0.f, 1.f), std::clamp(p.y, 0.f, 1.f));
        if (!ray || !(ray->direction.y < -1e-3f))
            return;
        const auto hit = ray->origin + ray->direction * (-ray->origin.y / ray->direction.y);
        const auto way = vec2(hit.x, hit.z) - rules_.tug.at;
        controls.input.move = unit(way) * std::clamp(glm::length(way) / 1.6f, 0.f, 1.f);
    }

    void draw() {
        const float pop = std::min(relayPop_, 1.f);
        gpu::Lighting light;
        light.clear = vec4(.01f, .16f, .18f, 1);
        light.direction = glm::normalize(sunward);
        light.radiance = {5.6f, 5.0f, 4.1f};
        light.ambient = {.30f, .38f, .42f};
        light.pointPosition = {0, art::lensHeight, 1.2f};
        light.pointIntensity = vec3(9.f, 5.6f, 2.2f) * (.6f + 3.2f * pop);
        gpu::Effects fx;
        fx.extent = 22; // Covers the arena. The shore may leave the map and stays lit.
        fx.bias = .03f;
        fx.penumbra = 2.f;
        fx.indirect = fx.bounceRadius = fx.reflections = fx.feedback = 0;
        fx.samples = samples_;
        fx.environmentScale = .85f;
        fx.finish = {.filmic = true, .contrast = 1.06f, .saturation = 1.12f}; // A glow two pixels wide cost a quarter of the frame
        const render::ViewInput view{
            .camera = lens(), .width = width_, .height = height_, .time = clock_, .jitter = false};
        art_.scene.materials[art_.puffMaterial].parameters = vec4(-view.camera.forward, 0);
        auto hud = overlay_.draw(rules_, {.width = float(width_), .height = float(height_), .clock = clock_, .banner = banner_, .flying = flying_,
                                          .camera = view.camera, .popups = popups_,
                                          .title = 1 - glm::smoothstep(0.f, .4f, arrival_), .ended = ended_, .touch = touch_});
        if (wash_ > 0)
            hud.rect({0, 0, float(width_), float(height_)}, {.02f, .30f, .33f, glm::smoothstep(0.f, 1.f, wash_)});
        pipe_->setHud(hud);
        Look look{world_->policy(1u), &custom_, art_.floorDraw};
        pipe_->draw(view, light, fx, gardens_->policy(look));
    }
};
} // namespace tidal
