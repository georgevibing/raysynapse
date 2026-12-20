# Heightfield terrain

Use [`render::Terrain`](../engine/render/terrain.hpp) for ground that a game generates or loads as a grid of heights. It draws the grid in chunks whose detail follows the camera, answers height and ray queries on the surface it draws, and takes height and weight edits during play. The chunks are ordinary static draws, so sun cascades, shadow pages, 4× samples, render targets and Stage work with it unchanged.

Walk over it in [Hills](../examples/hills/README.md): the robot climbs generated hills along a painted path and leaves tracks.

## Build terrain from your heights

Link `engine::render`. This needs only GLM and the headers. The heights are yours; the terrain copies them.

```cpp
#include <engine/render/renderer.hpp>
#include <engine/render/terrain.hpp>

#include <cmath>
#include <iostream>
#include <vector>

int main() {
    namespace r = engine::render;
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

With a [Pipeline](../engine/device/README.md), create it after the `TerrainScene`, then every frame call `drawn.update(camera, height)` and `drawn.sync(pipeline)` before drawing. On a [Stage](stage.md) use `stage::TerrainModel(stage, ground, material)` instead, call `render::checkTerrainDevice(pipeline)` once after making the pipeline, and call `update` before `stage.sync`. Both need the camera you are about to draw with and the view's height in pixels.

**One cut for every view.** `update` chooses the chunks for one camera. A second view drawn in the same frame, such as a render target with another camera, a mirror or a minimap, draws the chunks chosen for that camera. Far from it, the second view can show up to `pixelError` pixels of error times the ratio of the distances. Update with the camera nearest the ground, or give the second view its own `Terrain` and scene.

**Threads.** The queries (`height`, `normal`, `raycast`) only read and may run on several threads at once. `update`, `edit` and `paint` write: never run them while a query or another call runs.

## Units and limits

| Input | Unit and default | Limits |
|---|---|---|
| `Heights::columns`, `rows` | Samples along +x and +z | Both 0 (empty) or both from 2 to 16,385; at most 67,108,864 samples |
| `Heights::spacing` | Metres between samples, 1 | Positive and finite, at most 10 km; the grid at most 20,000 km across |
| `Heights::origin` | World position of sample (0, 0) at height 0, metres | Finite, within 10,000 km |
| `Heights::metres` or `codes` | Metres, or 16-bit codes times `metresPerCode` | Finite, within 100 km of `origin.y` |
| `Heights::weights` | RGBA8, 4 bytes a sample in the same order, or empty | Exactly `4 * columns * rows` bytes |
| `TerrainSettings::chunk` | Quads along a chunk's edge at every level, 32 | 8, 16, 32, 64 or 128 |
| `TerrainSettings::pixelError` | Largest height error a drawn chunk may show, in pixels, 2 | 0.05 to 64 |
| `TerrainSettings::chunks` | Chunk slots: the most chunks drawn at once, 256 | 1 to 4,096, and at most 128 MiB of slot geometry (below) |
| `TerrainSettings::tiling` | Metres of ground per unit of `Vertex::uv`, 1 | |

Slot geometry, `slots × (chunkVertices × 64 B + chunkIndices × 4 B)`, is capped at 128 MiB (`Terrain::maxSlotBytes`) so it fits a WebGPU storage binding beside the rest of the scene. Past it the constructor throws naming both settings, for example `Terrain slots need 152 MiB of vertices and indices at TerrainSettings::chunks = 4096 and TerrainSettings::chunk = 64; the limit is 128 MiB. Lower either`. The slots are the smaller of `chunks` and the number of chunks the grid has. The CPU side is bounded by the grid: at most 4 B a sample of heights, under 2 B a sample of chunk tables at `chunk = 8`, and 10.7 B a sample of weights when given, so the largest grid takes about 1.1 GiB with weights. Keep wasm grids well under that.

Each invalid input throws `std::invalid_argument` naming the field, for example `Terrain Heights::metres[17] must be finite and within 100000 metres` or `Terrain Heights::weights has 16380 bytes; RGBA8 at one texel a sample needs 4 * columns * rows = 16384`. Nothing is built. An empty grid is valid: it draws nothing and every query misses.

The terrain is placed by `Heights::origin` alone. A rotated or scaled terrain is refused: `TerrainScene::update` and `TerrainScene::sync` throw if a chunk node's transform is not the identity, and `TerrainModel::update` throws if its Stage copy was moved. Every bound the terrain reports, every query and every drawn vertex is in world metres.

**The material.** It must be opaque and single-sided. The constructors check it. A Stage caller who later edits the model's material through `stage.materials(model)` is not checked again: keep `blend` and `doubleSided` off. A host shader's `materialVertex` displacement moves the drawn ground away from what `height`, `normal` and `raycast` answer: do not displace terrain, or move your characters by the same function.

## Level of detail and its error limit

The grid is split into a quadtree of chunks. A chunk at level 0 has one vertex per sample. Each level up doubles the step, so every chunk has the same `(chunk + 1)²` vertices. `update` starts from the root and splits the chunk whose projected error is largest until every drawn chunk is within `pixelError` or the slots run out. A chunk's error is the largest vertical distance between its mesh and the finest surface under it, in metres. Its projected error is that distance times the view height over `2 tan(fovY / 2)`, divided by the distance from the eye to the chunk's box, in pixels. For a parallel lens it is the view height over `orthoHeight`.

The whole terrain is always covered, also behind the camera, so the sun still has casters there. If the slots run out first, `TerrainCost::limited` is true and the worst projected error is in `TerrainCost::worstError`. Give more slots or a larger error.

Neighbouring chunks at different levels meet with a crack along their shared edge. Each chunk hangs a **skirt** below its edges, deep enough to reach the lowest level's surface there plus one of its cells. A skirt lies under the ground, inside the solid hill, so it fills the gap without changing the silhouette or the shadows. The skirt's triangles face both ways, so the material must be opaque and single-sided: a blended or double-sided material is refused by name. The skirts are a fifth of each chunk's triangles: 512 of 2,560 at the default chunk. Facing them one way only would save half of that, but draw order then decides more seam pixels: up to 12 in a frame instead of 1 in the kit-check flight.

Vertex normals come from the finest heights at every level, so two chunks of different levels give their shared vertices the same normal and the light does not step along their border. A coarse chunk's normals still interpolate across its large triangles.

A chunk changes level at once, without morphing. With the default 2 px limit a ridge's silhouette moves by at most about 2 px when the camera crosses a level border.

## Queries

- `height(x, z)` returns the drawn finest surface's height in metres at a world position, or nothing outside the grid. It interpolates on the same two triangles per cell as the mesh, split along the diagonal from (c, r) to (c + 1, r + 1), so a character stands exactly on what is drawn. Bilinear interpolation would differ by up to 3 cm on the test hills.
- `normal(x, z)` returns the drawn finest surface's unit normal, interpolated like the vertex normals.
- `raycast(ray)` walks the cells along the ray and returns the nearest hit on the finest surface within `Ray::distance`: distance in metres, position and normal.

The queries read the finest level, not the level drawn at that moment. Far away the drawn surface can be up to `pixelError` pixels off.

## Edits

```cpp
std::vector<float> crater(9 * 9, -2.f); // Metres, relative to origin.y.
const auto change = drawn.edit(60, 60, 9, 9, crater); // Column, row, columns, rows.
std::vector<std::uint8_t> path(4 * 3 * 3, 0);          // Needs Heights::weights at build.
for (std::size_t i = 0; i < 9; ++i) path[4 * i + 2] = 255;
drawn.paint(30, 41, 3, 3, path);
```

`edit` replaces heights over a rectangle of samples; `paint` replaces weights. Both check everything first and change nothing on failure, so the last good terrain keeps drawing. They recompute the chunk errors in the rectangle and mark every drawn chunk whose vertices change: vertices on the edited samples, normals one sample around, and skirts whose edge lies within a cell of an edited sample of each level. The next `sync` sends only those chunks. A 64 × 64 edit of the 1 km test terrain marks 3 chunks: 0.22 MiB. In the CPU test a 6 × 5 edit marks the 4 chunks that change.

## Layers

Up to four textured layers are blended per pixel by the caller's weight map: red weighs layer 0, green layer 1, blue layer 2 and alpha layer 3. Each layer is an ordinary material, base colour, normal and ORM maps with their factors, plus how many metres one repeat of its maps covers. The engine's terrain program samples the weight map as a texture, so a 1 m path keeps its width and contrast however coarse the chunk under it is.

```cpp
#include <engine/device/pipeline.hpp>
#include <engine/render/terrain-layers.hpp>

// CMake: engine_stage_terrain_layers(game), and quality.shaders lists gpu::terrainLayersShader.
render::TerrainLayers layers;
layers.textures = {grassColour, grassNormal, rockColour, rockNormal}; // Caller's images, any count.
layers.layers.push_back({{.name = "grass", .roughness = .9f, .albedo = 0, .normal = 1}, 2}); // 2 m a repeat.
layers.layers.push_back({{.name = "rock", .roughness = .7f, .albedo = 2, .normal = 3}, 4});
scene.materials.push_back({.name = "Ground", .shader = 0}); // Index of "terrain_layers" in Quality::shaders.
render::TerrainScene drawn(scene, terrain, groundMaterial); // A terrain built with Heights::weights.
gpu::Pipeline pipeline(scene, config, quality);
pipeline.setTerrainLayers(groundMaterial, layers, terrain); // Copies; free `layers` afterwards.

// After drawn.paint(column, row, columns, rows, rgba): send the same samples to the weight map.
pipeline.paintTerrainLayers(groundMaterial, terrain, column, row, columns, rows);
```

[Hills](../examples/hills/main.cpp) generates four layers in [ground.hpp](../examples/hills/ground.hpp); [kit-check](../examples/kit-check/layers.hpp) has a courtyard set of paving, gravel, moss and sand.

- **Maps.** Each kind (base colour, normal, ORM) goes into one texture array of four layers, so every layer has a map of that kind or none does, and those maps share size, mip count and format. A mismatch is refused naming both layers, what each is and what to change. Sources go through the same format check and transcoder as scene textures: RGBA8 and the device's native block formats as they are, UASTC transcoded on upload with `ENGINE_BASIS_TRANSCODER`. Without the transcoder a UASTC layer is refused before any texture is made, naming the option. The checks ran uncompressed layers only; no UASTC layer has been drawn yet. Normal and ORM maps must be linear. A kind no layer has draws white or flat.
- **Factors.** Base colour, roughness, metallic and normal scale apply as on a mesh, and the ORM map is occlusion, roughness and metallic in red, green and blue. Blending, double sides, cutoff, emission, clear coat, `reflection`, `unlit`, `shader`, `displacement` and `lobes` are refused naming the layer and the field. The terrain material's own maps and factors are not used, and nor is the vertex colour.
- **Weights.** The four channels are normalized per pixel; where all are zero layer 0 shows. Weights are read with bilinear filtering between samples, a texel a sample. A terrain without weights is refused. The weight map may be at most 8,192 samples a side.
- **Coordinates.** Texture coordinates are metres from the terrain's corner over the layer's `tiling`, the same as `Vertex::uv` with `TerrainSettings::tiling`: the stock surface with the same maps and tiling draws the same ground. Maps are projected straight down, so on a slope of angle θ they stretch by 1 / cos θ along the fall line: 1.15 at 30°, 1.41 at 45°, 2 at 60°. Hills' rock bands show it on its steepest faces. Triplanar mapping would take three times the samples and is not provided.
- **Repetition.** Each layer repeats every `tiling` metres. Hiding the repeat (stochastic tiling, macro variation) is not provided; blend layers of different tilings or paint variation into the weights.
- **Depth.** Layers change no depth or coverage. Shadow pages and cascades draw the terrain's depth as it is, and the sun map and the camera pass read the layers for colour and normals.
- **Lifetime.** `setTerrainLayers` copies every map and the weights, then waits for the upload on D3D12. Reserve it for setup or a loading screen. A repeat upload took 11.7 ms on D3D12, most of a 60 Hz frame. Use `paintTerrainLayers` to edit weights during play. Calling it again replaces that material's layers. A new `Pipeline` starts without them: call it again after recreating the pipeline. Until it is called the material draws white. At most four materials have layers in one pipeline.
- **Limits.** Not with ray tracing, `Quality::computeBend`, `Quality::materialMaps`, `Quality::alternateRaster` or `Quality::atmosphere`: a pipeline whose `Quality::shaders` lists `terrain_layers` with any of them is refused at construction. With [ambient occlusion](ambient-occlusion.md) layered ground gets no contact shade; stock-material terrain does; terrain still occludes other objects. `Effects::filterNormals` softens fine layer normals as on the stock surface, but the extra pass that averages sun highlights inside a pixel runs on the stock surface only, as for any [host shader](shaders.md).

On WebGPU the layered camera layout uses three groups, ten sampled textures and four fragment storage buffers. Shadow pages add one texture and one storage buffer. Occlusion adds a storage buffer and reflections add two textures. Occlusion and reflections are mutually exclusive. If the device limit check fails, use a stock material.

### The cheap fallback: weights as vertex colours

The following host shader is illustrative. The automated test visualises weights with an unlit material. It does not compile this snippet.

Without the layer program the terrain still writes the weights, divided by 255, into each vertex's colour. A [host surface shader](shaders.md) can blend four colours by them without any texture:

```slang
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float4 w = i.color / max(i.color.r + i.color.g + i.color.b + i.color.a, 1e-4);
    s.color = grassColour * w.r + rockColour * w.g + pathColour * w.b + earthColour * w.a;
    s.roughness = dot(w, float4(.92, .75, .97, .95));
}
```

It costs no texture and no upload, but a chunk at level L carries the weights filtered over 2^L samples: a 1 m path keeps only about half its contrast at 60 m in the kit-check flight and fades further away. Without a host shader the stock surface multiplies the base colour by the vertex colour; leave `weights` empty for a plain material.

### What a new pass must do to draw layers

The program is a [host surface shader](shaders.md) staged under the reserved name `terrain_layers`, so it runs wherever a host shader runs: the camera pass at 1 or 4 samples, the sun map and the shadow page and cascade casters. A pass that draws terrain with layers must:

1. Use the host shader's programs for draws whose material selects `terrain_layers`, split by `detail::splitShaders` as the existing passes are.
2. Before each run of one material, bind that material's layers: on WebGPU bind group 2 (`TerrainLayerSet::group(material)`) with a pipeline layout of its own group 0, the material layout and `TerrainLayerSet::layout`; on D3D12 point the `MAPS` root table (t10 to t14) at `TerrainLayerSet::first(material)` in the heap the pass uses.
3. On D3D12, if the pass uses its own descriptor heap, write the layer views into its reserved prefix with `TerrainLayerSet::views`, again after every `setTerrainLayers`.
4. Depth-only passes need nothing: the page program compiles without the layer resources.
5. After each run, give bind group 2 and the `MAPS` table back to the pass's own binding, or have each program bind its own before its draws. The lobed program (`Quality::lobes`) reads the scene-colour copy in the same slots, so a lobed or glass draw after a layered run would read the layers: on WebGPU an incompatible group 2 fails validation, and on D3D12 glass shows a layer texture. The camera pass at 1 and 4 samples, the transmissive pass and render targets restore it; kit-check's lobe steps on terrain fail without it on both backends.

## Cost

Measured on the 1 km test terrain: 1,025 × 1,025 samples at 1 m with detail from 512 m down to 4 m, default settings.

| | |
|---|---|
| Geometry on the GPU | Every slot is allocated at once: 256 slots × (1,221 vertices × 64 B + 7,680 indices × 4 B) = 19.1 MiB + 7.5 MiB = 26.6 MiB |
| Memory on the CPU | 4.1 MiB: heights at 4 B a sample, error tables and the tree. Weights add 8 B a sample and a third more for the coarser levels |
| Build | 17.5 ms in the release test, on the caller's thread. A `TerrainScene` or `TerrainModel` adds the slots' indices once |
| Draws and triangles | Eye 2 m above the ground: 142 draws, 363,520 triangles. 30 m: 151 draws, 386,560. 300 m: 76 draws, 194,560 |
| First view | Writes every shown chunk: 142 chunks, 10.6 MiB, 2.9 ms |
| Walking | A metre's walk rewrites 0 or 1 chunk of 78,144 B. A still camera rewrites nothing |
| Layer textures | Each layer's three maps go into three texture arrays that hold four layers, so one to four layers cost the same. 128 × 128 RGBA8 maps with mips: 1.0 MiB a material. The weight map is a texture of 4 B a sample, 1.0 MiB for Hills' 513 × 513. Plus 160 B of factors |
| Layer uploads | `setTerrainLayers` sends all of it: 2.0 MiB for Hills; on D3D12 it waits for the copy, 11 ms for four 128² layers in the kit-check (indicative). `paintTerrainLayers` sends 4 B a sample and does not wait: 36 B for a Hills track. A new terrain or a changed weight map without layers sends nothing |
| Layer program, GPU | Not measured. It samples the weight map once and each of up to four layers three times, 13 texture samples a pixel at most; a layer with no weight at a pixel is skipped |
| GPU, indicative | 0.07 to 0.27 ms added at 1672 × 941 with four cascades on an RTX 4090, from 300 m up to 2 m up. Measured with `kit-check --terrain-cost` on a shared machine |

`update` reuses lists reserved at construction. Only rewritten chunks are sent: 78,144 bytes each at the default chunk of 32 quads. Indices never change.

## Recovery

- An edit or paint that throws changes nothing. The terrain keeps drawing what it drew.
- `TerrainScene::sync` keeps the change pending if the device throws, and sends it again on the next call.
- A `Terrain` feeds one `TerrainScene` or `TerrainModel`: they share its slots. A second one is refused naming the terrain, before the scene changes. Build a second `Terrain` for a second scene.
- Keep the `Terrain`, and the `Scene` or `Stage`, alive and at the same address for as long as the `TerrainScene` or `TerrainModel` uses them. Spans in `Heights` are read only during the constructor.

## What it does not do

- **Overhangs and caves.** A heightfield has one height per position. Use meshes for arches and caves and place them on top.
- **Holes.** Not supported. Cover an entrance with a mesh or lower the ground under it.
- **Water, vegetation and grass.** Not provided. Draw them as your own meshes, [particles](fx-runtime.md) or instances.
- **Morphing between levels.** Not provided: a level changes at once, bounded by `pixelError`.
- **Streaming from disk.** One `Terrain` holds all its heights. For a world larger than memory, split it into regions and stream each region's heights yourself; give each region its own `Terrain` and `TerrainScene`, and place neighbouring regions so they share their border samples. Their skirts then also cover the seam between regions. [MeshStream](streaming.md) suits replaceable meshes on top of the ground; the terrain does not write into its pages.
- **Ray tracing, `Quality::computeBend` and `Quality::materialMaps`.** Refused. The chunks change through scene edits, which a Pipeline with any of them does not take. `TerrainScene::sync` and `render::checkTerrainDevice` throw `Terrain chunks change through scene edits, which need Tracing::raster, Quality::computeBend = false and Quality::materialMaps = false` before anything is sent.
- **Forward Device.** Refused. `gpu::Device` has no `edit` and would keep the chunks of its first upload. `TerrainScene::sync` does not compile for it: `render::TerrainDevice<gpu::Device>` is false.
- **Sun cascades under a low sun.** Cascades used to draw dark specks along triangle creases on curved ground under a low sun, and the terrain's coarse chunks showed about three times more than a fine mesh. Since 20 December 2026 the cascade receiver compares each sample with the receiver's own depth where the receiver's plane falls away from the light. Kit check's `--terrain` step now finds 1, 0 and 1 of 27,933 deep-lit pixels dark in its fixed, 4× and Stage modes, down from 63, 44 and 63, on D3D12 and WebGPU. A few specks remain on curved ground in general ([sun shadow limits](sun-shadows.md#limits)). Hills uses cascades on Medium and High.
- **Layers on steep faces and repetition.** Layer textures are projected straight down, so they stretch by 1 / cos of the slope: twice as long at 60°. There is no triplanar mapping. Nothing breaks up repetition; pick tilings and textures that hide it. [Hills](../examples/hills/README.md)'s rock shows both.
- **Layers with ray tracing, `computeBend`, `materialMaps`, `alternateRaster` or `atmosphere`.** A Pipeline that lists `terrain_layers` with any of them is refused at construction, naming them. More than four layered materials in one Pipeline is refused naming the fifth.
- **Ambient occlusion and probes.** Layered terrain occludes other objects. Its custom surface receives no screen-space occlusion. Stock-material ground can receive it. Light probes on layered ground remain unverified.

## How it was chosen

- **Geometry clipmaps** (Losasso and Hoppe, *Geometry clipmaps: terrain rendering using nested regular grids*, SIGGRAPH 2004) keep a fixed set of nested grids around the viewer and fetch heights in the vertex shader. Memory is fixed and updates are incremental, but the vertex shader must read a height texture, and draw bounds follow the camera rather than the ground.
- **CDLOD** (Strugar, *Continuous Distance-Dependent Level of Detail for Rendering Heightmaps*, Journal of Graphics, GPU, and Game Tools 14(4), 2009) selects quadtree nodes by distance and morphs vertices between levels in the vertex shader, which removes popping. It also displaces in the vertex shader from a height texture.
- **Chunked LOD with skirts** (Ulrich, *Rendering Massive Terrains using Chunked Level of Detail Control*, SIGGRAPH 2002 course) builds each chunk's mesh up front and hides the cracks between levels with skirts.
- **Shipped.** Godot's Terrain3D draws a clipmap mesh displaced by height textures in the vertex shader and blends layers from a control map. Unity's built-in terrain splits the heightmap into patches chosen by a pixel error and blends four layers per pass from RGBA splat maps.

RaySynapse uses a quadtree chosen by projected error, like Unity's patches and CDLOD's selection, with skirts from chunked LOD, and a fixed pool of chunk slots for clipmap-like fixed memory. Chunk vertices are written on the CPU when a slot takes a new chunk. That keeps the chunks ordinary static draws with true bounds: sun cascades and shadow pages cull casters per page without padding, the existing material path draws them on D3D12 and WebGPU without a new vertex stage, and the CPU queries match the drawn triangles exactly. The cost is CPU vertex writes on level changes, measured above, and popping bounded by the error limit instead of a morph. The weight map follows the four-channel splat map of Unity and the shipped engines.
