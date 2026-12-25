# Play a cutscene and glide back to the player

Press Enter for a short film with two shots, a cut and a soft background. Press it again to skip. Needs a game with `views.hpp`.

```cpp
#include "host/game.hpp"

#include <engine/render/camera-director.hpp>
#include <engine/render/camera-shots.hpp>

struct Cutscene {
    static inline const engine::camera::Key arrive[] = {
        {.at = 0, .eye = {6, 1.2f, 8}, .target = {0, 1, 3}, .focal = 35},
        {.at = 3, .eye = {3, 1.4f, 7}, .target = {0, 1, 3}, .focal = 35, .rest = true},
    };
    static inline const engine::camera::Key face[] = {
        {.at = 0, .eye = {1.1f, 1.3f, 4.6f}, .target = {0, 1.15f, 3}, .focal = 70, .stop = 4},
        {.at = 3, .eye = {.7f, 1.3f, 4.6f}, .target = {0, 1.15f, 3}, .focal = 70, .stop = 4},
    };
    static inline const engine::camera::Shot shots[] = {{.keys = arrive}, {.keys = face, .handheld = .4f}};
    engine::camera::Film film{shots};

    // Once a frame, before cameras.step(seconds).
    void update(const host::Input& input, engine::camera::Director& cameras, float seconds) {
        if (input.pressed(host::Key::enter))
            film.playing() ? film.stop() : film.play();
        film.update(seconds);
        if (film.playing())
            cameras.offer(1000u, film.state(), {.priority = 10, .leave = .8f, .name = "cutscene"});
    }
};
```

Add `Cutscene scene;` to `Views` in `views.hpp` and call `scene.update(input, cameras, seconds);` before `cameras.step(seconds);`.

## What you should see

The camera moves in on the robot, cuts to its face with a soft yard behind it, then glides back behind the player.

## Likely mistakes

- **Keys far from the player**: the numbers are places in the world. Move them to your scene, or put them beside an object with `within(matrix, film.state())`.
- **No soft background**: `draw` needs `effects.finish.blur(shot.blur);`. New games have it.

See [the guide](../film-shots.md) for rails, focus and moments.
