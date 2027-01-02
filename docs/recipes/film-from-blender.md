# Play a film whose cameras move in Blender

Press Enter to play the moving cameras of the level that `game.json` names. Save the level again in Blender and press Enter to see the change. Needs a game with `views.hpp`.

```cpp
#include "host/game.hpp"
#include "host/world.hpp"

#include <raysynapse/render/camera-director.hpp>
#include <raysynapse/render/camera-shots.hpp>

struct LevelFilm {
    raysynapse::camera::Film film;

    // Once a frame, before cameras.step(seconds).
    void update(const host::Input& input, const host::World& world, raysynapse::camera::Director& cameras, float seconds) {
        if (input.pressed(host::Key::enter)) {
            if (film.playing()) {
                film.stop();
            } else if (world.level && !world.level->shots().empty()) {
                film = world.level->film(); // All shots, or film({"Arrive", "Face"}) by the names of the cameras.
                film.play();
            }
        }
        film.update(seconds);
        if (film.playing())
            cameras.offer(1001u, film.state(), {.priority = 10, .leave = .8f, .name = "film"});
    }
};
```

Put `LevelFilm level;` beside `cameras` in `views.hpp`. Then change three lines in `main.cpp`, so that the player holds still during the film:

```diff
-        const bool flying = views->flies(input);
+        const bool filming = views->level.film.playing(), flying = views->flies(input) || filming;
-        } else if ((resting += seconds) > 1) {
+        } else if (!filming && (resting += seconds) > 1) {
-        views->update(input, *world, position, seconds);
+        views->level.update(input, *world, views->cameras, seconds);
+        views->update(input, *world, position, seconds);
```

## What you should see

The report of `./dev` has a line for each shot, such as `shot "Arrive": 3.0 s, 34.4° high, f/2.8, sharp on "Face"`. Enter plays them one after another with cuts, then the camera glides back to the player.

## Likely mistakes

- **No line for a shot**: export with **Animation** on. A camera without a key needs the custom property `seconds`.
- **The wrong order or length**: bind the cameras to markers and run the lines of the guide again, or name the shots in `film`.
- **No soft background**: give the camera the custom properties `stop` and `focus`.

See [the guide](../film-shots.md#animate-the-camera-in-blender) for the export settings and the properties.
