# Burn a campfire

Light a live wood fire that licks around its logs, smokes, throws sparks and lights the ground, with `Pipeline::setVolumes`.

```cpp
#include <raysynapse/device/pipeline.hpp>
#include <array>
#include <vector>

// A fire of three logs. Keep one for each place. Call burn() once a frame before Pipeline::draw. `lamps` holds the
// other lamps of the level and gets the one of the fire. `fuel` runs from 0, out, to 1. `wind` is in metres a second.
struct Campfire {
    glm::vec3 place{0};
    std::array<raysynapse::gpu::VolumeSolid, 3> logs{};
    std::array<raysynapse::gpu::VolumeSource, 1> gas{};
    std::array<unsigned, 1> lamp{};

    raysynapse::gpu::Volume burn(std::vector<raysynapse::render::lights::Light>& lamps, float fuel, glm::vec3 wind) {
        using namespace raysynapse::gpu;
        const auto log = [&](glm::vec3 a, glm::vec3 b) {
            return VolumeSolid{.shape = VolumeShape::cylinder, .a = place + a, .b = place + b, .radius = .06f, .burn = .6f * fuel};
        };
        logs = {log({-.25f, .08f, -.08f}, {.25f, .08f, -.05f}), log({-.25f, .08f, .08f}, {.25f, .08f, .05f}),
                log({-.12f, .19f, -.2f}, {.10f, .19f, .2f})};
        gas = {VolumeSource{.a = place + glm::vec3(-.15f, .1f, 0), .b = place + glm::vec3(.15f, .1f, 0), .radius = .05f, .strength = .6f * fuel}};
        lamp = {unsigned(lamps.size())};
        lamps.push_back({.position = place + glm::vec3(0, .45f, 0), .range = 8, .intensity = {4.f, 1.6f, .4f}, .radius = .08f});

        Volume fire{.lower = place + glm::vec3(-.5f, 0, -.5f), .upper = place + glm::vec3(.5f, 2, .5f)};
        fire.sources = gas;
        fire.solids = logs;
        fire.lamps = lamp;
        fire.lampScale = 5;
        fire.wind = wind;
        fire.sparks = {.count = 80};
        return fire;
    }
};

// Each frame. Lamps first, because a fire names its lamp by the place in that list.
inline void drawCampfire(raysynapse::gpu::Pipeline& pipeline, Campfire& fire, std::vector<raysynapse::render::lights::Light> lamps,
                         float fuel, glm::vec3 wind, double seconds) {
    const auto volume = fire.burn(lamps, fuel, wind);
    pipeline.setLights(lamps);
    pipeline.setVolumes(std::span(&volume, 1), seconds);
}
```

Add `raysynapse_stage_volumes(game)` to `CMakeLists.txt` and `q.volumes = 4;` to `prepared()` in `raster.hpp`. Put three logs of your own where the cylinders are.

## What you should see

Flames grow out of the gaps between the logs within a second and bend with the wind. The ground flickers with them. With `fuel` at 0 the flame dies and the last smoke drifts off.

## Likely mistakes

- **No fire and `volumeState().reason` is not empty**: the reason says what is missing. Most often `Quality::volumes` is zero.
- **`Volume::lamps names a lamp`**: `setLights` ran after `setVolumes`, or without the lamp of the fire.
- **Two fires that swap their flames**: give each `Volume` its own `id`.
