// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <raysynapse/animation/skin-cache.hpp>
#include <stdexcept>

// Allocate in its final location. Player borrows actor.rig, Pipeline borrows
// scene.
struct Instrument {
    raysynapse::render::Scene scene;
    raysynapse::animation::Actor actor;
    raysynapse::animation::Player player;
    std::array<int, 2> clips;
    int pivot, moving, fixed;
    int selected = 0;
    bool paused = false;
    bool reuse = true;
    raysynapse::animation::SkinCache<raysynapse::animation::Rig> cache{scene, actor, player};

    explicit Instrument(const std::filesystem::path& path)
        : actor(raysynapse::animation::appendActor(scene, path, {.coordinateLimit = 10})),
          clips{actor.rig.clip("Call"), actor.rig.clip("Reply")}, pivot(actor.rig.bone("Armature bar")),
          moving(actor.rig.bone("Moving tip")), fixed(actor.rig.bone("Fixed tip")) {
        if (moving < 0 || fixed < 0 || pivot < 0 || clips[0] < 0 || clips[1] < 0 || !player.bind(actor.rig))
            throw std::invalid_argument("Expected Armature bar, Moving tip, Fixed "
                                        "tip and Call / Reply actions");
        scene.updateWorld();
        // Both supplied actions begin open and reach the first contact at 0.2 s.
        for (int clip : clips) {
            if (!player.play(clip) || closed() || !player.seek(.2) || !closed())
                throw std::invalid_argument("Check the two tip sockets at rest and at frame 12");
        }
        reset();
    }
    Instrument(const Instrument&) = delete;
    Instrument& operator=(const Instrument&) = delete;

    // Both actions must stay unambiguous, including the next Space press.
    bool uniqueActions() const {
        const auto& actions = actor.rig.clips;
        const auto unique = [&](const char* name) {
            return std::count_if(actions.begin(), actions.end(),
                                 [&](const auto& clip) { return clip.name == name; }) == 1;
        };
        return unique("Call") && unique("Reply");
    }

    void pose(bool sampled) {
        if (!sampled || !(reuse ? cache.publish() : actor.skin(scene, player)))
            throw std::runtime_error("Cannot pose the telegraph key");
    }
    void reset() {
        paused = false;
        selected = 0;
        pose(player.play(clips[0]));
    }
    void change() {
        pose(player.play(clips[selected ^ 1], true, .18f));
        selected ^= 1;
        paused = false;
    }
    void seek(double t) {
        if (!std::isfinite(t))
            throw std::invalid_argument("A seek needs a finite time");
        pose(player.seek(std::max(0., t)));
        paused = true;
    }
    void step(double dt) {
        if (!paused && std::isfinite(dt) && dt > 0)
            pose(player.advance(dt));
    }
    // Read the actual blended contact in glTF coordinates, including while
    // seeking.
    glm::vec3 tip() const { return glm::vec3(player.joints()[moving][3]); }
    bool closed() const {
        const glm::vec3 delta = tip() - glm::vec3(player.joints()[fixed][3]);
        return std::abs(delta.y) <= .0002f && glm::length(glm::vec2(delta.x, delta.z)) <= .004f;
    }
};
