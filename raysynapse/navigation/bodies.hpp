#pragma once
// Turns bodies of RaySynapse::physics into obstacles while they are at rest, such as crates, rubble or a parked car.
//
//     raysynapse::navigation::Bodies blocks(world, map);
//     blocks.add(crate, raysynapse::navigation::box({1, 1, 1}));
//     // In every step of the game:
//     world.update(tick);
//     blocks.update();
//     map.update();
//
// A moving body is no obstacle, because its tiles would have to be built again in every step. After a load of the world and
// the map the bodies become obstacles again once they have rested. A body that rests where the map cannot take its shape,
// such as beyond its farthest tile, is no obstacle, and Map::problems() says why.
//
// CMake: RaySynapse::navigation and RaySynapse::physics.

#include "../physics/physics.hpp"
#include "navigation.hpp"

#include <algorithm>
#include <cmath>

namespace raysynapse::navigation {
class Bodies {
    struct One {
        physics::Body body;
        Shape shape;
        Pose at;
        Obstacle obstacle;
        unsigned still = 0; // Updates without motion.
    };
    const physics::World& world;
    Map& map;
    std::vector<One> all;
    unsigned rest;

  public:
    // Both must outlive this object. `rest` is the number of updates without motion after which a body is an obstacle.
    Bodies(const physics::World& world, Map& map, unsigned rest = 15) : world(world), map(map), rest(std::max(rest, 1u)) {}

    // `shape` is the volume that it blocks, relative to the origin of the body.
    void add(physics::Body body, const Shape& shape) { all.push_back({.body = body, .shape = shape, .at = {}, .obstacle = {}}); }
    void remove(physics::Body body) {
        std::erase_if(all, [&](const One& one) {
            if (one.body == body && one.obstacle)
                map.remove(one.obstacle);
            return one.body == body;
        });
    }
    // Call once per step, before Map::update(). Destroyed bodies are removed.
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
            } else if (one.still < rest && ++one.still == rest)
                one.obstacle = map.settle(one.shape, one.at);
            return false;
        });
    }
};
} // namespace raysynapse::navigation
