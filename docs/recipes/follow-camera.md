# Follow the player and cut to a second camera

Trail the player with a camera that turns with `input.look`, and show another view while a key is down. A new game already has this in `views.hpp`. Use the recipe in a game made earlier.

```cpp
#include "host/game.hpp"

#include <raysynapse/render/camera-director.hpp>

struct FollowCamera {
    enum class View { play, above };
    raysynapse::camera::Subject hero;
    raysynapse::camera::Orbit follow{.distance = 4.6f, .settle = .3f};
    raysynapse::camera::Director cameras;

    // Once a frame, after the player has moved.
    void update(const host::Input& input, glm::vec3 player, float seconds) {
        hero.move(player + glm::vec3(0, .9f, 0));
        cameras.offer(View::play, follow.update(hero, input.look, seconds), {.name = "follow"});
        if (input.down(host::Key::e))
            cameras.offer(View::above, raysynapse::camera::look(player + glm::vec3(0, 9, 3), player),
                          {.priority = 1, .enter = .6f, .leave = .4f, .name = "above"});
        cameras.step(seconds);
    }
};
```

Call `update` at the end of your own `update`. In `draw` take the view with `const auto shot = followCam.cameras.frame(width, height);` and set `.camera = shot.camera` and `.shot = shot.number` in `ViewInput`.

## What you should see

The camera trails softly behind the player and turns at once when you drag or move the right stick. Hold E to glide above the player, let go to glide back. You can change your mind halfway.

## Likely mistakes

- **Moving the camera before the player**: the player shakes against the world. Call `update` last.
- **Leaving out `.shot`**: a cut then has to be guessed, and exposure takes a moment to follow.
- **Setting the position after a respawn with `move`**: call `hero.teleport(place)` so that the camera jumps along.

See [the guide](../game-cameras.md) for walls, lenses and your own cameras.
