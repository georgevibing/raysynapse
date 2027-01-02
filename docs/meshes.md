# Give a mesh a material

Build a surface from your own triangles, [a primitive](primitives.md) or [a path](paths.md), then give each placement its own material, transform, parent and visibility. Materials hold paint, textures and the finer surfaces of [glass, cloth and car paint](surfaces.md).

## Use it

[MeshBuilder](../raysynapse/render/mesh.hpp) registers the geometry once, and each placement reuses it. This C++23 API is part of `RaySynapse::render` and needs only GLM.

### Make a two-tone kite

Save this as `main.cpp`. The kite has two faces. Make one copper and the other blue. A second kite uses the same four vertices with one finish. Expect `4 vertices, 3 draws, picked copper` without opening a window.

```cpp
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/renderer.hpp>
#include <array>
#include <iostream>

namespace r = raysynapse::render;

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

In a new application, copy [raysynapse/](../raysynapse/README.md) beside `main.cpp`. Save this as `CMakeLists.txt` in the same folder.

```cmake
cmake_minimum_required(VERSION 3.28)
project(MeshDemo LANGUAGES CXX)
add_subdirectory(raysynapse)
add_executable(kite main.cpp)
target_link_libraries(kite PRIVATE RaySynapse::render)
```

With Ninja and a C++23 developer shell, run these commands. On Windows run `./build/kite.exe` in the final step. CMake downloads pinned GLM on first configure.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/kite
```

To draw the kite, pass the same finished scene to the [hardware device](../raysynapse/device/README.md). The host supplies the window or canvas, camera and lighting. Keep the scene alive while the renderer and device use it. For a complete example on screen, explore [Pocket Cosmos](../examples/model-viewer/orrery.hpp).

### Choose a surface

- **Your own triangles.** `triangles(positions, indices, uv, colors)` copies spans. Wind faces counterclockwise as seen from outside. Without indices every three positions make a face. Give one UV and one linear RGBA colour per position, or omit either for zero UVs and white.
- **Sharp edges.** Duplicate vertices at sharp edges, UV seams and mirrored UV islands. Call `recomputeFrames(geometry)` after editing positions or UVs. Use real UVs for normal mapping.
- **Authored vertices.** `Geometry{vertices, indices}` with your own [Vertex](../raysynapse/render/scene.hpp) data keeps authored normals and tangents. Use unit perpendicular vectors and tangent W of +1 or −1, matched to your baking tool for MikkTSpace maps.
- **Sections.** Reuse the handle from `b.geometry(std::move(geometry))` for many placements. Its optional second argument lists consecutive **index counts**, each a multiple of three, that cover the buffer once. Give one material per section, or one for a single draw.

### Paint and texture

Pass [Material](../raysynapse/render/material.hpp) to `b.material`. For named presets or brushed finishes, see [material policies](../raysynapse/materials/README.md).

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

Supply tightly packed mips in descending size, one or more levels. The alpha of the ORM map scales the material's emission, so a glow can follow a pattern. Write 255 there for an even glow. A material without an ORM map glows evenly. See [asset preparation](../raysynapse/assets/README.md) for image import.

An anisotropic filter of 16 samples keeps maps sharp on surfaces that recede from the camera. Lower `q.anisotropy` if texture reads slow a weak device down. `pipeline.textureStats().anisotropy` is the value in use, because a device can allow fewer.

### Glass, cloth and brushed metal

Glass, velvet, brushed metal and car paint are fields of the same material. A model brings them along. See [glass, cloth and car paint](surfaces.md).

### Keep a wire visible

Estimate [local widths](../raysynapse/render/README.md#supply-the-width-of-a-thin-mesh) before creating the pipeline.

```cpp
#include <raysynapse/render/thin.hpp>

const auto marked = raysynapse::render::deriveThinFeatures(scene);
raysynapse::render::validateThinFeatures(scene);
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

**Live map overrides are off** because the starter needs scene edits and the renderer refuses overrides on that path. There is no tier entry in `raster.hpp`. Enable `RAYSYNAPSE_MATERIAL_MAPS` at build time and set `q.materialMaps = true;` in `prepared`. Use `pipeline.setMaterialMaps(maps);` with your own fixed scene. There is no Effects field. Keep `raysynapse_stage_photometric(game)`, use [one profile](choose.md#one-profile-without-material-hooks) and omit render targets and lobes. Use ordinary imports for a game that edits its scene.

A new set has to fit the [free GPU memory](memory.md#keep-memory-for-your-own-work) beside the old one. When it does not, `setMaterialMaps` throws with both sizes and the old maps stay.

### Repeat an imported assembly

Mount one static scene, then reuse the returned range for more placements. Here `row` holds existing parent node indices. A parent of `-1` makes independent roots.

```cpp
#include <raysynapse/render/append.hpp>

namespace r = raysynapse::render;
void addSeats(r::Scene& hall, r::Scene seat, std::span<const int> row) {
    if (row.empty())
        return;
    const auto first = r::appendStatic(hall, std::move(seat), row.front());
    const auto more = r::instanceStatic(hall, first, row.subspan(1));
    if (!more.empty())
        hall.nodes[more.back().firstNode].visible = false;
}
```

Each copy has its own nodes and draws. Geometry, widths, baked light, materials and textures stay shared. Edits to those affect every copy. Use separate geometry for independently changing surfaces. Finish assembly before binding a renderer, adding deformation or starting an editor. If a parent or range is invalid, fix it and retry the batch.

### Place, animate and pick

- **Groups.** `b.group(local, parent, name)` adds a transform without a draw. Its arguments, like those of `mesh`, default to identity, no parent and no name.
- **Move and hide.** Keep the node ID that `mesh` or `group` returns. After `finish()`, set `scene.nodes[id.index()].local` and call `scene.updateWorld()`. Set `visible = false` on a parent to hide its subtree. Geometry handles are for construction only. Rebuild the renderer and device for topology changes.
- **Pick.** `camera.ray(u,v)` takes screen coordinates from (0,0) at the top left to (1,1) at the bottom right. `raycast` returns the closest visible triangle, with its draw, distance, position, normal and UV, or an empty optional.

## Cost

- **Copies are cheap.** Registration validates every vertex and index once. Each later placement costs one node and one draw per section, with no extra vertex or index storage. Call `b.reserve(nodes, draws)` to preallocate a large batch.
- **Instance runs.** For adjacent copies of one geometry and material, try `scene.instanceRuns = true` before creating the renderer and device.
- **Picking** tests every draw's bounds on the CPU. Use a spatial index for frequent queries in a large scene.

## Limits

| Builder limit | Value |
|---|---|
| Nodes, draws, registered geometries | 65,536 each |
| Materials | 16,384 |
| Textures | 4,096, each up to 16,384 per axis. Your device may have lower limits. BC7 needs base dimensions divisible by four and device support |
| Vertices, stored indices | 16 million, 96 million |
| Positions and UVs | finite, up to 10¹² in absolute value |

- **Transforms** must be invertible, orientation-preserving affine matrices with a finite inverse and entries up to 10¹², including the composed world matrix. Bake reflections into vertices, winding and tangent frames.
- **Picking** treats wireframes and alpha as solid and ignores shader displacement and custom visibility policies.

## When it fails

| Message | What to do |
|---|---|
| `std::invalid_argument` from the builder | Nothing was committed. Correct the data and retry with handles from the same builder since the last finish. Recreate any input you moved |
| `recomputeFrames` throws | Remove zero-area faces, unreferenced vertices and normals that cancel |
| A crisp edge shades as a streak | Duplicate vertices at sharp edges, UV seams and mirrored UV islands |
| A hardware player has nothing to draw | A `Pipeline` may start with an empty scene and shows its clear colour or sky. Add the first mesh and list it in `Pipeline::edit`. Only `Tracing::required` needs geometry at the start |

- **Check the builder.** Run `make core` and `ctest --test-dir out/core -R raysynapse-mesh-tests -V`.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](engineering/measurements.md#meshes-154) · [How it works](engineering/how-it-works.md#meshes-and-materials)
