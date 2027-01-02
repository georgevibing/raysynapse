# Change a material at run time

List a model's material names, edit its PBR factors immediately, and optionally swap its albedo texture via `raysynapse::stage::Stage::retexture`.

```cpp
#include "host/world.hpp"
#include <string>
#include <vector>

// Discover material names on a loaded model (e.g. world->models.front()).
inline std::vector<std::string> listMaterialNames(host::World& world, const host::Model& model) {
    std::vector<std::string> names;
    for (const auto& mat : world.materials(model)) names.push_back(mat.name);
    return names;
}

// Edit PBR factors immediately, and swap the colour texture (visible on UV-mapped meshes).
inline void repaintModel(host::World& world, const host::Model& model, std::string_view materialName) {
    if (auto* mat = world.stage.material(model.model, materialName)) {
        mat->base = {0.9f, 0.25f, 0.2f, 1.f};
        mat->roughness = 0.25f;
        mat->metallic = 0.7f;
        mat->emissive = {0.1f, 0.02f, 0.f};
    }
    raysynapse::render::Texture checker{"checker", 4, 4, 1, raysynapse::render::Format::srgb8, {}};
    checker.bytes.resize(4u * 4u * 4u);
    for (unsigned y = 0; y < 4; ++y)
        for (unsigned x = 0; x < 4; ++x) {
            const std::uint8_t c = ((x + y) & 1) ? 235 : 40;
            const std::size_t p = (y * 4u + x) * 4u;
            checker.bytes[p] = c; checker.bytes[p + 1] = c; checker.bytes[p + 2] = c; checker.bytes[p + 3] = 255;
        }
    (void)world.stage.retexture(model.model, materialName, std::move(checker), raysynapse::stage::Map::colour);
}
```

## What you should see

Every copy of the model switches to glossy red-tinted metal on the next draw. On UV-mapped meshes, the checker texture also appears after `world.stage.sync(pipeline)`; the starter robot's materials have no UVs, so its solid base colour and gloss change without showing a checker pattern.

## Likely mistakes

- **Expecting a `retexture()` pattern on an untextured mesh without UVs**: scalar `base`, `roughness`, `metallic` and `emissive` edits always apply, while texture patterns require UV coordinates on the `.glb`.
- **Passing `Format::rgba8` for `Map::colour` (or forgetting `world.stage.sync(pipeline)`)**: `retexture` throws `std::invalid_argument` on colour-space mismatches and uploads replaced textures only on `sync()`.
