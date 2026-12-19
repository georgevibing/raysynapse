# Change a material at run time

Modify PBR factors on a loaded model or swap its albedo texture at run time via `engine::stage::Stage::retexture`.

```cpp
#include "host/world.hpp"

// Edit factors immediately, and replace the colour texture with a procedural 4x4 sRGB checker.
inline void repaintModel(host::World& world, const host::Model& model, std::string_view materialName) {
    if (auto* mat = world.stage.material(model.model, materialName)) {
        mat->base = {0.9f, 0.25f, 0.2f, 1.f};
        mat->roughness = 0.25f;
        mat->metallic = 0.7f;
        mat->emissive = {0.1f, 0.02f, 0.f};
    }
    engine::render::Texture checker{"checker", 4, 4, 1, engine::render::Format::srgb8, {}};
    checker.bytes.resize(4u * 4u * 4u);
    for (unsigned y = 0; y < 4; ++y)
        for (unsigned x = 0; x < 4; ++x) {
            const std::uint8_t c = ((x + y) & 1) ? 235 : 40;
            const std::size_t p = (y * 4u + x) * 4u;
            checker.bytes[p] = c; checker.bytes[p + 1] = c; checker.bytes[p + 2] = c; checker.bytes[p + 3] = 255;
        }
    (void)world.stage.retexture(model.model, materialName, std::move(checker), engine::stage::Map::colour);
}
```

## What you should see

Every copy of the model switches to glossy red-tinted metal overlaid with a crisp black-and-white checker pattern on the next `world.stage.sync(pipeline)` + `pipeline.draw(...)`.

## Likely mistakes

- **Passing `Format::rgba8` for `Map::colour` (or `Format::srgb8` for `Map::normal`/`Map::surface`)**: `Stage::retexture` throws `std::invalid_argument` on colour-space mismatches.
- **Forgetting `world.stage.sync(pipeline)` after `retexture()`**: scalar factor changes apply immediately on draw, while replaced textures upload only on `sync()`.
