# Heightfield terrain

Build ground from a grid of heights that your game generates or loads. It draws in chunks whose detail follows the camera, answers height and ray queries on the surface it draws, and takes height and weight edits during play.

## Use it

**Terrain is game content.** A new game's level has no heightfield. Supply your own samples to `TerrainModel` and call `update` before synchronising Stage. No tier or Effects switch creates geometry. For layers reserve `raysynapse::gpu::terrainLayersShader` in `q.shaders` in `raster.hpp`, stage `raysynapse_stage_terrain_layers(game)` and call `pipeline.setTerrainLayers(groundMaterial, layers, terrain);`. A single ground material needs none of these. Steep slopes stretch planar textures.

The chunks are ordinary static draws, so sun cascades, shadow pages, 4× samples, render targets and Stage work unchanged. [Hills](../examples/hills/README.md) walks a robot over generated hills along a painted path.

### Build terrain from your heights

Link `RaySynapse::render`. This needs only GLM and the headers. The heights are yours; the terrain copies them.

```cpp
#include <raysynapse/render/renderer.hpp>
#include <raysynapse/render/terrain.hpp>

#include <cmath>
#include <iostream>
#include <vector>

int main() {
    namespace r = raysynapse::render;
    // 129 x 129 heights one metre apart, row by row along +x, rows along +z.
    std::vector<float> metres(129 * 129);
    for (int z = 0; z < 129; ++z)
        for (int x = 0; x < 129; ++x)
            metres[z * 129 + x] = 6 * std::sin(x * .05f) * std::cos(z * .04f);
    r::Terrain ground({.columns = 129, .rows = 129, .spacing = 1, .origin = {-64, 0, -64}, .metres = metres});

    r::Scene scene;
    scene.materials.push_back({.name = "Ground", .base = {.35f, .4f, .25f, 1}, .roughness = .9f});
    r::TerrainScene drawn(scene, ground, 0); // One draw per chunk slot, all hidden until update.

    const r::Perspective camera{{0, 12, 40}, glm::normalize(glm::vec3(0, -.3f, -1)), .9f, 16.f / 9, .1f, 500};
    const auto cost = drawn.update(camera, 720); // Chunks for this view, written into the scene.
    std::cout << cost.shown << " chunks, " << cost.triangles << " triangles, " << cost.bytes << " bytes to send\n";
    std::cout << "ground under the origin: " << *ground.height(0, 0) << " m\n";
    if (const auto hit = ground.raycast({{0, 50, 0}, {0, -1, 0}, 100}))
        std::cout << "a ray down hits at " << hit->distance << " m\n";
}
```

- **With a [Pipeline](../raysynapse/device/README.md),** create it after the `TerrainScene`, then every frame call `drawn.update(camera, height)` and `drawn.sync(pipeline)` before drawing.
- **On a [Stage](stage.md),** use `stage::TerrainModel(stage, ground, material)` instead, call `render::checkTerrainDevice(pipeline)` once after making the pipeline, and call `update` before `stage.sync`.

Pass the camera you draw with and the view's height in pixels. Keep the `Terrain`, and the `Scene` or `Stage`, alive and at the same address while they are used.

**Threads.** The queries may run on several threads at once. Never run `update`, `edit` or `paint` while a query or another call runs.

### Settings

| Input | Unit and default | Limits |
|---|---|---|
| `Heights::columns`, `rows` | Samples along +x and +z | Both 0 (empty) or both from 2 to 16,385; at most 67,108,864 samples |
| `Heights::spacing` | Metres between samples, 1 | Positive and finite, at most 10 km; the grid at most 20,000 km across |
| `Heights::origin` | World position of sample (0, 0) at height 0, metres | Finite, within 10,000 km |
| `Heights::metres` or `codes` | Metres, or 16-bit codes times `metresPerCode` | Finite, within 100 km of `origin.y` |
| `Heights::weights` | RGBA8, 4 bytes a sample in the same order, or empty | Exactly `4 * columns * rows` bytes |
| `TerrainSettings::chunk` | Quads along a chunk's edge at every level, 32 | 8, 16, 32, 64 or 128 |
| `TerrainSettings::pixelError` | Largest height error a drawn chunk may show, in pixels, 2 | 0.05 to 64 |
| `TerrainSettings::chunks` | Chunk slots: the most chunks drawn at once, 256 | 1 to 4,096, and at most 128 MiB of slot geometry (see Cost) |
| `TerrainSettings::tiling` | Metres of ground per unit of `Vertex::uv`, 1 | |

Everything is in world metres. `update` splits chunks until each is within `pixelError` or the slots run out. It always covers the whole terrain, so the sun has casters behind the camera too.

### Query the ground

- **`height(x, z)`** returns the height in metres at a world position, or nothing outside the grid. It uses the same triangles as the mesh, so a character stands exactly on what is drawn.
- **`normal(x, z)`** returns the unit normal there.
- **`raycast(ray)`** returns the nearest hit within `Ray::distance`: distance in metres, position and normal.

### Edit during play

```cpp
std::vector<float> crater(9 * 9, -2.f); // Metres, relative to origin.y.
const auto change = drawn.edit(60, 60, 9, 9, crater); // Column, row, columns, rows.
std::vector<std::uint8_t> path(4 * 3 * 3, 0);          // Needs Heights::weights at build.
for (std::size_t i = 0; i < 9; ++i) path[4 * i + 2] = 255;
drawn.paint(30, 41, 3, 3, path);
```

`edit` replaces heights over a rectangle of samples; `paint` replaces weights. Both check everything first, so the last good terrain keeps drawing on failure. The next `sync` sends only the drawn chunks whose vertices change.

<a id="textured-layers"></a>

### Layers

Your weight map blends up to four textured layers: red weighs layer 0, green layer 1, blue layer 2 and alpha layer 3. Each layer is an ordinary material with base colour, normal and ORM maps and its own [`Material::wetting`](rain-and-snow.md#say-how-a-material-takes-water), plus the metres one repeat covers. The map is sampled per pixel, so a 1 m path stays sharp on coarse chunks.

```cpp
#include <raysynapse/device/pipeline.hpp>
#include <raysynapse/render/terrain-layers.hpp>

// CMake: raysynapse_stage_terrain_layers(game), and quality.shaders lists gpu::terrainLayersShader.
render::TerrainLayers layers;
layers.textures = {grassColour, grassNormal, rockColour, rockNormal}; // Caller's images, any count.
layers.layers.push_back({{.name = "grass", .roughness = .9f, .albedo = 0, .normal = 1, .wetting = render::Wetting::foliage}, 2}); // 2 m a repeat.
layers.layers.push_back({{.name = "rock", .roughness = .7f, .albedo = 2, .normal = 3}, 4});
scene.materials.push_back({.name = "Ground", .shader = 0}); // Index of "terrain_layers" in Quality::shaders.
render::TerrainScene drawn(scene, terrain, groundMaterial); // A terrain built with Heights::weights.
gpu::Pipeline pipeline(scene, config, quality);
pipeline.setTerrainLayers(groundMaterial, layers, terrain); // Copies; free `layers` afterwards.

// After drawn.paint(column, row, columns, rows, rgba): send the same samples to the weight map.
pipeline.paintTerrainLayers(groundMaterial, terrain, column, row, columns, rows);
```

[Hills](../examples/hills/main.cpp) generates four layers in [ground.hpp](../examples/hills/ground.hpp).

- **Maps.** Every layer has a map of each kind or none does. Maps of one kind share size, mip count and format. Normal and ORM maps must be linear. ORM holds occlusion, roughness and metallic. UASTC needs `RAYSYNAPSE_BASIS_TRANSCODER`.
- **Weights.** The channels are normalized per pixel; where all are zero layer 0 shows. The weight map may be at most 8,192 samples a side.
- **The ground's own material.** Its colour, maps, roughness, metalness and `wetting` have no effect under layers. Set them on each layer.
- **When to call it.** Call `setTerrainLayers` at setup or on a loading screen, and again after recreating the pipeline. Use `paintTerrainLayers` during play.

### The cheap fallback: weights as vertex colours

The terrain also writes the weights into each vertex's colour, so a [host surface shader](shaders.md) can blend four colours by them. This shader is illustrative and no test compiles it.

```slang
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float4 w = i.color / max(i.color.r + i.color.g + i.color.b + i.color.a, 1e-4);
    s.color = grassColour * w.r + rockColour * w.g + pathColour * w.b + earthColour * w.a;
    s.roughness = dot(w, float4(.92, .75, .97, .95));
}
```

It costs no texture or upload, but a thin path fades with distance. Without a host shader the stock surface multiplies the base colour by the vertex colour; leave `weights` empty for a plain material.

## Cost

- **Frame.** Drawing the 1 km test heightfield with four cascades adds well under a millisecond on a high-end desktop GPU.
- **Uploads.** `update` reuses lists reserved at construction and sends only rewritten chunks, 78,144 bytes each at the default chunk. Indices never change.
- **Triangles.** Skirts that hide cracks between levels are a fifth of each chunk's triangles.
- **GPU memory.** Slot geometry, `slots × (chunkVertices × 64 B + chunkIndices × 4 B)`, is capped at 128 MiB (`Terrain::maxSlotBytes`) to fit a WebGPU storage binding.
- **CPU memory.** About 1.1 GiB for the largest grid with weights. Keep wasm grids well under that.
- **Layers.** `setTerrainLayers` copies every map and the weights and waits for the upload on D3D12, which takes most of a 60 Hz frame. On WebGPU the layered pass needs three bind groups, at least ten sampled textures and at least four fragment storage buffers.

## Limits

- **One height per position.** No overhangs, caves or holes. Place meshes on top for arches and caves.
- **No water, vegetation or grass.** Draw your own meshes, [particles](fx-runtime.md) or instances.
- **Levels pop** by at most `pixelError`, without morphing.
- **One cut for every view.** A second view in the same frame, such as a mirror or a minimap, draws the chunks chosen for the first camera. Update with the camera nearest the ground, or give the second view its own `Terrain` and scene.
- **Queries read the finest level,** so far away they can be up to `pixelError` pixels off what is drawn.
- **Placed by `Heights::origin` alone.** A rotated or scaled terrain is refused.
- **Opaque, single-sided material.** Edits through `stage.materials(model)` are not checked again: keep `blend` and `doubleSided` off. Do not displace terrain in `materialVertex`: queries answer the undisplaced ground.
- **No streaming from disk.** One `Terrain` holds all its heights. For a larger world give each region its own `Terrain` and `TerrainScene` and let neighbours share their border samples.
- **Raster Pipeline and Stage only.** Not with ray tracing, `Quality::computeBend`, `Quality::materialMaps` or the forward Device, because the chunks change through scene edits.
- **Sun cascades under a low sun** leave a few dark specks on curved ground ([sun shadow limits](sun-shadows.md#limits)).
- **Layers stretch on steep slopes,** twice as long at 60°, because maps are projected straight down. There is no triplanar projection. Use a separate cliff mesh where necessary.
- **Layers repeat** every `tiling` metres. Paint variation into the weights.
- **Layers are refused with** ray tracing, `Quality::computeBend`, `Quality::materialMaps`, `Quality::alternateRaster` or `Quality::atmosphere`. At most 32 materials have layers in one pipeline.
- **Layers and other effects.** With [ambient occlusion](ambient-occlusion.md) layered ground gets no contact shade but still occludes other objects. Light probes on layered ground remain unverified.
- **A custom pass** that draws layered terrain must bind the layers itself. [How it works](engineering/how-it-works.md#terrain) lists the steps.

## When it fails

Input errors throw `std::invalid_argument` naming the field and change nothing.

- **Bad heights or weights.** `Terrain Heights::metres[17] must be finite and within 100000 metres`. An empty grid is valid and draws nothing.
- **Too many slots.** `Terrain slots need 152 MiB of vertices and indices at TerrainSettings::chunks = 4096 and TerrainSettings::chunk = 64; the limit is 128 MiB. Lower either`.
- **Distant ground is too coarse.** `TerrainCost::limited` is true: the slots ran out. Give more slots or a larger error.
- **The terrain was moved.** `update` and `sync` throw if a chunk node or the Stage copy is not at the identity.
- **The material is blended or double-sided.** It is refused by name.
- **An edit, paint or `sync` fails.** The terrain keeps drawing what it drew. A `sync` that the device rejects keeps the change and sends it on the next call.
- **A second scene uses the same terrain.** It is refused naming the terrain. Build a second `Terrain`.
- **The pipeline cannot take scene edits.** `Terrain chunks change through scene edits, which need Tracing::raster, Quality::computeBend = false and Quality::materialMaps = false`. With the forward Device, `sync` does not compile.
- **Layers are refused.** The message names the layer and the mismatch or the field the program does not draw, such as blending, emission or `lobes`. So are a terrain without weights, UASTC without the transcoder and a 33rd layered material.
- **The ground draws white.** Call `setTerrainLayers`, also after recreating the pipeline.
- **The WebGPU device limit check fails.** Use a stock material.
- **Turn layers off.** Give the ground a stock material.

[Compiled example](../examples/hills/main.cpp) · [How this was measured](engineering/measurements.md#terrain-164) · [How it works](engineering/how-it-works.md#terrain)
