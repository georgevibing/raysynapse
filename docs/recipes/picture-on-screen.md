# Draw a picture on screen

Upload an RGBA/sRGB image into the scene and draw it as a HUD sprite with `engine::gpu::Hud::sprite`.

```cpp
#include "host/world.hpp"
#include <engine/render/mesh.hpp>

// Register an icon texture on the stage once (returns its scene.textures index) and draw it in the HUD.
inline unsigned loadBadgeTexture(host::World& world) {
    engine::render::Texture icon{"badge", 2, 2, 1, engine::render::Format::srgb8, {
        255, 80, 60, 255,   255, 220, 80, 255,
        80, 200, 255, 255,  80, 255, 140, 255,
    }};
    engine::render::MeshBuilder b;
    const auto tex = b.texture(std::move(icon));
    const auto mat = b.material({.name = "Badge"}, {.albedo = tex});
    b.mesh(engine::render::triangles({{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}}), mat);
    const auto model = world.stage.load(b.finish(), "badge");
    return static_cast<unsigned>(world.stage.materials(model)[0].albedo);
}

inline void drawPictureHud(engine::gpu::Pipeline& pipeline, engine::gpu::Hud& hud, unsigned textureIndex) {
    hud.clear();
    hud.rect({18.f, 18.f, 100.f, 100.f}, {0.f, 0.f, 0.f, 0.55f}); // Backing frame.
    hud.sprite(textureIndex, {24.f, 24.f, 88.f, 88.f});           // Top-left pixel rect (x, y, w, h).
    pipeline.setHud(hud);
}
```

## What you should see

An 88×88 pixel coloured badge framed by a dark translucent border appears at `(24, 24)` in the top-left corner of the viewport.

## Likely mistakes

- **Passing an `rgba16f` or unresolved `uastc` texture index to `Hud::sprite`**: HUD sprites accept only 8-bit UNORM (`rgba8`, `srgb8`) or natively uploaded block-compressed textures (`bc7`, `astc4x4`, `etc2`).
- **Passing a colour channel outside `[0, 1]` or a negative box width/height**: `Hud::sprite` and `Hud::rect` throw `std::invalid_argument` immediately.
