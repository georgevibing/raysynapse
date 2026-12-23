# Give a model car paint

Lay a smooth clear coat over a rougher metallic paint with `Material::coat` and `MaterialLobes::coatRoughness`, so the lacquer shows sharp highlights and the paint below keeps its soft glow.

```cpp
#include "host/world.hpp"
#include "raster.hpp"
#include <string_view>

// Coat a material of a loaded model by its name. False when the model has no such material.
inline bool paintCar(host::World& world, const host::Model& model, std::string_view name,
                     glm::vec3 colour = {0.5f, 0.02f, 0.03f}) {
    auto* paint = world.stage.material(model.model, name);
    if (!paint) return false;
    paint->base = glm::vec4(colour, 1.f);
    paint->metallic = 0.6f;
    paint->roughness = 0.45f;             // The paint below: a soft, wide glow.
    paint->coat = 1.f;                    // The lacquer on top, 0-1.
    paint->lobes.coatRoughness = 0.05f;   // Its own finish. -1 would follow the paint.
    return true;
}

// The first coat of a running game needs the lobe programs: start the renderer again, once.
inline void showCoats(std::unique_ptr<engine::gpu::Pipeline>& pipeline, raster::Controls& controls, host::World& world,
                      const engine::gpu::Config& config, const engine::materials::Environment& sky) {
    if (raster::needsLobes(*pipeline, world.stage.scene())) controls.reload(pipeline, world, config, sky);
}
```

In the constructor of `MyGame` call `paintCar(*world, world->models.front(), "Body");` with a name from [your model](change-material-runtime.md), then `showCoats(pipeline, controls, *world, config, sky);`.

## What you should see

A small, sharp highlight of the sun on the paint and a wide, coloured one below it. On Low, the coat follows the paint, so its highlight is wider and duller.

## Likely mistakes

- **Leaving `coatRoughness` at -1**: the coat then takes its finish from the paint, only a little glossier, and shares its bumps.
- **Calling `paintCar` without `showCoats`**: a game that started without glass, cloth or coats keeps drawing a coat that follows the paint until its renderer starts again.
- **Glossy paint**: near the roughness of the coat the two highlights look like one. Keep the paint at 0.3 to 0.6.
