# Guards that patrol and chase

Guards walk from post to post through the level that `game.json` names. Who sees the player runs after them, and goes back after losing them. See [find the way](../navigation.md).

```cpp
#include "host/world.hpp"
#include <raysynapse/navigation/crowd.hpp>
#include <raysynapse/navigation/level.hpp>
class Guards {
    struct Guard {
        raysynapse::stage::Object object;
        std::vector<glm::vec3> posts;
        std::size_t next = 0;
        float lost = 9; // Seconds since it saw the player.
    };
    raysynapse::stage::Stage& stage;
    raysynapse::navigation::Map map;
    raysynapse::navigation::Crowd crowd{map};
    std::vector<Guard> all;
    bool sees(const raysynapse::navigation::Agent& guard, glm::vec3 player) const {
        const auto way = player - guard.at; // Within 12 metres, not behind them, and no wall between.
        const auto here = map.nearest(guard.at);
        return here && glm::length(way) < 12 && glm::dot(way, guard.facing) > 0 && !map.line(*here, player).wall;
    }

  public:
    explicit Guards(host::World& world) : stage(world.stage) {
        raysynapse::navigation::LevelGround ground(world.level->file(), map); // The level must be there.
        map.finish();
    }
    void add(raysynapse::stage::Model model, std::vector<glm::vec3> posts) {
        crowd.add({.at = posts.at(0), .speed = 4, .tag = all.size()});
        all.push_back({stage.spawn(model, glm::translate(glm::mat4(1), posts[0])), posts});
    }
    void update(glm::vec3 player, float seconds) { // Once a frame.
        map.update();
        crowd.update(seconds);
        for (const auto& agent : crowd.agents()) {
            auto& guard = all[agent.tag];
            const bool chased = guard.lost < 3;
            guard.lost = sees(agent, player) ? 0 : guard.lost + seconds;
            if (guard.lost == 0)
                crowd.go(agent.member, player, {.stop = 1});
            else if (guard.lost >= 3 && (chased || agent.doing != raysynapse::navigation::Doing::going))
                crowd.go(agent.member, guard.posts[guard.next++ % guard.posts.size()], {.pace = .4f});
            stage.move(guard.object, glm::rotate(glm::translate(glm::mat4(1), agent.at), std::atan2(agent.facing.x, agent.facing.z), glm::vec3(0, 1, 0)));
        }
    }
};
```

## What you should see

Guards stroll from post to post and walk around walls and each other. Step in front of one and they run to where they last saw you.

## Likely mistakes

- **They stand still**: a post is not on the ground. `crowd.state(member).why` says so.
- **They run into crates**: crates that the game adds need `map.block`.
- **They see through a window or not over a table**: `map.line` looks along the ground. Use a ray of the physics world for eyes.
