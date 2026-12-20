# Draw distant meshes with fewer triangles

Generate simpler versions of your own mesh, then let each camera pick one by its error in pixels. The [LOD header](../engine/render/lod.hpp) is opt-in C++23 and needs only GLM. Start with [a mesh and material](meshes.md).

## Select a level for a camera

Save this as `main.cpp` and build it with the [mesh project](meshes.md#make-a-two-tone-kite). It prints the level and triangle count for a near and a far camera.

```cpp
#include <engine/render/lod.hpp>
#include <cmath>
#include <iostream>

namespace r = engine::render;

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

In a game, create the chain once while loading. Keep each `Renderer` and `LodView` across frames and call `prepare` with a new `LodPolicy` every frame. The [two-camera example](../examples/lod/main.cpp) adds material sections, UV seams, several placements and different settings.

**Always pass the policy.** The scene stores every level as a draw. Without `LodPolicy` all levels appear on top of each other. The hardware pipeline accepts the same policy as the fourth argument of `draw`.

## Choose the levels

Pass `LodSettings` as the third argument of `generateLods`.

| Setting | Default | Effect |
|---|---|---|
| `levels` | 4 | Total including the original, 1 to 8 |
| `ratio` | 0.5 | Triangle target relative to the previous level, 0.05 to 0.95 |
| `minTriangles` | 64 | Lowest triangle target |
| `maxError` | 0.02 | Largest vertex deviation relative to the bounding radius, up to 1 |
| `maxFaceTurn` | 1 | Radians a face may rotate in a single collapse, below π |
| `lockBorders` | false | Keep every open boundary vertex. Use it for tiles that must meet |

Pass section index counts as the second argument for a mesh with several materials. Give `lodMaterials` one material per section. Every section survives in every level.

Each entry in `chain.levels` has its triangle count, an `error` in local units and a `remap` from each original vertex to its replacement. Use the remap to move an attachment to a coarse vertex.

## Tune each view

`LodView` takes a `LodSelection`.

- `pixelError` is the allowed projected deviation, 1 pixel by default. Raise it to save triangles.
- `hysteresis` delays coarsening until the error falls below the budget by this fraction, 0.25 by default. Refinement is immediate.
- `minLevel` and `maxLevel` clamp the choice. Set `maxLevel` to 0 to draw the originals. A forced `minLevel` can exceed the pixel budget.

Read `stats()` for selected triangles, switches and the worst projected error. Call `reset()` after a camera cut to discard the previous choice.

Use one `LodView` per camera. Views can share a `LodSet` across threads after the last `add`, provided nothing edits the scene meanwhile. Never update one `LodView` from two threads.

Selection reads the view projection. An orthographic projection therefore selects by scale and ignores distance. If the bounding sphere crosses the eye plane, the finest allowed level is used.

## Combine it with another policy

Pass your existing policy last. It runs first and its world matrices drive selection.

```cpp
renderer.prepare(input, {}, r::LodPolicy(lods, view, materialPolicy));
```

A named policy is held by reference and must outlive the call. A temporary is moved into the wrapper.

## Fix a short or rejected chain

Level 0 is always your input. If simplification is unsafe, the chain ends early and `chain.stop` gives the reason.

| `LodStop` | What to try |
|---|---|
| `levels` | Nothing. Every requested level exists |
| `minimum` | Lower `minTriangles` if the mesh is worth reducing further |
| `errorLimit` | Raise `maxError` and check the silhouette |
| `noProgress` | Weld unneeded vertex splits or unlock borders |
| `fragile` | Remove sections that contain only zero-area triangles, or split a mesh near the index limit |

Invalid vertices, indices, sections or settings throw `std::invalid_argument`. If `LodSet::add` rejects a node, place it with `lodMaterials` and register it once. Rebuild the set after adding or removing nodes or draws.

## Know the limits

- The error covers original vertices. It does not bound every point inside a face, or changes in normals, UVs and texture detail. Inspect silhouettes and normal maps in motion.
- Flat-shaded meshes barely reduce because every face has its own vertices. Pole fans and points where several seams meet also stay fixed.
- Levels switch in a single frame without a fade. Shadows use the level chosen by the camera.
- Cutout textures have no coverage test. Compare foliage and fences before using a coarse level.
- Shared vertices follow CPU deformation, but errors are measured in the input pose. Keep draw bounds current and test skinned meshes through their full motion. The player’s skinning path has not been qualified with LOD.
- `raycast` ignores policies and can hit any level. Keep a separate scene for exact picking or collision.
- Every placement adds one draw per level and section toward the 65,536 draw limit. Hidden levels still cost CPU work per frame.
- Triangle counts do not prove a faster frame. Measure your scene on hardware.

## How it works

Generation collapses edges in order of [quadric error](https://www.cs.cmu.edu/~garland/Papers/quadrics.pdf) and reuses existing vertices, so attributes are never averaged. Extra planes hold borders, seams and material boundaries in place. A collapse is rejected if it changes topology, turns a face too far, folds UVs or empties a section. Triangles with two corners at the same position appear only in level 0.

After each level, the code measures the distance from every original position to nearby simplified faces. It retries twice with a tighter limit before giving up. The [tests](../engine/render/lod-tests.cpp) compare that error with an exhaustive search and cross the level boundaries in both directions.

## Cost

Extra mesh levels cost storage and reduce distant geometry work.

## Limits

Keep silhouettes compatible across levels to avoid popping.

[Compiled example](../examples/lod/main.cpp) · [How this was measured](progress.md)
