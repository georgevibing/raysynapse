// SPDX-License-Identifier: MIT
// Tidal Relay presentation. Mirrors the rules into pooled World actors, adds
// particles and HUD and draws through the photometric Pipeline.
#pragma once

#include "gardens.hpp"
#include "reef.hpp"
#include "rules.hpp"

#include <engine/device/pipeline.hpp>
#include <engine/render/gameplay.hpp>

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
namespace gpu = engine::gpu;
namespace render = engine::render;
namespace play = engine::render::game;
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
    bool autopilot = false; // Replaces input with the rules' own pilot.
};

class Game {
  public:
    // A window of nullptr renders offscreen on Windows.
    Game(const gpu::Config& config, std::uint32_t seed, bool flex = false, bool msaa4 = false)
        : rules_(seed), art_(art::build(flex)), width_(config.width), height_(config.height), samples_(msaa4 ? 4u : 1u) {
        if (art_.wings)
            gardens_.emplace(art_.scene, render::MeshStream::Prefix{art_.firstDraw, art_.firstVertex});
        else
            gardens_.emplace(art_.scene);
        world_.emplace(art_.scene);
        tugPool_ = world_->pool(art_.tug);
        buoyPool_ = world_->pool(art_.buoys);
        mantaPool_ = world_->pool(art_.mantas);
        pulsePool_ = world_->pool(art_.pulses);
        ropePool_ = world_->pool(art_.ropes);
        fishPool_ = world_->pool(art_.fish);
        motePool_ = world_->pool(art_.motes);
        tug_ = world_->spawn(tugPool_, pose({0, .25f, 4.6f}, 0, vec3(1)));
        for (std::size_t i = 0; i < fish_.size(); ++i) {
            auto& f = fish_[i];
            f.lane = {dice_(3.2f, 14.5f), dice_(2.6f, 7.6f)};
            f.phase = float(i / 8) * 1.3f + dice_(0, .45f);
            f.speed = (i / 8) % 2 ? .22f : -.17f;
            f.actor = world_->spawn(fishPool_, mat4(1));
        }
        for (int i = 0; i < 120; ++i)
            plankton(dice_(0, 5));
        present(0);
        pipe_ = std::make_unique<gpu::Pipeline>(art_.scene, config,
                                                gpu::Quality{.shadowResolution = 2048,
                                                             .sceneSamples = samples_,
                                                             .photometric = true,
                                                             .reversedDepth = false,
                                                             .materialMaps = true});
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
        if (controls.fly)
            toggleFlight();
        if (flying_) {
            fly(controls, dt);
        } else {
            if (controls.autopilot)
                controls.input = rules_.autopilot();
            else if (controls.steer)
                steer(controls);
            rules_.step(controls.input, dt);
            react();
        }
        const bool still = flying_ || rules_.paused;
        gardens_->tick(still ? 0.f : dt, stress_, *pipe_);
        present(still ? 0.f : dt);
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
        for (const auto& p : {tugPool_, buoyPool_, mantaPool_, pulsePool_, ropePool_, fishPool_, motePool_})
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
    struct Slot {
        play::Actor actor;
        std::uint32_t serial = 0;
    };
    struct Mote {
        play::Actor actor;
        vec3 at{0}, velocity{0}, tint{1};
        float age = 0, life = 1, size = .1f, drag = 1, glow = 0;
    };
    struct Fish {
        play::Actor actor;
        vec2 lane{1};
        float phase = 0, speed = 0;
    };
    struct Popup {
        vec3 at{0};
        std::string text;
        vec3 tint{1};
        float age = 9;
    };

    Rules rules_;
    art::Scenery art_;
    unsigned width_, height_, samples_;
    std::optional<Gardens> gardens_;
    bool stress_ = false;
    std::optional<play::World> world_;
    play::Pool tugPool_, buoyPool_, mantaPool_, pulsePool_, ropePool_, fishPool_, motePool_;
    play::Actor tug_;
    std::array<Slot, maxBuoys> buoys_{};
    std::array<Slot, maxMantas> mantas_{};
    std::array<Slot, maxPulses> pulses_{};
    std::array<Slot, maxTow> ropes_{};
    std::array<Fish, art::fishCount> fish_{};
    std::vector<Mote> motes_;
    static constexpr std::size_t popupLimit = 12;
    std::array<Popup, popupLimit> popups_{};
    std::size_t nextPopup_ = 0;
    art::Dice dice_{77777};
    gpu::Hud hud_;
    float clock_ = 0, squash_ = 0, squashSpeed_ = 0, shake_ = 0, keyTurn_ = 0, relayPop_ = 0;
    float wakeDue_ = 0, planktonDue_ = 0, ventDue_ = 0, banner_ = 0;
    bool flying_ = false;
    vec3 eye_{0};
    float yaw_ = 0, pitch_ = 0;
    std::uint64_t spawned_ = 0, frames_ = 0;
    std::unique_ptr<gpu::Pipeline> pipe_; // Last, so it releases the scene first.

    static mat4 pose(vec3 p, float heading, vec3 scale) {
        return glm::scale(glm::rotate(glm::translate(mat4(1), p), -heading, vec3(0, 1, 0)), scale);
    }
    static vec3 lift(vec2 p, float y) { return {p.x, y, p.y}; }
    render::Node& child(const play::Actor& actor, unsigned index) {
        return art_.scene.nodes[world_->node(actor) + 1 + index];
    }

    // Keeps one pooled actor in step with one rules slot. A new serial means a
    // new object, so its motion history and handle restart.
    void mirror(Slot& slot, bool alive, std::uint32_t serial, const play::Pool& pool, const mat4& m,
                const play::Style& style) {
        if (slot.serial && (!alive || slot.serial != serial)) {
            world_->destroy(slot.actor);
            slot = {};
        }
        if (!alive)
            return;
        if (!slot.serial) {
            slot.actor = world_->spawn(pool, m, style);
            slot.serial = serial;
            ++spawned_;
        } else {
            world_->move(slot.actor, m);
            world_->style(slot.actor, style);
        }
    }

    void mote(vec3 p, vec3 velocity, vec3 tint, float life, float size, float drag = 1.5f, float glow = 0) {
        const auto actor = world_->trySpawn(motePool_, glm::scale(glm::translate(mat4(1), p), vec3(.01f)));
        if (!actor) // A full pool drops decoration and never gameplay.
            return;
        motes_.push_back({*actor, p, velocity, tint, 0, life, size, drag, glow});
        ++spawned_;
    }
    void burst(vec2 p, int count, float speed, vec3 tint, float size, float glow = .4f) {
        for (int i = 0; i < count; ++i) {
            const float angle = dice_(0, 2 * pi), push = speed * dice_(.35f, 1);
            const float radius = size * dice_(.5f, 1.1f), life = dice_(.45f, 1.f);
            mote(lift(p, .3f), {std::cos(angle) * push, dice_(.5f, 2.4f), std::sin(angle) * push}, tint,
                 life, radius, 2.4f, glow);
        }
    }
    void plankton(float age = 0) {
        const auto& c = art::palette();
        // Draw in a fixed order. Only braced initializer elements are
        // sequenced left to right, ordinary call arguments are not.
        const float z = dice_(-11, 11), y = dice_(-.4f, .9f);
        const vec3 p{dice_(-18, 18), y, z};
        const float radius = dice_(.022f, .05f), life = dice_(4, 7);
        const auto tint = dice_(0, 1) < .75f ? c.turquoise : c.yellow;
        mote(p, {dice_(-.2f, .2f), dice_(.02f, .12f), dice_(-.2f, .2f)}, tint, life, radius, 0, .5f);
        if (!motes_.empty())
            motes_.back().age = std::min(age, motes_.back().life * .8f);
    }
    void popup(vec2 p, std::string text, vec3 tint) {
        popups_[nextPopup_] = {lift(p, 1), std::move(text), tint, 0};
        nextPopup_ = (nextPopup_ + 1) % popups_.size();
    }

    void react() {
        const auto& c = art::palette();
        for (const auto& e : rules_.events()) {
            switch (e.kind) {
            case Kind::pickup:
                burst(e.at, 12, 3.4f, c.yellow, .1f, .8f);
                squashSpeed_ += 4;
                break;
            case Kind::deliver:
                burst({0, 0}, 14, 5, c.orange, .12f, 1);
                burst(e.at, 8, 3, c.turquoise, .1f, .6f);
                popup(e.at, "+" + std::to_string(e.value), c.yellow);
                relayPop_ = 1;
                squashSpeed_ -= 3;
                break;
            case Kind::severed:
                burst(e.at, 18, 4.5f, c.cream, .1f);
                popup(e.at, "LINE CUT", c.coral);
                break;
            case Kind::hit:
                burst(e.at, 34, 7, c.coral, .15f, .7f);
                shake_ = 1;
                squashSpeed_ -= 9;
                break;
            case Kind::dash:
                burst(e.at, 18, 4, c.cream, .12f, .2f);
                squashSpeed_ += 8;
                break;
            case Kind::ride:
                burst(e.at, 26, 6.5f, c.pink, .12f, 1);
                popup(e.at, "WAVE RIDE +50", c.pink);
                break;
            case Kind::shelter:
                popup(e.at, "SHELTERED", c.turquoise);
                break;
            case Kind::pulse:
                burst(e.at, 20, 4, c.pink, .12f, .8f);
                break;
            case Kind::tide:
                banner_ = 2.4f;
                break;
            case Kind::clear:
            case Kind::won:
                for (int i = 0; i < 5; ++i)
                    burst({dice_(-3, 3), dice_(-3, 3)}, 14, 8, i % 2 ? c.yellow : c.turquoise, .15f, 1);
                relayPop_ = 1;
                break;
            case Kind::lost:
                shake_ = 1;
                break;
            }
        }
    }

    void present(float dt) {
        const auto& c = art::palette();
        auto& scene = art_.scene;
        clock_ += dt;
        banner_ = std::max(0.f, banner_ - dt);
        shake_ = std::max(0.f, shake_ - dt * 2.4f);
        relayPop_ = std::max(0.f, relayPop_ - dt * 2.2f);
        for (int i = 0; i < 4; ++i) { // Short steps keep the spring stable after a stall.
            const float h = dt / 4;
            squashSpeed_ += (-190 * squash_ - 13 * squashSpeed_) * h;
            squash_ = std::clamp(squash_ + squashSpeed_ * h, -.3f, .3f);
        }

        const auto& tug = rules_.tug;
        const float speed = glm::length(tug.velocity);
        const float stretch = squash_ + std::clamp(speed * .006f, 0.f, .1f);
        const bool blink = tug.invulnerable > .12f && std::sin(clock_ * 34) > 0;
        play::Style tugStyle;
        tugStyle.flash = blink ? vec3(.9f, .35f, .2f) : tug.dash > 0 ? vec3(.05f, .5f, .45f) : vec3(0);
        tugStyle.visible = rules_.phase != Phase::lost || rules_.hull > 0 || std::sin(clock_ * 9) > -.4f;
        const auto tugPose =
            pose(lift(tug.at, .16f + .05f * std::sin(clock_ * 3)), tug.heading,
                 vec3(1.12f * (1 + stretch), 1.12f * (1 - .5f * stretch), 1.12f * (1 - .6f * stretch)));
        world_->move(tug_, glm::rotate(tugPose, .07f * std::sin(clock_ * 2.3f), vec3(1, 0, 0)));
        world_->style(tug_, tugStyle);
        keyTurn_ = std::remainder(keyTurn_ + dt * (1.5f + speed * 1.1f + (tug.dash > 0 ? 30.f : 0.f)), 2 * pi);
        child(tug_, 1).local = glm::rotate(art::at({-.86f, .22f, 0}), keyTurn_, vec3(1, 0, 0));

        for (std::size_t i = 0; i < buoys_.size(); ++i) {
            const auto& b = rules_.buoys[i];
            const bool alive = b.state != Float::none;
            const bool loose = b.state == Float::loose;
            const float grow = loose ? std::clamp(b.age * 4 + .2f, .2f, 1.f) : 1.f;
            const float sink = loose ? std::clamp((buoyLife - b.age) / 1.2f, .15f, 1.f) : 1.f;
            const float bob = std::sin(clock_ * 2.6f + float(i) * 1.7f);
            play::Style style;
            if (loose && b.age > buoyLife - 5 && std::sin(clock_ * 12) > 0)
                style.flash = c.coral * .6f;
            else if (!loose)
                style.flash = vec3(.01f, .12f, .11f);
            auto m = pose(lift(b.at, .02f + .07f * bob - .5f * (1 - sink)), clock_ * .5f + float(i),
                          vec3(grow * (1 + .04f * bob), grow * (1 - .05f * bob), grow * (1 + .04f * bob)));
            m = glm::rotate(m, .12f * std::sin(clock_ * 1.9f + float(i)), vec3(1, 0, 0));
            mirror(buoys_[i], alive, b.serial, buoyPool_, m, style);
            if (alive && loose)
                child(buoys_[i].actor, 2).local =
                    art::at({0, -.12f, 0}, vec3(1.08f + .12f * std::sin(clock_ * 4 + float(i))));
            else if (alive)
                child(buoys_[i].actor, 2).local = art::at({0, -.12f, 0}, vec3(.72f));
        }

        auto ahead = tug.at - vec2(std::cos(tug.heading), std::sin(tug.heading)) * .8f;
        for (std::size_t i = 0; i < ropes_.size(); ++i) {
            const bool tied = int(i) < rules_.towed;
            const auto next = tied ? rules_.buoys[rules_.tow[i]].at : ahead;
            const auto along = next - ahead;
            const float span = std::max(.05f, glm::length(along));
            const auto way = unit(along);
            const mat4 m(vec4(way.x * span, 0, way.y * span, 0), vec4(0, 1, 0, 0), vec4(-way.y, 0, way.x, 0),
                         vec4(lift((ahead + next) * .5f, .1f), 1));
            mirror(ropes_[i], tied, 1, ropePool_, m, {});
            ahead = next;
        }

        for (std::size_t i = 0; i < mantas_.size(); ++i) {
            const auto& b = rules_.mantas[i];
            const float beat = b.age * 5.2f + b.phase + float(i) * .4f;
            const float size = 1.06f * std::clamp(b.age * 3 + .3f, .3f, 1.f);
            mirror(mantas_[i], b.alive, b.serial, mantaPool_,
                   pose(lift(b.at, .55f + .08f * std::sin(beat)), b.heading, vec3(size)), {});
            if (!b.alive)
                continue;
            const float flap = .42f * std::sin(beat);
            child(mantas_[i].actor, 1).local = glm::rotate(mat4(1), flap, vec3(1, 0, 0));
            child(mantas_[i].actor, 2).local = glm::rotate(mat4(1), -flap, vec3(1, 0, 0));
        }

        for (std::size_t i = 0; i < pulses_.size(); ++i) {
            const auto& p = rules_.pulses[i];
            const float fade = p.reach > 0 ? std::clamp((p.reach - p.radius) / 1.6f, 0.f, 1.f) : 1.f;
            play::Style style;
            style.flash = c.coral * (1.2f * fade);
            const float r = std::max(.1f, p.radius);
            mirror(pulses_[i], p.alive, p.serial, pulsePool_,
                   pose(lift(p.at, .02f), 0, vec3(r, std::max(.15f, 3 * fade), r)), style);
        }

        for (auto& f : fish_) {
            const float angle = f.phase + clock_ * f.speed;
            const vec2 p{std::cos(angle) * f.lane.x, std::sin(angle) * f.lane.y};
            const vec2 way = vec2{-std::sin(angle) * f.lane.x, std::cos(angle) * f.lane.y} * (f.speed < 0 ? -1.f : 1.f);
            const float wiggle = .22f * std::sin(clock_ * 9 + f.phase * 20);
            world_->move(f.actor, pose(lift(p, -.36f), std::atan2(way.y, way.x) + wiggle, vec3(.9f)));
        }
        animateMotes(dt);

        for (std::size_t i = 0; i < art_.ventGlow.size(); ++i) {
            const float charge = rules_.ventCharge(i), throb = charge * (1 + .18f * std::sin(clock_ * 26));
            scene.nodes[art_.ventGlow[i]].local =
                art::at({ventSites[i].x, .18f + .14f * charge, ventSites[i].y}, vec3(.45f + 1.15f * throb));
        }
        scene.nodes[art_.beacon].local =
            glm::scale(glm::rotate(art::at({0, 3, 0}), -clock_ * .8f, vec3(0, 1, 0)), vec3(1 + .25f * relayPop_));
        for (int i = 0; i < 2; ++i) { // The texture repeats every seven units.
            const float t = std::fmod(clock_ * (i ? .31f : .24f), 7.f);
            scene.nodes[art_.caustics[i]].local =
                art::at(i ? vec3(3.1f - t, art::seabed + .08f, 1.7f + t) : vec3(t, art::seabed + .05f, 0));
        }
        const float ready = rules_.towed > 0 ? 1.5f + .9f * std::sin(clock_ * 6) : .7f;
        scene.materials[art_.dockMaterial].emissive = c.turquoise * (ready + 2.5f * relayPop_);
        scene.materials[art_.polypMaterial].emissive = c.turquoise * (1.9f + .7f * std::sin(clock_ * 1.6f));
        if (art_.wings && world_->live(mantaPool_) && art_.wings->pose(clock_))
            gardens_->publishVertices(art_.wings->vertices());
        world_->update();
        for (auto& p : popups_)
            p.age += dt;
    }

    void animateMotes(float dt) {
        const auto& c = art::palette();
        const auto due = [&](float& bank, float rate, auto&& emit) {
            bank = std::min(bank + dt * rate, 12.f);
            for (; bank >= 1; bank -= 1)
                emit();
        };
        due(planktonDue_, 25, [&] { plankton(); });
        const auto& tug = rules_.tug;
        const float speed = glm::length(tug.velocity);
        if (rules_.running() && speed > 1)
            due(wakeDue_, tug.dash > 0 ? 130.f : 9 + speed * 4, [&] {
                const vec2 way(std::cos(tug.heading), std::sin(tug.heading));
                const vec2 side = vec2(-way.y, way.x) * dice_(-.35f, .35f), back = side * 2.f - way * dice_(.4f, 1.6f);
                const float radius = dice_(.05f, .12f), life = dice_(.5f, 1.1f);
                const auto tint = glm::mix(c.cream, c.turquoise, dice_(0, .7f));
                mote(lift(tug.at - way * .95f + side, .05f), {back.x, dice_(.1f, .5f), back.y},
                     tint, life, radius, 1.2f, .12f);
            });
        for (std::size_t i = 0; i < rules_.vents.size(); ++i)
            if (rules_.ventCharge(i) > 0)
                due(ventDue_, 22, [&] {
                    const float radius = dice_(.05f, .1f), life = dice_(.4f, .8f);
                    mote(lift(ventSites[i], .3f), {dice_(-.6f, .6f), dice_(.8f, 2), dice_(-.6f, .6f)}, c.pink,
                         life, radius, 1, .8f);
                });
        const auto flow = rules_.flow();
        for (std::size_t i = 0; i < motes_.size();) {
            auto& m = motes_[i];
            m.age += dt;
            if (m.age >= m.life) {
                world_->destroy(m.actor);
                m = motes_.back();
                motes_.pop_back();
                continue;
            }
            m.velocity *= std::exp(-m.drag * dt);
            m.at += (m.velocity + lift(flow, 0) * .7f) * dt;
            const float t = m.age / m.life;
            const float size = std::max(.004f, m.size * std::min(1.f, 8 * t) * std::sqrt(std::max(0.f, 1 - t)));
            play::Style style;
            style.tint = m.tint;
            style.flash = m.tint * m.glow;
            world_->move(m.actor, glm::scale(glm::translate(mat4(1), m.at), vec3(size)));
            world_->style(m.actor, style);
            ++i;
        }
    }

    void toggleFlight() {
        flying_ = !flying_;
        if (!flying_)
            return; // The overhead lens is derived every frame, so it returns
                    // exactly.
        const auto lens = overhead();
        eye_ = lens.eye + lens.forward * 18.f;
        yaw_ = 0;
        pitch_ = std::asin(std::clamp(lens.forward.y, -1.f, 1.f));
    }
    [[nodiscard]] vec3 facing() const {
        return glm::normalize(
            vec3(std::sin(yaw_) * std::cos(pitch_), std::sin(pitch_), -std::cos(yaw_) * std::cos(pitch_)));
    }
    void fly(const Controls& controls, float dt) {
        const auto safe = [](float v) { return std::isfinite(v) ? v : 0.f; };
        yaw_ = std::remainder(yaw_ + safe(controls.look.x), 2 * pi);
        pitch_ = std::clamp(pitch_ + safe(controls.look.y), -1.5f, 1.5f);
        const vec3 ahead = facing(), side(std::cos(yaw_), 0, std::sin(yaw_));
        const float rate = 11 * dt;
        eye_ += (ahead * -safe(controls.input.move.y) + side * safe(controls.input.move.x) +
                 vec3(0, 1, 0) * std::clamp(safe(controls.rise), -1.f, 1.f)) *
                rate;
        eye_ = glm::clamp(eye_, vec3(-45, -.3f, -35), vec3(45, 45, 45));
    }
    [[nodiscard]] float aspect() const { return float(width_) / float(height_); }
    [[nodiscard]] render::Perspective overhead() const {
        const auto forward = glm::normalize(vec3(0, -1, -.36f));
        const float jolt = shake_ * shake_ * .32f;
        const vec3 focus(rules_.tug.at.x * .035f + jolt * std::sin(clock_ * 61), 0,
                         rules_.tug.at.y * .03f - .55f + jolt * std::sin(clock_ * 47 + 1));
        const float height = std::max(21.f, 35.f / aspect());
        return {focus - forward * 45.f, forward, glm::radians(40.f), aspect(), .1f, 110.f, {0, 1, 0}, height};
    }
    [[nodiscard]] render::Perspective lens() const {
        if (!flying_)
            return overhead();
        return {eye_, facing(), glm::radians(55.f), aspect(), .05f, 170.f};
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
        gpu::Lighting light;
        light.clear = vec4(art::palette().deep * .5f, 1);
        light.direction = glm::normalize(vec3(-.62f, 1.f, -.42f));
        light.radiance = {4.1f, 3.65f, 2.95f};
        light.ambient = {.3f, .42f, .47f};
        light.pointPosition = {0, 4.2f, 1.2f};
        light.pointIntensity = vec3(9.f, 5.2f, 1.9f) * (1 + 1.5f * relayPop_);
        gpu::Effects fx;
        fx.extent = 22; // Covers the arena. The coral frame may leave the map and
                        // stays lit.
        fx.bias = .03f;
        fx.penumbra = 2.5f;
        fx.indirect = fx.bounceRadius = fx.reflections = fx.feedback = 0;
        fx.samples = samples_;
        fx.finish = {.filmic = true, .contrast = 1.05f, .saturation = 1.2f, .bloom = .35f};
        const render::ViewInput view{
            .camera = lens(), .width = width_, .height = height_, .time = clock_, .jitter = false};
        hud(view.camera);
        pipe_->setHud(hud_);
        pipe_->draw(view, light, fx, gardens_->policy(world_->policy(1u)));
    }

    void label(std::string_view text, float x, float y, float size, vec3 tint, float alpha = 1) {
        const vec2 cell(float(shift::font::cellWidth) * size, float(shift::font::cellHeight) * size);
        const float drop = std::max(1.f, std::floor(size * .5f + .5f));
        x = std::floor(x);
        y = std::floor(y);
        hud_.text(art_.font, text, {x + drop, y + drop}, cell, {.01f, .08f, .12f, .85f * alpha});
        hud_.text(art_.font, text, {x, y}, cell, vec4(tint, alpha));
    }
    void centred(std::string_view text, float y, float size, vec3 tint, float alpha = 1) {
        label(text, (float(width_) - shift::font::width(text, size)) * .5f, y, size, tint, alpha);
    }
    void bar(float x, float y, float w, float h, float fill, vec3 tint, float edge) {
        hud_.rect({x - edge, y - edge, w + 2 * edge, h + 2 * edge}, {.02f, .12f, .17f, .85f});
        hud_.rect({x, y, w, h}, {.1f, .28f, .34f, .9f});
        hud_.rect({x, y, std::floor(w * std::clamp(fill, 0.f, 1.f)), h}, vec4(tint, 1));
    }

    void hud(const render::Perspective& camera) {
        // HUD colours are display encoded. These match the toy palette by eye.
        const vec3 cream(1, .94f, .82f), coral(1, .42f, .33f), orange(1, .64f, .25f), teal(.3f, .93f, .86f),
            dim(.36f, .56f, .6f);
        hud_.clear();
        const float w = float(width_), h = float(height_);
        const float s = std::max(1.f, std::floor(std::min(h / 300, w / 400) + .35f)); // Whole texels stay crisp.
        const float pad = 6 * s, line = 10 * s;
        const auto& r = rules_;
        // Anchor newest awards first. Move older ones only along their rise axis,
        // to the nearest clear edge of another label or the tide announcement.
        struct Box {
            float left, right, top, bottom;
        };
        std::array<Box, popupLimit + 1> occupied{};
        std::size_t used = 0;
        if (!flying_ && r.phase == Phase::play && !r.paused && banner_ > 0) {
            const float half = shift::font::width("BRING 00 LIGHTS TO THE RELAY", s) * .5f;
            occupied[used++] = {w * .5f - half, w * .5f + half, h * .3f, h * .3f + 38 * s};
        }
        const float top = flying_ ? pad : 2 * pad + 2 * line + 3 * s;
        const float bottom = h - line - pad;
        for (std::size_t i = 0; i < popupLimit; ++i) {
            const auto& p = popups_[(nextPopup_ + popupLimit - 1 - i) % popupLimit];
            if (p.age >= 1.1f)
                continue;
            const auto spot = camera.project(p.at + vec3(0, p.age * 1.2f, -p.age));
            if (!spot || !spot->inside || top + line > bottom)
                continue;
            const float width = shift::font::width(p.text, s);
            const float x = std::clamp(spot->uv.x * w - width * .5f, pad, std::max(pad, w - pad - width));
            const float anchor = std::clamp(spot->uv.y * h, top, bottom - line);
            float y = -1;
            auto offer = [&](float row) {
                if (row < top || row + line > bottom || (y >= 0 && std::abs(row - anchor) >= std::abs(y - anchor)))
                    return;
                for (std::size_t j = 0; j < used; ++j) {
                    const auto& b = occupied[j];
                    if (x < b.right + 2 * s && x + width + 2 * s > b.left && row < b.bottom && row + line > b.top)
                        return;
                }
                y = row;
            };
            offer(anchor);
            if (y < 0) {
                for (std::size_t j = 0; j < used; ++j) {
                    offer(occupied[j].top - line);
                    offer(occupied[j].bottom);
                }
            }
            if (y >= 0) {
                occupied[used++] = {x, x + width, y, y + line};
                label(p.text, x, y, s, glm::sqrt(p.tint), std::clamp((1.1f - p.age) * 3, 0.f, 1.f));
            }
        }
        if (flying_) {
            hud_.rect({0, h - line - pad, w, line + pad}, {.02f, .1f, .15f, .7f});
            centred("FREE FLIGHT  WASD MOVE  Q E HEIGHT  ` RETURNS", h - line, flightScale(w, s), teal);
            return;
        }
        if (r.phase != Phase::title) {
            for (const auto& m : r.mantas) { // Warn before a flock crosses the edge.
                if (!m.alive || !m.leader || m.age > 2.5f)
                    continue;
                const auto spot = camera.project(lift(m.at, .5f));
                if (!spot || spot->inside)
                    continue;
                const vec2 uv = glm::clamp(spot->uv, vec2(.02f, .13f), vec2(.97f, .9f));
                if (std::sin(clock_ * 16) > -.3f)
                    label("!", uv.x * w - 3 * s, uv.y * h - 4 * s, 2 * s, coral);
            }
            hud_.rect({0, 0, w, 2 * pad + 2 * line}, {.02f, .12f, .17f, .72f});
            hud_.rect({0, 2 * pad + 2 * line, w, s}, vec4(coral, 1));
            label("SCORE " + std::to_string(r.score), pad, pad, s, cream);
            label("HULL", pad, pad + line, s, dim);
            for (int i = 0; i < hullFull; ++i)
                bar(pad + (28 + 11 * float(i)) * s, pad + line + s, 8 * s, 5 * s, i < r.hull ? 1.f : 0.f, coral, s);
            centred("TIDE " + std::to_string(r.tide + 1) + " OF " + std::to_string(tides), pad, s, cream);
            const float pip = 7 * s, start = (w - pip * float(r.quota())) * .5f;
            const std::string diamond(1, shift::font::iconDiamond);
            for (int i = 0; i < r.quota(); ++i) {
                const bool aboard = i >= r.delivered && i < r.delivered + r.towed;
                label(diamond, start + pip * float(i), pad + line, s, i < r.delivered ? orange : aboard ? teal : dim);
            }
            const int seconds = int(std::ceil(r.left));
            const auto clock = std::to_string(seconds) + "S";
            const bool urgent = seconds <= 10 && r.phase == Phase::play && std::sin(clock_ * 9) > 0;
            label(clock, w - pad - shift::font::width(clock, s), pad, s, urgent ? coral : cream);
            label("SPRING", w - pad - 78 * s, pad + line, s, dim);
            bar(w - pad - 37 * s, pad + line + s, 36 * s, 5 * s, r.charge, r.charge >= dashCost ? teal : orange, s);
            const auto flow = r.flow();
            if (glm::length(flow) > .12f) {
                const bool wide = std::abs(flow.x) > std::abs(flow.y);
                const char arrow = wide ? (flow.x > 0 ? shift::font::iconRight : shift::font::iconLeft)
                                        : (flow.y > 0 ? shift::font::iconDown : shift::font::iconUp);
                label(std::string("DRIFT ") + arrow, pad, h - line, s, teal);
            }
        }
        if (r.phase == Phase::title) {
            panel(96 * s);
            const float y = h * .5f - 40 * s;
            centred("TIDAL RELAY", y, titleScale(w, s), orange);
            centred("TOW LOST LIGHTS HOME", y + 30 * s, s, cream);
            centred("WASD OR HOLD THE POINTER TO STEER", y + 46 * s, s, teal);
            centred("SPACE SPRINGS THROUGH PINK WAVES", y + 57 * s, s, teal);
            if (std::sin(clock_ * 4) > -.5f)
                centred("PRESS ENTER OR SPACE", y + 73 * s, s, orange);
        } else if (r.paused) {
            panel(46 * s);
            centred("PAUSED", h * .5f - 16 * s, 2 * s, cream);
            centred("P RESUMES  R RESTARTS", h * .5f + 6 * s, s, teal);
        } else if (r.phase == Phase::clear) {
            panel(46 * s);
            centred("TIDE CLEARED", h * .5f - 16 * s, 2 * s, orange);
            centred("HULL PATCHED  NEXT TIDE RISING", h * .5f + 6 * s, s, cream);
        } else if (r.phase == Phase::won || r.phase == Phase::lost) {
            const bool won = r.phase == Phase::won;
            panel(70 * s);
            centred(won           ? "ALL LIGHTS HOME"
                    : r.hull == 0 ? "TUG OVERBOARD"
                                  : "THE TIDE WENT OUT",
                    h * .5f - 28 * s, 2 * s, won ? orange : coral);
            centred("SCORE " + std::to_string(r.score) + "  BEST " + std::to_string(r.best), h * .5f - 4 * s, s, cream);
            centred(std::to_string(r.rescued) + " LIGHTS RESCUED", h * .5f + 7 * s, s, teal);
            centred("ENTER SAILS AGAIN", h * .5f + 21 * s, s, cream);
        } else if (banner_ > 0) {
            const float alpha = std::clamp(banner_ * 2, 0.f, 1.f);
            centred("TIDE " + std::to_string(r.tide + 1), h * .3f, 3 * s, orange, alpha);
            centred("BRING " + std::to_string(r.quota()) + " LIGHTS TO THE RELAY", h * .3f + 28 * s, s, cream, alpha);
        }
    }
    void panel(float height) {
        const float h = float(height_), y = std::floor((h - height) * .5f);
        hud_.rect({0, y, float(width_), height}, {.02f, .12f, .17f, .78f});
        hud_.rect({0, y, float(width_), 2}, {1, .42f, .33f, 1});
        hud_.rect({0, y + height - 2, float(width_), 2}, {.3f, .93f, .86f, 1});
    }
    static float titleScale(float w, float s) { return w > shift::font::width("TIDAL RELAY", 3 * s) ? 3 * s : 2 * s; }
    static float flightScale(float w, float s) {
        return shift::font::width("FREE FLIGHT  WASD MOVE  Q E HEIGHT  ` RETURNS", s) < w ? s : std::max(1.f, s - 1);
    }
};
} // namespace tidal
