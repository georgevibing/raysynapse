#pragma once
// Player animation: a graph over the clips that game.json names for the actions of the player.
// The states, transitions and limits below belong to the game: change them freely. See
// docs/animation-graph.md in the RaySynapse repository.
#include "host/world.hpp"

#include <raysynapse/animation/graph.hpp>

#include <algorithm>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

class Moves {
  public:
    // Pose the player for this frame. speed is 0 standing to 1 walking, turn is radians per
    // second (left is positive) and eye is a point in the world the head follows. False when
    // the model has no animation or its graph cannot be built: play a clip instead.
    bool drive(host::World& world, const host::Model& model, const glm::mat4& placed, float seconds, float speed,
               float turn, glm::vec3 eye) {
        using namespace raysynapse::animation;
        auto* player = world.stage.player(model.object);
        const auto* rig = world.stage.rig(model.model);
        if (!player || !rig)
            return false;
        if (!tried || built != model.model || actions != model.actions) {
            // Same file, new actions: blend into the new graph. A new file has a new rig, so
            // start again. If the new graph cannot be built, keep the one that works.
            const bool sameRig = animator && built == model.model;
            const bool replaced = built != model.model;
            built = model.model, actions = model.actions, tried = true;
            if (replaced)
                animator.reset(), graph.reset(); // The old graph names the old file's clips.
            try {
                auto next = std::make_unique<Graph>(*rig, describe(*rig, model));
                if (sameRig)
                    animator->bind(*next);
                else
                    animator.emplace(*next);
                graph = std::move(next); // After bind, so the old graph outlives the switch.
            } catch (const std::invalid_argument& error) {
                std::cerr << model.name << ": " << error.what() << (animator ? ". Kept the last graph.\n" : "\n");
            }
        }
        if (!animator)
            return false;
        // Ease the speed so pressing a key blends Idle into Walk instead of switching.
        pace += (std::clamp(speed, 0.f, 1.f) - pace) * std::min(1.f, 8 * seconds);
        animator->set("speed", pace);
        animator->set("turning", std::abs(turn));
        animator->set("spin", turn * spinPerRadian);
        if (graph->looks()) {
            // Follow the eye while it is in front of the model. +Z is the model's front.
            const glm::vec3 local(glm::inverse(placed) * glm::vec4(eye, 1));
            const float ahead = local.z / std::max(glm::length(glm::vec2(local.x, local.z)), 1e-4f);
            attention += (glm::smoothstep(-.2f, .4f, ahead) - attention) * std::min(1.f, 4 * seconds);
            animator->look(0, local, attention);
        }
        return animator->update(seconds) && (animator->solve(), animator->apply(*player));
    }
    [[nodiscard]] std::string_view stateName() const {
        return graph && animator && graph->layers() ? graph->stateName(0, animator->state(0)) : std::string_view{};
    }

  private:
    // Turns of the Turn clip for each radian the robot turns: wheel track over wheel radius, per 2 pi.
    static constexpr float spinPerRadian = .405f / .26f / 6.2832f;

    // Idle blends into Walk by speed. Turning on the spot plays Turn, backward for a right turn.
    static raysynapse::animation::graph::Description describe(const raysynapse::animation::Rig& rig, const host::Model& model) {
        namespace g = raysynapse::animation::graph;
        const auto clip = [&](std::string_view action) {
            int i = model.clipOf(action);
            if (i < 0)
                i = model.clipOf("idle"); // A model without Turn idles.
            if (i < 0 || std::size_t(i) >= rig.clips.size())
                throw std::invalid_argument("game.json gives the player no clip for \"" + std::string(action) + "\"");
            return rig.clips[std::size_t(i)].name;
        };
        g::Description d;
        d.parameters = {{"speed"}, {"turning"}, {"spin"}};
        d.layers = {{"body",
                     {{"move", "", {{clip("idle"), {0, 0}}, {clip("walk"), {1, 0}}}, "speed"},
                      {"turn", clip("turn"), {}, "", "", true, 1, "spin"}},
                     {{"move", "turn", {{"turning", g::Is::greater, .3f}, {"speed", g::Is::less, .05f}}, .3f},
                      {"turn", "move", {{"speed", g::Is::atLeast, .05f}}, .15f, -1, g::Ease::smooth, 1},
                      {"turn", "move", {{"turning", g::Is::atMost, .3f}}, .3f}}}};
        // The robot's chest and head turn toward the camera. Other models skip this.
        if (rig.bone("Torso") >= 0 && rig.bone("HeadJoint") >= 0)
            d.looks = {{"camera", {"Torso", "HeadJoint"}, {0, 0, 1}, {glm::radians(6.f), glm::radians(50.f)}}};
        return d;
    }

    std::unique_ptr<raysynapse::animation::Graph> graph;
    std::optional<raysynapse::animation::Animator> animator;
    raysynapse::stage::Model built;
    std::vector<std::pair<std::string, int>> actions;
    float pace = 0, attention = 0;
    bool tried = false;
};
