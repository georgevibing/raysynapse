# Keep a fight in the picture

Make room for enemies, friends or a goal beside the player, and turn behind a player who walks. Whoever you leave out fades from the framing by itself.

```cpp
#include "host/game.hpp"

#include <raysynapse/render/camera-director.hpp>

#include <vector>

struct FightCamera {
    raysynapse::camera::Subject hero;
    raysynapse::camera::Orbit follow{.distance = 4.6f, .settle = .3f, .recentre = 2, .farthest = 14};
    raysynapse::camera::Director cameras;
    std::vector<raysynapse::camera::Body> company;

    // Once a frame, after everybody has moved. `enemies` are the ones that are alive.
    void update(const host::Input& input, glm::vec3 player, const std::vector<glm::vec3>& enemies, float seconds) {
        hero.move(player + glm::vec3(0, .9f, 0));
        company.clear();
        for (const auto& enemy : enemies)
            if (glm::distance(enemy, player) < 10)
                company.push_back({.position = enemy + glm::vec3(0, .9f, 0), .radius = 1});
        cameras.offer(0u, follow.update(hero, input.look, seconds, company), {.name = "fight"});
        cameras.step(seconds);
    }
};
```

Call `update` at the end of your own `update` and draw with `cameras.frame(width, height)`, as in [follow-camera](follow-camera.md). In a new game pass the list to `follow.update` in `views.hpp`.

## What you should see

The camera moves back and to the side until the player and every close enemy show. When one dies or runs off, it eases back in. Two seconds after you stop looking around, it turns behind the walking player.

## Likely mistakes

- **Everybody on the map in the list**: the camera then always stands at `farthest`. Pass only who matters now.
- **An enemy at the edge is cut off**: raise its `radius` to half its height, or raise `farthest`.
- **The camera turns against the player's wish**: set `recentre` to 0, or offer it as a setting.

See [the guide](../game-cameras.md#keep-several-in-the-picture) for the other fields.
