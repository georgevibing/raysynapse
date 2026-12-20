# Draw paths and outlines

## Make a brass-trimmed window

Draw two polygons on paper. Give the outer one some depth, cut the smaller one through it, and trace the edges in brass. Change the opening's five corners to redesign the window. All dimensions below are in scene units.

```cpp
#include <engine/render/mesh.hpp>
#include <engine/render/paths.hpp>
#include <utility>
namespace r = engine::render;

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

Link [engine::render](../engine/README.md#use-it-in-another-cmake-project). Use `windowScene()` as the input to [your renderer](../engine/render/README.md#first-frame). Look from (0, 0, 3) toward −Z with a 60° vertical field of view. Expect two opaque draws. Remove the second mesh for plain enamel. Change `edges` to `wireframe` to reveal how the opening was triangulated.

## Choose a path

The [path functions](../engine/render/paths.hpp) return indexed triangle meshes with normals, UVs, tangents and white vertex colours. Supply arrays, vectors or spans of `glm::vec3` positions for 3D paths. For 2D loops, `Contour` is a span of `const glm::vec2`. Inputs are borrowed only during construction. Register a [mesh](meshes.md) once to reuse it with different transforms and finishes.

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

Lines and points have thickness in the scene and get smaller in the distance. For camera-facing graphics, try [billboards](../engine/render/README.md#facing-the-camera) or [trails](trails.md). Supply your own samples for splines. For bevels, varying profiles, or custom UV layouts, use [your own triangles](meshes.md#choose-a-surface).

## Keep the geometry usable

- Supply at least two distinct samples for an open path or three for a closed one. Leave out the repeated closing point. Split near reversals. Space samples evenly near tight turns and reduce the section size if walls fold. A well-formed mesh can still intersect itself away from the join.
- Use either winding for each simple loop, with at least three corners, no collinear neighbours and no contact between loops. Holes must be disjoint and strictly inside the outer loop. Make islands inside holes separate shapes. Limit a shape to 32 holes and 4,096 corners total. Polygon validation and ear clipping take quadratic work for fixed hole count.
- Use finite coordinates within ±10¹². Keep radius, depth and stroke dimensions in [10⁻⁶, 10⁶], with `line` at least 2 × 10⁻⁶ wide. Follow the [primitive limits](primitives.md) for angular subdivisions of a lathe. Keep a mesh at or below 1,048,576 vertices. Edge extraction sorts at most 1,048,576 input indices or consecutive vertices, then emits ten vertices per stroke.
- On `std::invalid_argument`, simplify the failing loop or subdivision, remove duplicates and move large coordinates closer to the origin before applying a node transform. Empty point or segment batches and edge filters with no matches return empty geometry. Skip these when adding meshes.

## Check the result

Run `make core` and look for `engine-paths-tests`. The [CPU checks](../engine/render/paths-tests.cpp) prepare the window above. They compare the area of a 6 × 4 panel with two 1 × 2 holes against 20 square units. A concave footprint of area 4 extruded by 0.25 must enclose one cubic unit in either winding. The patch `(u, v, u*v)` needs exactly 24 samples on a 5 × 3 grid. Its unit normals must match normalized `(-v, -u, 1)` within 10⁻⁵. A closed knot must share positions, normals and tangents across its seam.

The frame follows [Hanson and Ma's parallel transport method](https://hdl.handle.net/2022/34260) to avoid a flip at zero curvature. Like [Three.js](https://github.com/mrdoob/three.js/blob/dev/src/extras/core/Curve.js), it corrects residual rotation on closed curves. Here the correction follows distance, including between uneven samples. Compare [VTK's sliding normals and length coordinates](https://github.com/Kitware/VTK/blob/master/Filters/Core/vtkTubeFilter.cxx). For polygons see [Eberly's ear clipping analysis](https://www.geometrictools.com/Documentation/TriangulationByEarClipping.pdf) and [Mapbox Earcut](https://github.com/mapbox/earcut). Each proposed bridge to a hole is checked for visibility before clipping.

## Cost

More path segments and tube sides increase vertex count.

## Limits

Remove zero-length spans before building the mesh.

[Compiled example](../examples/orbit/main.cpp) · [How this was measured](progress.md)
