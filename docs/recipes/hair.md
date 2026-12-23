# Make hair look like hair

Give the hair of a loaded character two highlights and let the sun shine through its edges, with `MaterialLobes::hair`.

```cpp
#include "host/world.hpp"
#include "raster.hpp"
#include <algorithm>
#include <string_view>

// Turn a material of a loaded model into hair, by its name. False when the model has no such material.
inline bool makeHair(host::World& world, const host::Model& model, std::string_view name) {
    auto* hair = world.stage.material(model.model, name);
    if (!hair) return false;
    hair->metallic = 0.f;
    hair->roughness = 0.35f;                              // Wide highlights along the strands.
    hair->doubleSided = true;                             // A card shows from both sides.
    hair->lobes = {.ior = 1.55f, .hair = 0.004f, .hairAcross = 0.3f};
    return true;
}

// The first such material of a running game needs its programs: start the renderer again, once.
inline void showHair(std::unique_ptr<engine::gpu::Pipeline>& pipeline, raster::Controls& controls, host::World& world,
                     const engine::gpu::Config& config, const engine::materials::Environment& sky) {
    if (raster::needsLobes(*pipeline, world.stage.scene())) controls.reload(pipeline, world, config, sky);
}
```

In the constructor of `MyGame` call `makeHair(*world, world->models.front(), "Hair");` with a name from [your model](change-material-runtime.md), then `showHair(pipeline, controls, *world, config, sky);`.

## What you should see

Walk round the head in the sun. A white band and a wider band in the colour of the hair lie across the strands and slide as you move. With the sun behind the head its edge lights up and the middle stays dark. On Low, the hair keeps one plain highlight.

## Likely mistakes

- **A highlight that runs along the strands**: this texture has its strands along `u`. Add `.hairRotation = 1.5708f`.
- **A model at another scale**: `hair` counts metres. A doll glows all through, and a giant looks solid.
- **Hair with painted highlights**: the light adds them again. Use a flat colour from root to tip.
- **No occlusion map**: every strand then lies on the outside, and the hair looks flat.
