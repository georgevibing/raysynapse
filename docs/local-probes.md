# Light a room with local probes

Bake the light of one room into a box. Diffuse light then changes between eight baked positions across the room, and glossy reflections line up with its walls instead of looking the same from everywhere.

## Turn it on

**Local probes are off** because a baked reflection stays put when a door moves. There is no tier entry. In `raster.hpp` give `quality` your baked atlas in place of `sky` with `q.environment = &light.atlas;` and in `frame` set `fx.probes = light.probes;` using the room data below. The same fields apply in a custom loop. Keep `raysynapse_stage_photometric(game)`. Clear the probes with `fx.probes = {};` when you leave the room.

### Keep the sky outside the room

For a separate sky, use `q.environment = &sky;` and `q.probeEnvironment = &light.atlas;`. Give both bakes the same tile size, and set `fx.probes = light.probes;` on each room view. When [screen reflections](reflections.md) run, a miss shows the baked wall inside the box. Leave the volume or clear `fx.probes` and the distant sky returns. A lamp that moves after the bake stays at its baked position in the fallback.

### Bake a room

Supply one function that returns the linear RGB light arriving at a position from a direction, in the same radiance units as your lights. It can trace your own geometry or evaluate a simple model. The calls are in [probes.hpp](../raysynapse/materials/probes.hpp), and [Night Shift](../examples/game/probes.hpp) uses them.

```cpp
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/materials/probes.hpp>
#include <iostream>

namespace mat = raysynapse::materials;

// A grey room with a warm panel in the ceiling at y = 3.
glm::vec3 arriving(glm::vec3 from, glm::vec3 d) {
    const float t = d.y > 0 ? (3 - from.y) / d.y : 0;
    const glm::vec3 hit = from + d * t;
    const bool lamp = d.y > 0 && std::abs(hit.x) < 1 && std::abs(hit.z) < 1;
    return lamp ? glm::vec3(6, 4, 2) : glm::vec3(.2f);
}

struct RoomLight {
    mat::Environment atlas;
    mat::Probes probes;
};

RoomLight bakeRoom() {
    const mat::ProbeVolume room{.lower = {-4, 0, -3}, .upper = {4, 3, 3}, .center = {0, 1.5f, 0},
                                .fade = .3f, .inset = .5f};
    try {
        return {mat::captureEnvironment(room.center, arriving), mat::bakeProbes(room, arriving)};
    } catch (const std::exception& error) {
        std::cerr << error.what() << ". Using constant ambient light\n";
        return {};
    }
}

void start(raysynapse::render::Scene& scene, const raysynapse::gpu::Config& config) {
    const auto light = bakeRoom();
    raysynapse::gpu::Quality quality{.photometric = true};
    if (!light.atlas.rgba16f.empty())
        quality.environment = &light.atlas; // Borrowed during construction only.
    raysynapse::gpu::Pipeline pipe(scene, config, quality);

    raysynapse::gpu::Effects effects;
    effects.probes = light.probes; // Pass effects with every frame.
}
```

Use the same capture position for both calls, or the reflections shift. Move the camera along a smooth floor to check the result: the reflected panel should stay under the real one. Set `effects.probes = {}` to compare with the distant atlas.

### Place the box

| Field | Use | Default |
| --- | --- | --- |
| `lower`, `upper` | Inner faces of the walls, floor and ceiling in world-space metres. Each axis needs at least 0.1 m | 0 |
| `center` | Open space near the middle of the room, at least 1% of the size away from every face | 0 |
| `fade` | Distance outside the box over which the atlas becomes distant again. Use the wall thickness | 0.25 |
| `inset` | Distance from the faces to the eight irradiance positions. Keep them out of furniture and lamps. At most 49% of the shortest side | 0.25 |
| `strength` | 0 to 1. Set `Probes::center.w` to 0 to switch off a finished bake without losing it | 1 |

`Effects::environmentScale` scales the atlas and the volume together. Bake only lights that the pipeline does not already draw. A lamp that is both a local light and part of the bake is counted twice.

### Add moving light and screen reflections

**A moving lamp or block.** Use [scene-derived diffuse light](indirect-light.md#light-a-small-scene) alongside the bake. Keep the probes for static surroundings and glossy reflections, and leave the changing light out of the bake so it counts once. Older games can keep [supplied rectangles](indirect-light.md#keep-a-supplied-panel-list) instead of the scene grid.

<a id="how-it-works"></a>
**What is on screen.** Each corner stores the mean incoming light and one direction, and each reflection ray is followed to the walls of the box. Add [reflections](reflections.md) for moving objects. A mirrored plane can keep an object outside the view. Other surfaces use the screen trace. A miss keeps the box reflection inside the room and the sky outside.

## Cost

The optional room atlas adds one more copy of the sky atlas's storage. Both share a texture binding. Bake and upload the pair before switching to the new pipeline.

- **Startup.** `captureEnvironment` defaults to a 128 × 64 panorama, 32-pixel tiles and 64 samples per direction. `bakeProbes` calls your function 8 × `samples` times. Both run on the calling thread and give the same result each time on one build.
- **Larger atlases.** Bake them offline and store the result of [`encodeEnvironment`](../raysynapse/materials/environment.hpp).
- **Storage.** Volume storage grows with the number of grid cells.

## Limits

- **Experimental.** It is off by default and has no tier entry.
- **One box.** One axis-aligned box is active per frame. Rotated rooms, several rooms and L-shaped halls need another method.
- **Empty room.** Reflections assume an empty box. Furniture appears flattened onto the walls, and moving objects do not appear.
- **No small detail.** Eight positions cannot hold a shadow or a small pool of light. Light can leak through walls inside the box.
- **One direction.** Each position stores one colour and one light direction shared by red, green and blue. Two opposite coloured lamps blend.
- **Static.** Baked light cannot follow moving walls. Bake again after changing the lights, or use the environment.
- **DXR.** Traced rays keep their own simpler lighting at secondary hits.
- **Needs the atlas.** The volume has no effect without it.

## When it fails

Both bakers and `Probes::validate()` throw `std::invalid_argument` naming the part that failed. Exceptions from your own function pass through unchanged. Nothing is returned after a failure, so keep the previous light or start without an atlas as above.

| Message contains | Fix |
| --- | --- |
| `probeEnvironment` | Supply a validated sky of the same dimensions, or leave the optional local atlas unset |
| `radiance` | Return finite values from 0 to 65504. Check for division by zero in your function |
| `extent`, `bounds` | Order the corners and keep coordinates within 100 km |
| `center` | Move the capture position inside the box |
| `inset` | Reduce it below half of the shortest side |
| `packed direction` | Fill the fourth component with `packDirection`. Zero means no direction |

- **The room looks unchanged.** Check that the pipeline is photometric, that it was built with an atlas and that `center.w` is above zero.
- **Light leaks.** Compare with `fx.indirect = 0`. Light that remains can come from the probes, the environment or direct sources.
- **Turn it off.** Set `fx.probes = {}`, or `Probes::center.w` to 0 to keep the bake.

[Compiled example](../examples/district/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#baked-room-light)
