# Make a face look like skin

Let light spread under the surface of a loaded face, put a thin film of oil on top and let a lamp shine through its ears, with `MaterialLobes::scatter` and `Stage::bakeThickness`.

```cpp
#include "host/world.hpp"
#include "raster.hpp"
#include <string_view>

// Turn a material of a loaded model into skin, by its name. False when the model has no such material.
inline bool makeSkin(host::World& world, const host::Model& model, std::string_view name) {
    auto* skin = world.stage.material(model.model, name);
    if (!skin) return false;
    skin->metallic = 0.f;
    skin->roughness = 0.55f;                                // Keep the colour and the bumps of the model.
    skin->coat = 0.3f;                                      // Oil: a second, sharper highlight.
    skin->lobes.coatRoughness = 0.3f;
    skin->lobes.coatNormalMap = skin->normal;               // Pores break the oil too, or it looks like plastic.
    skin->lobes.scatter = 1.f;
    skin->lobes.scatterDistance = {0.0011f, 0.0004f, 0.0002f}; // Metres for red, green and blue.
    return world.stage.bakeThickness(model.model, name);    // Light through the ears. About a second.
}

// The first such material of a running game needs its programs: start the renderer again, once.
inline void showSkin(std::unique_ptr<engine::gpu::Pipeline>& pipeline, raster::Controls& controls, host::World& world,
                     const engine::gpu::Config& config, const engine::materials::Environment& sky) {
    if (raster::needsLobes(*pipeline, world.stage.scene())) controls.reload(pipeline, world, config, sky);
}
```

In the constructor of `MyGame` call `makeSkin(*world, world->models.front(), "Face");` with a name from [your model](change-material-runtime.md), then `showSkin(pipeline, controls, *world, config, sky);`. Add the [three lines of the guide](../skin.md#turn-it-on) to spread the light in the picture too.

## What you should see

The edge between light and shade on the face is soft and a little red. With the sun behind the head, the ears glow orange and the rest stays dark. On Low, the face draws as a plain surface.

## Likely mistakes

- **A model at another scale**: the distances are metres. A head as tall as a house shows no change, and a doll looks like wax.
- **A colour texture with painted shadows and red ears**: the light adds them again. Use a flat, evenly lit skin colour.
- **Texture coordinates that overlap**, such as one half mirrored onto the other: harmless for a face with even sides, wrong where an ear shares its place with something thick.
- **Calling `makeSkin` every frame**: the bake then runs every frame. Change the fields of the material instead.
