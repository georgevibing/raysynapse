# Give a mesh a material

Build a surface from your own triangles, [a primitive](primitives.md) or [a path](paths.md), then give each placement its own material, transform, parent and visibility. Materials range from paint and textures to glass, cloth and brushed metal.

## Use it

[MeshBuilder](../engine/render/mesh.hpp) registers the geometry once, and each placement reuses it. This C++23 API is part of `engine::render` and needs only GLM.

### Make a two-tone kite

Save this as `main.cpp`. The kite has two faces. Make one copper and the other blue. A second kite uses the same four vertices with one finish. Expect `4 vertices, 3 draws, picked copper` without opening a window.

```cpp
#include <engine/render/mesh.hpp>
#include <engine/render/renderer.hpp>
#include <array>
#include <iostream>

namespace r = engine::render;

int main() {
    r::MeshBuilder b;
    const glm::vec3 corners[] = {{0,1,0}, {-.6f,0,0}, {0,-1.2f,0}, {.6f,0,0}};
    const std::uint32_t faces[] = {0,1,2, 0,2,3};
    const std::uint32_t counts[] = {3,3};
    auto kite = b.geometry(r::triangles(corners, faces), counts);
    auto copper = b.material({.name="copper", .base={.96f,.53f,.36f,1},
                              .roughness=.3f, .metallic=1});
    auto blue = b.material({.name="blue", .base={.03f,.12f,.85f,1}});
    b.mesh(kite, std::array{copper, blue});
    b.mesh(kite, blue, glm::translate(glm::mat4(1), {1.5f,0,0}));

    auto scene = b.finish();
    r::Renderer<> renderer(scene);
    r::Perspective camera{{0,0,4},{0,0,-1},1.f,1.f,.1f,20.f};
    const auto& frame = renderer.prepare({.camera=camera, .width=512, .height=512});
    std::cout << scene.vertices.size() << " vertices, " << frame.opaque.size() << " draws";
    if (auto ray = camera.ray(.45f,.5f))
        if (auto hit = r::raycast(scene,*ray))
            std::cout << ", picked " << scene.materials[scene.draws[hit->draw].material].name;
    std::cout << '\n';
}
```

In a new application, copy [engine/](../engine/README.md) beside `main.cpp`. Save this as `CMakeLists.txt` in the same folder.

```cmake
cmake_minimum_required(VERSION 3.28)
project(MeshDemo LANGUAGES CXX)
add_subdirectory(engine)
add_executable(kite main.cpp)
target_link_libraries(kite PRIVATE engine::render)
```

With Ninja and a C++23 developer shell, run these commands. On Windows run `./build/kite.exe` in the final step. CMake downloads pinned GLM on first configure.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/kite
```

To draw the kite, pass the same finished scene to the [hardware device](../engine/device/README.md). The host supplies the window or canvas, camera and lighting. Keep the scene alive while the renderer and device use it. For a complete example on screen, explore [Pocket Cosmos](../examples/model-viewer/orrery.hpp).

### Choose a surface

- **Your own triangles.** `triangles(positions, indices, uv, colors)` copies spans. Wind faces counterclockwise as seen from outside. Without indices every three positions make a face. Give one UV and one linear RGBA colour per position, or omit either for zero UVs and white.
- **Sharp edges.** Duplicate vertices at sharp edges, UV seams and mirrored UV islands. Call `recomputeFrames(geometry)` after editing positions or UVs. Use real UVs for normal mapping.
- **Authored vertices.** `Geometry{vertices, indices}` with your own [Vertex](../engine/render/scene.hpp) data keeps authored normals and tangents. Use unit perpendicular vectors and tangent W of +1 or −1, matched to your baking tool for MikkTSpace maps.
- **Sections.** Reuse the handle from `b.geometry(std::move(geometry))` for many placements. Its optional second argument lists consecutive **index counts**, each a multiple of three, that cover the buffer once. Give one material per section, or one for a single draw.

### Paint and texture

Pass [Material](../engine/render/material.hpp) to `b.material`. For named presets or brushed finishes, see [material policies](../engine/materials/README.md).

| Field | Range | Meaning |
|---|---|---|
| base RGBA, vertex colour, metallic, roughness, coat, reflection, alpha cutoff | 0–1 | Base RGBA is linear. The default coat sentinel −1 disables coating |
| emissive RGB | 0–65504 | Emission |
| normal scale | 0–8 | Normal map scale |
| `blend`, `doubleSided`, `wireframe` | on or off | Sorted straight alpha, visible backs, edges only |
| `unlit` | on or off | Skip lighting and show the base colour plus emission under the current exposure and display settings |

Add textures before their materials. Keep raw map slots at −1 and bind the builder's texture handles in the second argument.

```cpp
auto swatch = b.texture({"ink", 1, 1, 1, r::Format::srgb8, {12, 72, 196, 255}});
auto ink = b.material({.name="ink", .roughness=.65f}, {.albedo=swatch});
b.mesh(kite, ink, glm::translate(glm::mat4(1), {-1.5f,0,0}));
```

| Map | Formats |
|---|---|
| Albedo | sRGB8 or sRGB BC7 |
| Normal, ORM (occlusion, roughness, metallic) | Linear RGBA8, RGBA16F or BC7 |
| Portable fallback for BC7 | RGBA8 |

Supply tightly packed mips in descending size, one or more levels. The alpha of the ORM map scales the material's emission, so a glow can follow a pattern. Write 255 there for an even glow. A material without an ORM map glows evenly. See [asset preparation](../engine/assets/README.md) for image import.

### Glass, cloth and brushed metal

**Glass, sheen and anisotropy follow the model** on Medium and High. Leave `switchQuality = false` and load a GLB with transmission, sheen or anisotropy. Low uses plain surfaces. Keep `engine_stage_lobes(game)` in CMake. In your loop set `q.lobes = true;`. For a plain draw set `fx.disableLobes = true;`. A [reflective floor](reflections.md) can share the glass build. Compare with `fx.reflections = 0;` to isolate the reflected highlight.

Supply the floor in `q.reflectionPlanes` to retain off-screen objects behind the glass. Check a lit lens in motion for bright flecks.

In code, set `Material::lobes` ([MaterialLobes](../engine/render/lobes.hpp)) and draw in a photometric raster Pipeline with `Quality::lobes = true`. Every field starts neutral, so a material that leaves it alone draws exactly as before.

```cpp
auto glass = b.material({.name = "bottle", .base = {0.9f, 1, 0.95f, 1}, .roughness = .05f,
                         .lobes = {.transmission = 1, .ior = 1.5f, .thickness = .02f,
                                   .attenuationColour = {.4f, .8f, .5f}, .attenuationDistance = .05f}});
auto velvet = b.material({.name = "cushion", .base = {.3f, .02f, .08f, 1}, .roughness = .9f,
                          .lobes = {.sheenColour = {1, .4f, .6f}, .sheenRoughness = .4f}});
auto steel = b.material({.name = "pot", .base = {.9f, .9f, .9f, 1}, .roughness = .35f, .metallic = 1,
                         .lobes = {.anisotropy = .8f, .anisotropyRotation = 0}});
```

| Field | Default | Meaning |
|---|---|---|
| `transmission` | 0 | Fraction of the dielectric base that lets light through, 0–1. The base colour tints it |
| `ior` | 1.5 | Index of refraction, 1–5. 1.5 is the stock 4% reflectance |
| `thickness` | 0 | Mesh units along the normal, 0–1000, scaled by the node. 0 is a thin wall that does not bend the view |
| `attenuationColour`, `attenuationDistance` | white, infinite | Light that travels the distance in metres inside turns to the linear colour (Beer–Lambert) |
| `sheenColour`, `sheenRoughness` | black, 0 | Linear colour and roughness, each 0–1, of a soft rim on cloth |
| `specular`, `specularColour` | 1, white | Strength and linear tint of the dielectric reflectance, each 0–1 |
| `anisotropy`, `anisotropyRotation` | 0, 0 | Strength 0–1 and radians from the mesh tangent. Highlights stretch along the direction |

Each lobe can also take a map: a scene texture index in `MaterialLobes`, `-1` for none, sampled with the material's UVs and multiplied into the factor as glTF defines it.

| Map | Channels | Texture |
|---|---|---|
| `transmissionMap` | red | linear |
| `sheenColourMap` | RGB | sRGB |
| `sheenRoughnessMap` | alpha | linear |
| `specularMap` | alpha | linear |
| `specularColourMap` | RGB | sRGB |
| `anisotropyMap` | red and green: direction in the tangent frame, 0.5 is zero. Blue: strength | linear |

glTF files carry lobes as `KHR_materials_transmission`, `_volume`, `_ior`, `_sheen`, `_specular` and `_anisotropy`, and the [importers](engineering/import-report.md) read them. The library brush (`materials::Surface::anisotropy`) is not a lobe and stays the stock brush. The [model viewer](../examples/model-viewer/README.md) draws them at Cinematic when a model uses them.

### Keep a wire visible

Estimate [local widths](../engine/render/README.md#supply-the-width-of-a-thin-mesh) before creating the pipeline.

```cpp
#include <engine/render/thin.hpp>

const auto marked = engine::render::deriveThinFeatures(scene);
engine::render::validateThinFeatures(scene);
```

| Input | What to supply |
|---|---|
| Rigid file | Set `ReadOptions::deriveThinFeatures` at load. Only recognised strips, rods and rectangular lamps get widths. |
| Rig | Pass `stage.skinning()` as the second argument. Use rigid single-joint pieces with unit tangent frames. |
| Assemble | `appendStatic` keeps imported widths. It fills any missing part with zeros. To infer widths after assembly, leave all input streams empty. |
| Inspect | Disable widths for motion or depth inspection. The foreground can cover a diagnostic colour and skips camera blur and local bloom. A switch to a host shader restores the complete original mesh. |
| Exact widths | Resize `scene.thin` to match `scene.vertices`. In `across` set XYZ to the outward unit direction from the centre line and W to the full local width. Use `secondary` for the other lamp axis. Leave unused axes zero. |
| Strip spanning ±1 cm along X | Give the edges `{-1,0,0,.02f}` and `{1,0,0,.02f}`. Enable the same axes on every triangle corner. See the [bars and lights](../examples/kit-check/temporal.hpp). |
| Cost and fallback | Allow 32 bytes per vertex and a foreground pass with [reconstruction](lighting-motion.md). A mixed mesh also needs a second index buffer. With one scene sample, `temporalState().solidFallback` tells you when a mixed or posed rod stays in the opaque pass. `radialCoverage` selects one foreground weight for fully marked rigid rods. Rebuild after geometry edits. Closed rods can still step. Leave `scene.thin` empty for ordinary rasterization. |

### Material map replacements

**Live map overrides are off** because the starter needs scene edits and the renderer refuses overrides on that path. There is no tier entry in `raster.hpp`. Enable `ENGINE_MATERIAL_MAPS` at build time and set `q.materialMaps = true;` in `prepared`. Use `pipeline.setMaterialMaps(maps);` with your own fixed scene. There is no Effects field. Keep `engine_stage_photometric(game)`, use [one profile](choose.md#one-profile-without-material-hooks) and omit render targets and lobes. Use ordinary imports for a game that edits its scene.

### Place, animate and pick

- **Groups.** `b.group(local, parent, name)` adds a transform without a draw. Its arguments, like those of `mesh`, default to identity, no parent and no name.
- **Move and hide.** Keep the node ID that `mesh` or `group` returns. After `finish()`, set `scene.nodes[id.index()].local` and call `scene.updateWorld()`. Set `visible = false` on a parent to hide its subtree. Geometry handles are for construction only. Rebuild the renderer and device for topology changes.
- **Pick.** `camera.ray(u,v)` takes screen coordinates from (0,0) at the top left to (1,1) at the bottom right. `raycast` returns the closest visible triangle, with its draw, distance, position, normal and UV, or an empty optional.

## Cost

- **Copies are cheap.** Registration validates every vertex and index once. Each later placement costs one node and one draw per section, with no extra vertex or index storage. Call `b.reserve(nodes, draws)` to preallocate a large batch.
- **Instance runs.** For adjacent copies of one geometry and material, try `scene.instanceRuns = true` before creating the renderer and device.
- **Picking** tests every draw's bounds on the CPU. Use a spatial index for frequent queries in a large scene.
- **Lobes keep a scene copy** of `8 × width × height × 4/3` bytes, about 10.7 bytes per pixel and 16 MiB at 1672 × 941, whether or not a surface is transmissive. Direct3D 12 shares one between views and WebGPU keeps one per view and display target. The copy runs only in frames that draw a transmissive surface. Sheen, specular and anisotropy cost no measurable time.
- **Lobe maps** add up to six textures per material. On WebGPU the lobed pass uses three bind groups, up to 16 sampled textures and up to 5 storage buffers.
- **First glass in a running game.** Saving the first lobed model into a running starter restarts its renderer once, as a shader save does.

## Limits

| Builder limit | Value |
|---|---|
| Nodes, draws, registered geometries | 65,536 each |
| Materials | 16,384 |
| Textures | 4,096, each up to 16,384 per axis and 512 MiB. Your device may have lower limits. BC7 needs base dimensions divisible by four and device support |
| Vertices, stored indices | 16 million, 96 million |
| Positions and UVs | finite, up to 10¹² in absolute value |

- **Transforms** must be invertible, orientation-preserving affine matrices with a finite inverse and entries up to 10¹², including the composed world matrix. Bake reflections into vertices, winding and tangent frames.
- **Picking** treats wireframes and alpha as solid and ignores shader displacement and custom visibility policies.
- **Lobes draw only in a photometric raster Pipeline.** Elsewhere, and on Low, the stock surface draws: brushed metal keeps its stretched highlight, glass is opaque with a full shadow, and sheen and specular are ignored. Ray tracing does not see the lobes.
- **Glass sees only the opaque scene** behind it, so smoke behind a window disappears. It bends the view by one screen offset of at most an eighth of the view (`lobes::maxScreenOffset`).
- **Glass casts a full shadow or none.** Its strength is `1 − transmission × (1 − metallic)`. Below 0.5 it casts none. Shadows ignore colour, attenuation and maps. For a window that shadows its frame but not its pane, give the frame and the glass two materials.

![Shadow pages (left) and sun cascades (right), 3× crops at the kit-check yard camera, about 10 m away. Top: the removed partial shadow of two casters of strength 0.5. Bottom: the binary rule, a caster of strength 0.55 (left) casts a full shadow and one of 0.45 (right) none](lobe-shadows.png)

- **Incompatible settings.** Lobes require photometric raster without the atmosphere, sample cutouts, directional refinement, joint filtering, differential motion, separate coverage, a second raster profile, compact or hard page filters, live material maps or compute bends. [Supplied indirect light](indirect-light.md) can stay on. See the [compatibility table](game-api.md#which-features-work-together).
- **Shader slots.** Lobes take one of the 16 host shader slots. A material with a host surface shader draws that shader without its lobes.
- **Lobed surfaces skip [ambient occlusion](ambient-occlusion.md).** Stock surfaces beside them still darken in a crease.
- **Lobe maps from files** draw on UV0 without a texture transform, except in the model viewer. The thickness map is not drawn.

## When it fails

| Message | What to do |
|---|---|
| `std::invalid_argument` from the builder | Nothing was committed. Correct the data and retry with handles from the same builder since the last finish. Recreate any input you moved |
| `recomputeFrames` throws | Remove zero-area faces, unreferenced vertices and normals that cancel |
| `Material 'bottle': the forward Device does not draw MaterialLobes::transmission. Use a Pipeline with Quality::lobes` | Draw lobed materials in a photometric Pipeline |
| `Material 'bottle': invalid MaterialLobes::ior` | Bring the named field into its range |
| `Material 'Velvet': MaterialLobes::sheenColourMap is not a scene texture` | Use a scene texture index or -1 |
| The scene compiler refuses a map, naming the material and the map | A transmission or direction map shares an image with a colour map. Give it its own image |
| `Quality::lobes` throws naming another setting | Turn one of the two off |
| A WebGPU device is refused, naming `Quality::lobes` and three limits | The device has fewer than 16 textures, 8 storage buffers or 4 bind groups |
| A crisp edge shades as a streak | Duplicate vertices at sharp edges, UV seams and mirrored UV islands |
| A hardware player has nothing to draw | An empty scene is valid for CPU assembly. Register visible geometry before creating a hardware player |

- **Check the builder.** Run `make core` and `ctest --test-dir out/core -R engine-mesh-tests -V`.
- **Turn lobes off.** Set `fx.disableLobes = true;` for a plain draw, or leave `Quality::lobes` off.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](engineering/measurements.md#meshes-154) · [How it works](engineering/how-it-works.md#meshes-and-materials)
