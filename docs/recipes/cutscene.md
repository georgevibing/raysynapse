# Play a cutscene and glide back to the player

Press Enter for a short film around the player, with two shots, a cut and a soft background. Press it again to skip. Needs a game with `views.hpp`.

```cpp
#include "host/game.hpp"

#include <raysynapse/render/camera-director.hpp>
#include <raysynapse/render/camera-shots.hpp>
#include <glm/gtc/matrix_transform.hpp>

struct Cutscene {
    // Metres from the player, who stands at 0 and looks along +z.
    static inline const raysynapse::camera::Key arrive[] = {
        {.at = 0, .eye = {3, 1.2f, 7}, .target = {0, 1, 0}, .focal = 35},
        {.at = 3, .eye = {1.2f, 1.4f, 4.8f}, .target = {0, 1, 0}, .focal = 35, .rest = true},
    };
    static inline const raysynapse::camera::Key face[] = {
        {.at = 0, .eye = {.6f, 1.3f, 1.85f}, .target = {0, 1.15f, 0}, .focal = 70, .stop = 4},
        {.at = 3, .eye = {.2f, 1.3f, 1.95f}, .target = {0, 1.15f, 0}, .focal = 70, .stop = 4},
    };
    static inline const raysynapse::camera::Shot shots[] = {{.keys = arrive}, {.keys = face, .handheld = .4f}};
    raysynapse::camera::Film film{shots};
    glm::mat4 place{1}; // Where the player stood when it began.
    void update(const host::Input& input, raysynapse::camera::Director& cameras, glm::vec3 player, float heading, float seconds) {
        if (input.pressed(host::Key::enter)) {
            film.playing() ? film.stop() : film.play();
            place = glm::rotate(glm::translate(glm::mat4(1), player), heading, {0, 1, 0});
        }
        film.update(seconds);
        if (film.playing())
            cameras.offer(1000u, raysynapse::camera::within(place, film.state()), {.priority = 10, .leave = .8f, .name = "cutscene"});
    }
};
```

Put `Cutscene scene;` beside `cameras` in `views.hpp`. Then change three lines in `main.cpp`, so that the player holds still during the film:

```diff
-        const bool flying = views->flies(input);
+        const bool filming = views->scene.film.playing(), flying = views->flies(input) || filming;
-        } else if ((resting += seconds) > 1) {
+        } else if (!filming && (resting += seconds) > 1) {
-        views->update(input, *world, position, seconds);
+        views->scene.update(input, views->cameras, position, heading, seconds);
+        views->update(input, *world, position, seconds);
```

## What you should see

The camera moves in on the robot, cuts to its face with a soft yard behind it, then glides back behind the player.

## Likely mistakes

- **A crate hides the player**: the film keeps no distance from walls. Play it where there is room, or leave `within` out and write keys for one place in your world.
- **No soft background**: `draw` needs `effects.finish.blur(shot.blur);`. New games have it.

See [the guide](../film-shots.md) for rails, focus and moments.
