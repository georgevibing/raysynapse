# Echo in a cave, dull behind a wall

Give one part of a level an echo and muffle sounds that stand behind something.

```cpp
#include <raysynapse/sound/sound.hpp>
#include <raysynapse/stage/stage.hpp>

// Call once after the level is loaded. isWall says which copies on the stage stop sound.
template <class IsWall>
void setupRooms(raysynapse::sound::Mixer& sounds, raysynapse::stage::Stage& stage, IsWall isWall) {
    using namespace raysynapse;
    sounds.rooms({{.at = {0, 3, -20}, .half = {8, 4, 8}, .room = {.seconds = 3, .volume = .4f, .treble = 3500, .size = 16}}});
    sounds.walls([&stage, isWall](const glm::vec3& from, const glm::vec3& to) {
        const float metres = glm::distance(from, to);
        if (metres < .2f)
            return sound::Barrier{};
        const render::Ray ray{.origin = from, .direction = (to - from) / metres, .distance = metres};
        return sound::Barrier{.direct = stage.pick(ray, isWall) ? 1.f : 0.f};
    });
}
```

In the starter, call it with `sounds`, `world->stage` and a test such as `[&](stage::Object o) { return o == wall; }`. The mixer has to be gone before the stage.

## What you should see

Nothing on screen. Inside the box each sound has a long tail that fades in from 2 metres before. A sound behind a wall is quieter and dull, and opens up as you walk around the wall.

## Likely mistakes

- **Everything is dull**: the ray meets the source or the player. Name only walls in `isWall`.
- **There is no echo**: only sounds with a place echo. Pass `.at` to `play` and call `listen` every frame.
