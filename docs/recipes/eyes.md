# Give a character real eyes

Put the iris of a loaded eye behind a clear cornea and let its pupils follow the light, with `MaterialLobes::iris` and `Stage::fitCornea`.

```cpp
#include "host/world.hpp"
#include "raster.hpp"
#include <cmath>
#include <string_view>

// Turn a material of a loaded model into an eye, by its name. `iris` is the radius of the iris in the
// texture and `centre` its middle, both in UV. False when the model has no such material.
inline bool makeEyes(host::World& world, const host::Model& model, std::string_view name, float iris,
                     glm::vec2 centre = glm::vec2(0.5f)) {
    auto* eye = world.stage.material(model.model, name);
    if (!eye) return false;
    eye->metallic = 0.f;
    eye->roughness = 0.1f;                               // A wet, sharp highlight.
    eye->lobes.ior = 1.336f;                             // How much the cornea bends light.
    eye->lobes.iris = iris;
    eye->lobes.irisCentre = centre;
    return world.stage.fitCornea(model.model, name);     // The bulge of this mesh.
}

// Wide in the dark and narrow in the light. `brightness` runs from 0 to 1. Call it every frame.
inline void movePupils(host::World& world, const host::Model& model, std::string_view name, float brightness, float seconds) {
    auto* eye = world.stage.material(model.model, name);
    if (!eye) return;
    auto& lobes = eye->lobes;
    const float wanted = glm::mix(0.6f, 0.25f, glm::clamp(brightness, 0.f, 1.f)); // Radii of the iris.
    lobes.pupil = glm::mix(wanted, lobes.pupil > 0.f ? lobes.pupil : lobes.pupilPainted, std::exp(-4.f * seconds));
}

// The first such material of a running game needs its programs: start the renderer again, once.
inline void showEyes(std::unique_ptr<engine::gpu::Pipeline>& pipeline, raster::Controls& controls, host::World& world,
                     const engine::gpu::Config& config, const engine::materials::Environment& sky) {
    if (raster::needsLobes(*pipeline, world.stage.scene())) controls.reload(pipeline, world, config, sky);
}
```

In the constructor of `MyGame` call `makeEyes(*world, world->models.front(), "Eyes", 0.16f);` with a name from [your model](change-material-runtime.md), then `showEyes(pipeline, controls, *world, config, sky);`. In `update` call `movePupils(*world, world->models.front(), "Eyes", brightness, seconds);`.

To find the radius, open the texture and measure the iris from its middle to its edge. An iris 330 pixels wide in a texture of 1024 has a radius of 165 / 1024 = 0.16.

## What you should see

Walk round the face. The iris stays inside the eye and turns away behind a clear bulge, where a painted one slides along the ball. With the sun at one side, the far side of the iris lights up. On Low, the eye draws as painted.

## Likely mistakes

- **A white rim inside the iris**: the radius is a little too large.
- **`the iris is not round in the texture`**: this eye wraps its texture round the ball like a map of the world. Unwrap it from the front.
- **A separate clear shell over the eye**, as many models have: hide it. It would cover the new cornea with a second one.
- **Pupils that jump at first**: set `lobes.pupilPainted` to the radius of the pupil in the texture, over that of the iris.
