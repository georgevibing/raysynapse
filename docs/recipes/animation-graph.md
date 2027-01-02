# Drive a character with the animation graph

Build a blend-space `raysynapse::animation::Graph` with transitions and head look-at, then apply it to a stage player.

```cpp
#include "host/world.hpp"
#include <raysynapse/animation/graph.hpp>
#include <memory>

struct CharacterGraph {
    std::unique_ptr<raysynapse::animation::Graph> graph;
    std::unique_ptr<raysynapse::animation::Animator> animator;

    bool init(const host::World& world, const host::Model& model) {
        const auto* rig = world.stage.rig(model.model);
        if (!rig || rig->clip("Idle") < 0 || rig->clip("Walk") < 0) return false;
        namespace g = raysynapse::animation::graph;
        g::Description desc;
        desc.parameters = {{"speed", g::Kind::number, 0.f}, {"wave", g::Kind::trigger}};
        desc.layers = {{"body",
                        {{"locomote", "", {{"Idle", {0, 0}}, {"Walk", {1, 0}}}, "speed"},
                         {"turn", rig->clip("Turn") >= 0 ? "Turn" : "Idle", {}, "", "", false}},
                        {{"locomote", "turn", {{"wave", g::Is::set}}, 0.2f},
                         {"turn", "locomote", {}, 0.2f, 0.9f}}}};
        if (rig->bone("Torso") >= 0 && rig->bone("HeadJoint") >= 0)
            desc.looks = {{"aim", {"Torso", "HeadJoint"}, {0, 0, 1}, {glm::radians(8.f), glm::radians(45.f)}}};
        graph = std::make_unique<raysynapse::animation::Graph>(*rig, desc);
        animator = std::make_unique<raysynapse::animation::Animator>(*graph);
        return true;
    }

    bool step(host::World& world, const host::Model& model, float speed, glm::vec3 localEye, float dt) {
        auto* player = world.stage.player(model.object);
        if (!animator || !player) return false;
        animator->set("speed", speed);
        if (graph->looks() > 0) animator->look(0, localEye, 1.f);
        return animator->update(dt) && (animator->solve(), animator->apply(*player));
    }
};
```

## What you should see

As `speed` moves from `0` to `1`, the character smoothly blends from `Idle` to `Walk` in phase, turns its torso and head toward `localEye`, and plays a one-shot turn when `animator->trigger("wave")` fires.

## Likely mistakes

- **Destroying or moving the `Graph` while an `Animator` borrows it**: keep `Graph` at a stable address (`std::unique_ptr`) that outlives `Animator`, and keep the stage model loaded so the `Rig` stays alive.
- **Forgetting `animator->solve()` before `animator->apply(*player)`**: IK limbs and look-at chains only take effect when `solve()` runs after `update(dt)`.
