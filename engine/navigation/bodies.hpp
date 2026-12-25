#pragma once
// Bodies of engine::physics that are in the way when they lie still: crates, rubble, a car that has stopped.
//
//     engine::navigation::Bodies blocks(world, map);
//     blocks.add(crate, engine::navigation::box({1, 1, 1}));
//     // In every step of the game:
//     world.update(tick);
//     blocks.update();
//     map.update();
//
// While a body moves, the ground under it is free, since it would have to be built again in every step. After a load of
// the world and the map they are in the way again as soon as they have rested.
//
// CMake: engine::navigation and engine::physics.

#include "../physics/physics.hpp"
#include "navigation.hpp"

#include <algorithm>
#include <cmath>

namespace engine::navigation {
class Bodies {
    struct One {
        physics::Body body;
        Shape shape;
        Pose at;
        Obstacle obstacle;
        unsigned still = 0; // Updates.
    };
    const physics::World& world;
    Map& map;
    std::vector<One> all;
    unsigned rest;

  public:
    // Both must outlive it. A body is in the way when it has not moved for so many updates.
    Bodies(const physics::World& world, Map& map, unsigned rest = 15) : world(world), map(map), rest(std::max(rest, 1u)) {}

    // The shape is what it takes away from the ground, around the origin of the body.
    void add(physics::Body body, const Shape& shape) { all.push_back({.body = body, .shape = shape, .at = {}, .obstacle = {}}); }
    void remove(physics::Body body) {
        std::erase_if(all, [&](const One& one) {
            if (one.body == body && one.obstacle)
                map.remove(one.obstacle);
            return one.body == body;
        });
    }
    // Once in every step, before Map::update(). A body that is gone is forgotten.
    void update() {
        std::erase_if(all, [&](One& one) {
            if (!world.alive(one.body)) {
                if (one.obstacle)
                    map.remove(one.obstacle);
                return true;
            }
            const auto now = world.where(one.body);
            const bool moved = glm::distance(now.at, one.at.at) > .05f || std::abs(glm::dot(now.turn, one.at.turn)) < .999f; // 5 cm or 5 degrees.
            if (moved) {
                if (one.obstacle)
                    map.remove(one.obstacle);
                one.obstacle = {}, one.still = 0, one.at = {now.at, now.turn};
            } else if (!one.obstacle && ++one.still >= rest)
                one.obstacle = map.block(one.shape, one.at, false);
            return false;
        });
    }
};
} // namespace engine::navigation
