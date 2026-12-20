# Light a room with local probes

**Local probes are off** because a baked reflection stays put when a door moves. There is no tier entry. In `raster.hpp` give `quality` your baked atlas in place of `sky` with `q.environment = &light.atlas;` and in `frame` set `fx.probes = light.probes;` using the room data below. The same fields apply in a custom loop. Keep `engine_stage_photometric(game)`. Clear the probes with `fx.probes = {};` when you leave the room.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

**Experimental** · [API](../engine/materials/probes.hpp) · [Shader](../engine/device/shaders/environment.slang) · [Tests](../engine/materials/probes-tests.cpp) · [Example](../examples/game/probes.hpp)

An [environment atlas](../engine/materials/README.md#bake-an-environment-light) looks the same from every position. Add one box to make it belong to a room. Diffuse light then varies between eight baked positions, and reflections line up with the walls of the box.

For a moving lamp or block, use [scene-derived diffuse light](indirect-light.md#light-a-small-scene) alongside this bake. Keep the probes for static surroundings and glossy reflections. Exclude the changing light from the bake so it contributes only once. To check for leaks, compare with `fx.indirect = 0`. Light that remains can come from the probes, environment or direct sources. Older games can keep [supplied rectangles](indirect-light.md#keep-a-supplied-panel-list) instead of the scene grid.

## Bake a room

Supply one function that returns the linear RGB light arriving at a position from a direction. Use the same radiance units as your lights. The function can trace your own geometry or evaluate a simple model.

```cpp
#include <engine/device/pipeline.hpp>
#include <engine/materials/probes.hpp>
#include <iostream>

namespace mat = engine::materials;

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

void start(engine::render::Scene& scene, const engine::gpu::Config& config) {
    const auto light = bakeRoom();
    engine::gpu::Quality quality{.photometric = true};
    if (!light.atlas.rgba16f.empty())
        quality.environment = &light.atlas; // Borrowed during construction only.
    engine::gpu::Pipeline pipe(scene, config, quality);

    engine::gpu::Effects effects;
    effects.probes = light.probes; // Pass effects with every frame.
}
```

Use the same capture position for both calls. The reflections shift if the atlas was captured somewhere else.

Move the camera along a smooth floor to check the result. The reflected panel should stay under the real one. Set `effects.probes = {}` to compare with the distant atlas.

## Place the box

| Field | Use |
| --- | --- |
| `lower`, `upper` | Inner faces of the walls, floor and ceiling in world-space metres. Each axis needs at least 0.1 m |
| `center` | Open space near the middle of the room, at least 1% of the size away from every face |
| `fade` | Distance outside the box over which the atlas becomes distant again. Use the wall thickness |
| `inset` | Distance from the faces to the eight irradiance positions. Keep them out of furniture and lamps. The limit is 49% of the shortest side |
| `strength` | 0 to 1. Set `Probes::center.w` to 0 to switch off a finished bake without losing it |

`Effects::environmentScale` scales the atlas and the volume together. Bake lights that the pipeline does not already draw. A lamp that is both a local light and part of the bake is counted twice.

## Keep startup short

`captureEnvironment` defaults to a 128 × 64 panorama, 32-pixel tiles and 64 samples per direction. `bakeProbes` calls your function 8 × `samples` times. Both run on the calling thread and give the same result each time on one build. For larger atlases, bake offline and store the result of [`encodeEnvironment`](../engine/materials/environment.hpp).

## Recover from an error

Both bakers and `Probes::validate()` throw `std::invalid_argument` with the part that failed. Exceptions from your own function pass through unchanged. Nothing is returned after a failure, so keep the previous light or start without an atlas as above.

| Message contains | Fix |
| --- | --- |
| `radiance` | Return finite values from 0 to 65504. Check for division by zero in your function |
| `extent`, `bounds` | Order the corners and keep coordinates within 100 km |
| `center` | Move the capture position inside the box |
| `inset` | Reduce it below half of the shortest side |
| `packed direction` | Fill the fourth component with `packDirection`. Zero means no direction |

If the room looks unchanged, check that the pipeline is photometric, that it was built with an atlas and that `center.w` is above zero. The volume has no effect without the atlas.

## Know the limits

- One axis-aligned box is active per frame. Rotated rooms, several rooms and L-shaped halls need another method.
- Reflections assume an empty box. Furniture appears flattened onto the walls, and moving objects do not appear.
- Eight positions cannot hold a shadow or a small pool of light. Light can leak through walls inside the box.
- Each position stores one colour and one light direction shared by red, green and blue. Two opposite coloured lamps blend.
- The bake is static. Bake again after changing the lights.
- Rays traced by DXR keep their own simpler lighting at secondary hits.

## How it works

Each corner stores the mean incoming radiance and its first directional moment. The cosine response to these two terms follows [Ramamoorthi and Hanrahan](https://graphics.stanford.edu/papers/envmap/). The shader adds the moment along the surface normal and interpolates between corners.

For reflections, the shader follows each ray to the box and looks up that point from the capture position, as described by [Lagarde and Zanuttini](https://seblagarde.wordpress.com/2012/09/29/image-based-lighting-approaches-and-parallax-corrected-cubemap/). Near a wall it selects a sharper level of the atlas, using the distance-based roughness from [Lagarde and de Rousiers](https://seblagarde.files.wordpress.com/2015/07/course_notes_moving_frostbite_to_pbr_v32.pdf). Brushed metal corrects each of its samples separately.

To show what is on screen in a glossy surface as well, add [screen-space reflections](reflections.md): where the trace finds the reflected object it replaces the box reflection, and elsewhere the box reflection stays.

## Check the bake without a GPU

```sh
cmake -S engine -B out/materials -G Ninja -DBUILD_TESTING=ON -DENGINE_BUILD_MATERIALS=ON
cmake --build out/materials
ctest --test-dir out/materials -R probe --output-on-failure
```

The test uses two unrelated boxes. It compares uniform, directional and position-dependent light with exact answers, and checks reflected points with a separate intersection. It covers the C++ counterparts of the shader functions. Use a player to check the shader itself.

## Cost

Volume storage grows with the number of grid cells.

## Limits

Baked light cannot follow moving walls. Bake again or use the environment.

[Compiled example](../examples/district/main.cpp) · [How this was measured](progress.md)
