# Draw a picture on screen

Upload an RGBA/sRGB image into the scene, sync it to the pipeline, and queue it as a HUD sprite on `host::Overlay` so the starter HUD and `./dev` problem channel remain visible.

```cpp
#include "host/hud.hpp"
#include <raysynapse/render/mesh.hpp>

// Call once in MyGame's constructor (or reload) to register and upload an icon texture.
inline unsigned loadBadgeTexture(host::World& world, raysynapse::gpu::Pipeline& pipeline) {
    raysynapse::render::Texture icon{"badge", 2, 2, 1, raysynapse::render::Format::srgb8, {
        255, 80, 60, 255,   255, 220, 80, 255,
        80, 200, 255, 255,  80, 255, 140, 255,
    }};
    raysynapse::render::MeshBuilder b;
    const auto tex = b.texture(std::move(icon));
    const auto mat = b.material({.name = "Badge"}, {.albedo = tex});
    b.mesh(raysynapse::render::triangles({{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}}), mat);
    const auto model = world.stage.load(b.finish(), "badge");
    (void)world.stage.sync(pipeline); // Upload the new texture before Hud::sprite references it.
    return static_cast<unsigned>(world.stage.materials(model)[0].albedo);
}

// Call inside MyGame::draw() right before pipeline->setHud(hud.draw(...)).
// Box is screen pixels {x, y, w, h}. Placing at top-right avoids left-aligned HUD text.
inline void addPictureBadge(host::Overlay& hud, unsigned textureIndex, unsigned width) {
    const float x = float(width) - 118.f;
    hud.rect({x - 6.f, 18.f, 100.f, 100.f}, {0.f, 0.f, 0.f, 0.55f});
    hud.sprite(textureIndex, {x, 24.f, 88.f, 88.f});
}
```

## What you should see

An 88×88 pixel coloured badge framed by a dark translucent border appears in the top-right corner while the starter's greeting, help lines and `./dev` reload `problem` channel remain visible.

## Likely mistakes

- **Referencing a newly loaded texture in `Hud::sprite` before `world->stage.sync(*pipeline)` runs**: the pipeline rejects unsynced texture indices with `HUD sprite references texture N, which this pipeline has not received yet; call Stage::sync before setHud`. Call `world.stage.sync(pipeline)` after `stage.load(...)` and keep `stage.sync(*pipeline)` before `pipeline->setHud(...)`.
- **Calling `pipeline->setHud(myOwnHud)` instead of `hud.rect`/`hud.sprite`**: replacing `Pipeline`'s HUD wipes `host::Overlay` and hides `./dev` reload errors.
