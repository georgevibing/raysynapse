# Draw paths and outlines

Turn 2D outlines and 3D paths into solid geometry: filled and extruded shapes with holes, sweeps, tubes, lathed profiles, surfaces, lines, points and the traced edges of any mesh.

## Use it

### Make a brass-trimmed window

Draw two polygons on paper. Give the outer one some depth, cut the smaller one through it, and trace the edges in brass. Change the opening's five corners to redesign the window. All dimensions below are in scene units.

```cpp
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/paths.hpp>
#include <utility>
namespace r = raysynapse::render;

r::Scene windowScene() {
    const glm::vec2 outside[] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    const glm::vec2 opening[] = {{-.7f, -.7f}, {.7f, -.7f}, {.7f, .4f},
                                 {0, .8f}, {-.7f, .4f}};
    const r::Contour holes[] = {opening};
    auto frame = r::extrude(outside, .12f, holes);
    auto trim = r::edges(frame, .025f);

    r::MeshBuilder build;
    auto blue = build.material({.name = "Enamel", .base = {.04f, .15f, .5f, 1}, .roughness = .28f});
    auto gold = build.material({.name = "Brass", .base = {.85f, .55f, .2f, 1},
                                .roughness = .35f, .metallic = 1});
    build.mesh(std::move(frame), blue);
    build.mesh(std::move(trim), gold);
    return build.finish();
}
```

Link [RaySynapse::render](../raysynapse/README.md#use-it-in-another-cmake-project). Use `windowScene()` as the input to [your renderer](../raysynapse/render/README.md#first-frame). Look from (0, 0, 3) toward −Z with a 60° vertical field of view. Expect two opaque draws. Remove the second mesh for plain enamel. Change `edges` to `wireframe` to reveal how the opening was triangulated.

### Choose a path

The [path functions](../raysynapse/render/paths.hpp) return indexed triangle meshes with normals, UVs, tangents and white vertex colours. Supply arrays, vectors or spans of `glm::vec3` positions for 3D paths. For 2D loops, `Contour` is a span of `const glm::vec2`. Inputs are borrowed only during construction. Register a [mesh](meshes.md) once to reuse it with different transforms and finishes.

| Call | What it draws |
| --- | --- |
| `shape(contour, holes={})` | A filled polygon facing +Z with optional openings. UVs fit its XY bounds with the top at V = 0. |
| `extrude(contour, depth, holes={})` | A solid from Z = 0 to Z = depth. Each side gets its own UV rectangle. |
| `sweep(contour, path, holes={}, closed=false)` | A polygonal section along a polyline. Open paths have end caps. Centre the section around the origin. A straight +Z path preserves XY. |
| `tube(path, radius, sides=8, closed=false)` | A circular section with at least three sides, open ends and V proportional to distance. |
| `torusKnot(radius=1, tubeRadius=.25, segments=128, sides=12, p=2, q=3)` | A closed tube with positive coprime winding counts. Use at least three segments per winding. |
| `lathe(profile, segments=32, start=0, sweep=2π)` | Rotate (radius, height) pairs around Y from +X toward −Z. List them bottom to top. Only the ends may touch the axis. Omit a tip for an open end. Angles are radians. |
| `parametric(sample, uSegments, vSegments)` | A regular surface sampled at each grid corner. Return a position from `sample(float u, float v)` for inputs in [0, 1]. The front follows ∂u × ∂v. |
| `line(path, width, closed=false)` | One continuous six-sided tube. Width is its diameter. |
| `lineSegments(pairs, width)` | Independent four-sided strokes connecting points 0–1, 2–3 and so on. |
| `points(positions, diameter)` | Octahedral markers. Each point or independent segment costs eight triangles. |
| `wireframe(mesh, width)` | All unique triangle edges. Exact position matches across vertex and UV splits count once. |
| `edges(mesh, width, thresholdRadians=π/180)` | Boundaries, nonmanifold edges and shared edges where the angle between face normals reaches the threshold, in [0, π]. |

Supply your own samples for splines.

## Cost

More path segments and tube sides mean more vertices. A point or an independent segment costs eight triangles. Edge extraction emits ten vertices per stroke. Polygon validation and ear clipping take quadratic work for a fixed number of holes.

## Limits

- **Lines have thickness in the scene** and get smaller in the distance. For camera-facing graphics, try [billboards](../raysynapse/render/README.md#facing-the-camera) or [trails](trails.md).
- **No bevels, varying profiles or custom UV layouts.** Use [your own triangles](meshes.md#choose-a-surface).
- **Paths.** Supply at least two distinct samples for an open path or three for a closed one. Leave out the repeated closing point and remove zero-length spans.
- **Loops.** Use either winding for each simple loop, with at least three corners, no collinear neighbours and no contact between loops. Holes must be disjoint and strictly inside the outer loop. Make islands inside holes separate shapes. A shape has at most 32 holes and 4,096 corners in total.
- **Sizes.** Use finite coordinates within ±10¹². Keep radius, depth and stroke dimensions in [10⁻⁶, 10⁶], with `line` at least 2 × 10⁻⁶ wide. Follow the [primitive limits](primitives.md) for angular subdivisions of a lathe.
- **Counts.** Keep a mesh at or below 1,048,576 vertices. Edge extraction sorts at most 1,048,576 input indices or consecutive vertices.

## When it fails

- **A call throws `std::invalid_argument`.** Simplify the failing loop or subdivision, remove duplicates and move large coordinates closer to the origin before applying a node transform.
- **Walls fold at a tight turn.** Split near reversals, space samples evenly near tight turns and reduce the section size. A well-formed mesh can still intersect itself away from the join.
- **The geometry is empty.** Empty point or segment batches and edge filters with no matches return empty geometry. Skip these when adding meshes.
- **Check the functions.** Run `make core` and look for `raysynapse-paths-tests`. The [CPU checks](../raysynapse/render/paths-tests.cpp) prepare the window above.

[Compiled example](../examples/orbit/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#paths-and-outlines)
