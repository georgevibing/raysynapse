# Draw distant meshes with fewer triangles

Near objects keep every triangle and far ones draw a simpler version that looks the same on screen. Models on a [stage](stage.md) and in a [level](levels.md) do this by themselves. For a renderer of your own, generate the versions once while loading and let each camera pick.

## Use it

### Models on a stage

There is nothing to turn on. The importer adds up to six simpler versions to a model, each with at most half the triangles of the one before. The stage draws the simplest one that moves the surface by at most one pixel. Shadows pick their own version, one that moves the shadow by at most one of its texels. Import a model again if an older version of RaySynapse made its file.

```cpp
stage.detail(2);    // Allow two pixels. Fewer triangles for a slower device.
stage.detail(.5f);  // Half a pixel, for still pictures.
stage.detail(0);    // Always draw every triangle.
```

`stage.stats().simplified` counts the parts the last frame drew with fewer triangles.

For rigid parts with simpler meshes the stage stores the transformed sphere and stretch when it places or moves a copy. Cameras still choose their own levels on every view. The extra CPU storage is about 40 bytes per slot up to the highest reserved rigid slot that has levels, plus vector capacity. Reusing or mirroring a slot refreshes its bounds. Animated copies use the current pose. Use `stage.detail(0)` as a full-detail comparison, and inspect [draw classification time](profiler.md#find-expensive-draw-or-shadow-work).

### Animated models on a stage

They have simpler versions too, and there is nothing to turn on. The importer bends every joint in a few poses and measures there how far each version strays, so that it still fits when an arm bends. Where many detailed bodies are in view, [virtual geometry](virtual-geometry.md#animated-models) draws them and their shadows.

### Your own mesh

Without a stage, use the [LOD header](../raysynapse/render/lod.hpp). It is opt-in C++23 and needs only GLM. Start with [a mesh and material](meshes.md).

### Select a level for a camera

Save this as `main.cpp` and build it with the [mesh project](meshes.md#make-a-two-tone-kite). It prints the level and triangle count for a near and a far camera.

```cpp
#include <raysynapse/render/lod.hpp>
#include <cmath>
#include <iostream>

namespace r = raysynapse::render;

int main() {
    std::vector<glm::vec3> points;
    std::vector<std::uint32_t> faces;
    constexpr unsigned n = 64;
    for (unsigned y = 0; y <= n; ++y)
        for (unsigned x = 0; x <= n; ++x) {
            const float u = x / 16.f - 2, v = y / 16.f - 2;
            points.emplace_back(u, v, .2f * std::sin(2 * u) * std::cos(2 * v));
        }
    for (unsigned y = 0; y < n; ++y)
        for (unsigned x = 0; x < n; ++x) {
            const auto a = y * (n + 1) + x, c = a + n + 1;
            faces.insert(faces.end(), {a, a + 1, c + 1, a, c + 1, c});
        }
    const auto chain = r::generateLods(r::triangles(points, faces));

    r::MeshBuilder b;
    auto clay = b.material({.name="clay", .base={.5f,.2f,.1f,1}});
    auto shape = b.geometry(chain.geometry, chain.sections);
    auto node = b.mesh(shape, r::lodMaterials(chain, clay));
    auto scene = b.finish();

    r::LodSet lods(scene);
    lods.add(node.index(), chain);
    for (float distance : {4.f, 200.f}) {
        r::Renderer<> renderer(scene);
        r::LodView view;
        r::Perspective camera{{0,0,distance},{0,0,-1},1.f,16.f/9,.1f,500.f};
        const auto& frame = renderer.prepare({.camera=camera, .width=1280, .height=720}, {},
                                             r::LodPolicy(lods, view));
        std::cout << "Level " << view.level(0) << ", " << view.stats().triangles
                  << " triangles, " << frame.opaque.size() << " draw\n";
    }
}
```

In a game, create the chain once while loading. Keep each `Renderer` and `LodView` across frames and call `prepare` with a new `LodPolicy` every frame. The hardware pipeline accepts the same policy as the fourth argument of `draw`. The [two-camera example](../examples/lod/main.cpp) adds material sections, UV seams, several placements and different settings.

### Choose the levels

Pass `LodSettings` as the third argument of `generateLods`.

| Setting | Default | Effect |
|---|---|---|
| `levels` | 4 | Total including the original, 1 to 8 |
| `ratio` | 0.5 | Triangle target relative to the previous level, 0.05 to 0.95 |
| `minTriangles` | 64 | Lowest triangle target |
| `maxError` | 0.02 | Largest vertex deviation relative to the bounding radius, up to 1 |
| `maxFaceTurn` | 1 | Radians a face may rotate in a single collapse, below π |
| `lockBorders` | false | Keep every open boundary vertex. Use it for tiles that must meet |

**Several materials.** Pass section index counts as the second argument. Give `lodMaterials` one material per section. Every section survives in every level.

**Attachments.** Each entry in `chain.levels` has its triangle count, an `error` in local units and a `remap` from each original vertex to its replacement. Use the remap to move an attachment to a coarse vertex.

### Tune each view

`LodView` takes a `LodSelection`.

| Setting | Default | Effect |
|---|---|---|
| `pixelError` | 1 | Allowed projected deviation in pixels. Raise it to save triangles |
| `hysteresis` | 0.25 | Coarsening waits until the error falls below the budget by this fraction. Refinement is immediate |
| `minLevel`, `maxLevel` | | Clamp the choice. `maxLevel` 0 draws the originals. A forced `minLevel` can exceed the pixel budget |

Read `stats()` for selected triangles, switches and the worst projected error. Call `reset()` after a camera cut to discard the previous choice.

**One `LodView` per camera.** Views can share a `LodSet` across threads after the last `add`, provided nothing edits the scene meanwhile. Never update one `LodView` from two threads.

### Combine it with another policy

Pass your existing policy last. It runs first and its world matrices drive selection.

```cpp
renderer.prepare(input, {}, r::LodPolicy(lods, view, materialPolicy));
```

A named policy is held by reference and must outlive the call. A temporary is moved into the wrapper.

## Cost

- **On a stage.** The versions share the model's vertices. Their indices take about as much memory as the model's own. A stage without room for them in `Budget::indexBytes` loads the model without them.
- **Animated copies.** Every copy has its own indices, so every copy pays for its versions. Only the vertices of the version that is drawn are posed. Import an older file again to get this. The file of a detailed one grows by a fifth to a third, and by up to two thirds without textures, because it also holds pieces for [virtual geometry](virtual-geometry.md#animated-models). Its import takes about [two and a half times as long](engineering/virtual-characters.md#the-importer-the-reader-and-the-detail-levels).
- **A smaller download.** `--no-virtual-geometry` leaves out the pieces, which a web game with only [a few detailed characters](virtual-geometry.md#cost) does not need. `--no-detail-levels` leaves out the simpler versions too, for a model that is always near.
- **Memory.** Extra mesh levels cost storage. In exchange distant objects draw less geometry.
- **Draws.** Every placement adds one draw per level and section toward the 65,536 draw limit.
- **CPU.** Hidden levels still cost CPU work per frame. Create the chain while loading, not during play.

Triangle counts do not prove a faster frame. Measure your scene on hardware.

## Limits

- **A stage simplifies models from a file.** Wireframes, meshes made in code and models changed with `Stage::reshape` draw every triangle. So do bounce light and ray tracing.
- **Watch your animated models in motion.** Their simpler versions are measured in bent poses, but nobody has reviewed the switch in a player yet. If you see it, lower `stage.detail()`.
- **Faces keep their detail.** Vertices that a shape key moves stay in every version. Where two parts of an animated model meet, both keep their corners.
- **Meshes under 128 triangles** and blended surfaces have no simpler version from the importer.
- **The error covers original vertices only.** It does not bound every point inside a face, or changes in normals, UVs and texture detail. Inspect silhouettes and normal maps in motion.
- **Some meshes barely reduce.** Flat-shaded meshes have their own vertices on every face. So do scans whose faces were never joined. Join them in your modelling tool first. Pole fans and points where several seams meet also stay fixed.
- **A model has one version at a time.** A wall that reaches from the camera into the distance draws all of it finely. [Virtual geometry](virtual-geometry.md) picks the detail of each piece.
- **Levels pop.** They switch in a single frame without a fade. Keep silhouettes compatible across levels. On a stage the default of one pixel hides the change and two pixels can show it.
- **Cutout textures have no coverage test.** Compare foliage and fences before using a coarse level.
- **`generateLods` measures skinned meshes in the input pose.** Shared vertices follow CPU deformation. Keep draw bounds current and test skinned meshes through their full motion. The player's skinning path has not been qualified with LOD.
- **Projection decides.** An orthographic projection selects by scale and ignores distance. If the bounding sphere crosses the eye plane, the finest allowed level is used.
- **`raycast` ignores policies** and can hit any level. Keep a separate scene for exact picking or collision.

## When it fails

- **`stats().simplified` stays 0 on a stage.** The model has too few triangles, stands too close or came from an older file. Import it again. A full index budget also leaves the versions out.
- **A distant shape looks wrong on a stage.** Lower `stage.detail()`, for example to 0.5.
- **Small dark dashes on cloth in a close-up.** The shadow comes from a simpler version. Virtual geometry [avoids that](virtual-geometry.md#animated-models) for animated models on Windows. Elsewhere set `DrawStyle::levelError` to 0.5 for that model, or lower `stage.detail()`.
- **All levels draw on top of each other.** The scene stores every level as a draw. Pass `LodPolicy` to every `prepare` and `draw`.
- **The chain is shorter than you asked.** Level 0 is always your input. If simplification is unsafe, the chain ends early and `chain.stop` gives the reason.

| `LodStop` | What to try |
|---|---|
| `levels` | Nothing. Every requested level exists |
| `minimum` | Lower `minTriangles` if the mesh is worth reducing further |
| `errorLimit` | Raise `maxError` and check the silhouette |
| `noProgress` | Weld unneeded vertex splits or unlock borders |
| `fragile` | Remove sections that contain only zero-area triangles, or split a mesh near the index limit |

- **Input is rejected.** Invalid vertices, indices, sections or settings throw `std::invalid_argument`.
- **`LodSet::add` rejects a node.** Place it with `lodMaterials` and register it once. Rebuild the set after adding or removing nodes or draws.
- **Turn it off.** Set `maxLevel` to 0 to draw the originals.

[Compiled example](../examples/lod/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#level-of-detail)
