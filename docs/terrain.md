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

With a [Pipeline](../engine/device/README.md), create it after the `TerrainScene`, then every frame call `drawn.update(camera, height)` and `drawn.sync(pipeline)` before drawing. On a [Stage](stage.md) use `stage::TerrainModel(stage, ground, material)` instead and call its `update` before `stage.sync`. Both need the camera you are about to draw with and the view's height in pixels.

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
| `TerrainSettings::chunks` | Chunk slots: the most chunks drawn at once, 256 | 1 to 4,096 |
| `TerrainSettings::tiling` | Metres of ground per unit of `Vertex::uv`, 1 | |

Each invalid input throws `std::invalid_argument` naming the field, for example `Terrain Heights::metres[17] must be finite and within 100000 metres` or `Terrain Heights::weights has 16380 bytes; RGBA8 at one texel a sample needs 4 * columns * rows = 16384`. Nothing is built. An empty grid is valid: it draws nothing and every query misses.

The terrain is placed by `Heights::origin` alone. A rotated or scaled terrain is refused: `TerrainScene::update` throws if a chunk node's transform is not the identity, and `TerrainModel::update` throws if its Stage copy was moved. Every bound the terrain reports, every query and every drawn vertex is in world metres.

## Level of detail and its error limit

The grid is split into a quadtree of chunks. A chunk at level 0 has one vertex per sample. Each level up doubles the step, so every chunk has the same `(chunk + 1)²` vertices. `update` starts from the root and splits the chunk whose projected error is largest until every drawn chunk is within `pixelError` or the slots run out. A chunk's error is the largest vertical distance between its mesh and the finest surface under it, in metres. Its projected error is that distance times the view height over `2 tan(fovY / 2)`, divided by the distance from the eye to the chunk's box, in pixels. For a parallel lens it is the view height over `orthoHeight`.

The whole terrain is always covered, also behind the camera, so the sun still has casters there. If the slots run out first, `TerrainCost::limited` is true and the worst projected error is in `TerrainCost::worstError`. Give more slots or a larger error.

Neighbouring chunks at different levels meet with a crack along their shared edge. Each chunk hangs a **skirt** below its edges, deep enough to reach the lowest level's surface there plus one of its cells. A skirt lies under the ground, inside the solid hill, so it fills the gap without changing the silhouette or the shadows. The skirt's triangles face both ways, so the material must be opaque and single-sided: a blended or double-sided material is refused by name.

A chunk changes level at once, without morphing. With the default 2 px limit a ridge's silhouette moves by at most about 2 px when the camera crosses a level border.

## Queries

- `height(x, z)` returns the drawn finest surface's height in metres at a world position, or nothing outside the grid. It interpolates on the same two triangles per cell as the mesh, split along the diagonal from (c, r) to (c + 1, r + 1), so a character stands exactly on what is drawn. Bilinear interpolation would differ by up to 3 cm on the test hills.
- `normal(x, z)` returns the drawn finest surface's unit normal, interpolated like the vertex normals.
- `raycast(ray)` walks the cells along the ray and returns the nearest hit on the finest surface within `Ray::length`: distance in metres, position and normal.

The queries read the finest level, not the level drawn at that moment. Far away the drawn surface can be up to `pixelError` pixels off.

## Edits

```cpp
std::vector<float> crater(9 * 9, -2.f); // Metres, relative to origin.y.
const auto change = drawn.edit(60, 60, 9, 9, crater); // Column, row, columns, rows.
std::vector<std::uint8_t> path(4 * 3 * 3, 0);          // Needs Heights::weights at build.
for (std::size_t i = 0; i < 9; ++i) path[4 * i + 2] = 255;
drawn.paint(30, 41, 3, 3, path);
```

`edit` replaces heights over a rectangle of samples; `paint` replaces weights. Both check everything first and change nothing on failure, so the last good terrain keeps drawing. They recompute the chunk errors in the rectangle and mark every drawn chunk whose vertices change, including normals and skirts one step away. The next `sync` sends only those chunks. A 64 × 64 edit of the 1 km test terrain marks 6 chunks: 0.45 MiB.

## Layers

Up to four layers are blended by the caller's weight map. The terrain does not blend them itself: it writes the weights, divided by 255, into each vertex's colour, and a [host surface shader](shaders.md) blends four layers by them. [ground.slang](../examples/hills/shaders/ground.slang) is a complete one in 20 lines:

```slang
void materialSurface(MaterialInput i, inout MaterialSurface s) {
    float4 w = i.color / max(i.color.r + i.color.g + i.color.b + i.color.a, 1e-4);
    s.color = grassColour * w.r + rockColour * w.g + pathColour * w.b + earthColour * w.a;
    s.roughness = dot(w, float4(.92, .75, .97, .95));
}
```

- **One texel per sample.** A coarser weight map is refused: scale it up first.
- **Filtered per level.** A chunk at level L carries the weights filtered with a 1-2-1 tent over each level below, so a narrow path fades out at a distance instead of flickering.
- **Colours, not textures.** A host surface shader cannot sample a texture, so the layers are colours and roughnesses the shader computes, or the material's own texture tinted by the blend. Textured layers need the material path to sample more maps: not provided.
- **Stock surface.** Without a host shader the stock surface multiplies the base colour by the vertex colour. With weights that tints the ground by the map. Leave `weights` empty for a plain material: every vertex colour is then white and the ground draws as before.
- **Steep faces.** Texture coordinates are the world x and z over `tiling`. A material texture stretches on slopes steeper than about 45°, by 1 / cos of the slope.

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
- **Ray tracing.** Not run with `Tracing` on. The chunk vertices change as the camera moves, so a ray-traced pass would need its structures rebuilt for every rewritten chunk.
- **Forward Device.** Not run. A `TerrainScene` is an ordinary scene, but this guide's checks use the Pipeline.

## How it was chosen

- **Geometry clipmaps** (Losasso and Hoppe, *Geometry clipmaps: terrain rendering using nested regular grids*, SIGGRAPH 2004) keep a fixed set of nested grids around the viewer and fetch heights in the vertex shader. Memory is fixed and updates are incremental, but the vertex shader must read a height texture, and draw bounds follow the camera rather than the ground.
- **CDLOD** (Strugar, *Continuous Distance-Dependent Level of Detail for Rendering Heightmaps*, Journal of Graphics, GPU, and Game Tools 14(4), 2009) selects quadtree nodes by distance and morphs vertices between levels in the vertex shader, which removes popping. It also displaces in the vertex shader from a height texture.
- **Chunked LOD with skirts** (Ulrich, *Rendering Massive Terrains using Chunked Level of Detail Control*, SIGGRAPH 2002 course) builds each chunk's mesh up front and hides the cracks between levels with skirts.
- **Shipped.** Godot's Terrain3D draws a clipmap mesh displaced by height textures in the vertex shader and blends layers from a control map. Unity's built-in terrain splits the heightmap into patches chosen by a pixel error and blends four layers per pass from RGBA splat maps.

RaySynapse uses a quadtree chosen by projected error, like Unity's patches and CDLOD's selection, with skirts from chunked LOD, and a fixed pool of chunk slots for clipmap-like fixed memory. Chunk vertices are written on the CPU when a slot takes a new chunk. That keeps the chunks ordinary static draws with true bounds: sun cascades and shadow pages cull casters per page without padding, the existing material path draws them on D3D12 and WebGPU without a new vertex stage, and the CPU queries match the drawn triangles exactly. The cost is CPU vertex writes on level changes, measured above, and popping bounded by the error limit instead of a morph. The weight map follows the four-channel splat map of Unity and the shipped engines.
