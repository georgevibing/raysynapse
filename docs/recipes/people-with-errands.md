# People with errands

Fill a street: everybody picks a place, walks there, waits a moment and picks another one. See [find the way](../navigation.md).

```cpp
#include <raysynapse/navigation/crowd.hpp>
#include <raysynapse/navigation/scene.hpp>
#include <raysynapse/stage/stage.hpp>
#include <random>

class People {
    struct Person {
        raysynapse::stage::Object object;
        float rest = 0; // Seconds until the next errand.
    };
    raysynapse::stage::Stage& stage;
    raysynapse::navigation::Map map;
    raysynapse::navigation::Crowd crowd{map};
    raysynapse::navigation::Obstacle crate;
    std::vector<Person> all;
    std::minstd_rand dice{7};
    float roll() { return float(dice() % 100000) / 100000; }

  public:
    // `street` is what stage.load() returned, and it stands at the origin.
    People(raysynapse::stage::Stage& stage, raysynapse::stage::Model street) : stage(stage) {
        map.add(raysynapse::navigation::meshOf(stage, street)), map.finish();
    }
    void add(raysynapse::stage::Model model, glm::vec3 near) { // Somewhere within 30 metres.
        if (const auto spot = map.random([&] { return roll(); }, near, 30)) {
            crowd.add({.at = spot->at, .speed = 1.2f + .8f * roll(), .tag = all.size()});
            all.push_back({stage.spawn(model, glm::translate(glm::mat4(1), spot->at))});
        }
    }
    void block(glm::vec3 at) { // They go around it from the next frame on.
        map.remove(std::exchange(crate, map.block(raysynapse::navigation::box({1, 1, 1}), {.at = at + glm::vec3(0, .5f, 0)})));
    }
    void update(float seconds) { // Once a frame.
        map.update();
        crowd.update(seconds);
        for (const auto& agent : crowd.agents()) {
            auto& person = all[agent.tag];
            const bool there = agent.doing != raysynapse::navigation::Doing::going && agent.doing != raysynapse::navigation::Doing::waiting;
            if (there && (person.rest -= seconds) <= 0)
                if (const auto goal = map.random([&] { return roll(); }, agent.at, 25))
                    crowd.go(agent.member, goal->at), person.rest = 1 + 4 * roll();
            stage.move(person.object, glm::rotate(glm::translate(glm::mat4(1), agent.at), std::atan2(agent.facing.x, agent.facing.z), glm::vec3(0, 1, 0)));
        }
    }
};
```

## What you should see

Nobody walks through anybody. Two who meet step aside, and a crate in the street sends all of them around it.

## Likely mistakes

- **They slide**: play a walking clip at the length of `agent.velocity`.
- **Fewer than you added, or people in walls**: `near` is not on the ground, or the street is not at the origin. Give `map.add` its place.
