# Build a mesh from a shape

Make planes, boxes, spheres, cylinders, cones, capsules, tori and polyhedra in code. Each shape comes with UVs, tangent frames and white vertex colours, ready for a material.

## Use it

Start with a teal cylinder and give its two ends a polished metal finish. The side and caps share one transform. Their material assignments can change independently.

```cpp
#include <raysynapse/render/mesh.hpp>
#include <raysynapse/render/primitives.hpp>
#include <array>

raysynapse::render::Scene drum() {
    using namespace raysynapse::render;
    MeshBuilder builder;
    auto shell = builder.material({.name="shell", .base={.04f,.28f,.35f,1}, .roughness=.3f});
    auto ends = builder.material({.name="ends", .roughness=.25f, .metallic=1});

    // 32 quads around the side, then 32 triangles on each cap.
    const std::uint32_t counts[] = {192, 96, 96};
    auto shape = builder.geometry(cylinder(.5f, .5f, .75f, 32), counts);
    std::array finishes{shell, ends, ends};
    builder.mesh(shape, finishes);
    return builder.finish();
}
```

Link [RaySynapse::render](../raysynapse/README.md#use-it-in-another-cmake-project). This function builds one node with three indexed draws. Pass the scene to [your renderer](../raysynapse/render/README.md#first-frame) and aim the camera slightly down to see the top.

- **One finish.** Replace the section counts and placement with `builder.mesh(cylinder(.5f, .5f, .75f, 32), shell);`.
- **Copies.** Register the geometry once and reuse the shape handle with different local transforms before calling `finish()`.

[Pocket Cosmos](../examples/model-viewer/orrery.hpp) turns a sphere and a torus into a planet, paints the surface with per-vertex colours and reuses a single box for the scale marks. Try changing the ring tilt or the number of segments, then [rebuild the viewer](../examples/model-viewer/README.md).

### Choose a shape

Each [factory](../raysynapse/render/primitives.hpp) returns an owning [Geometry](../raysynapse/render/geometry.hpp) with local 32-bit triangle indices. Dimensions are in scene units, subdivisions are integer counts and angles are in radians. Here `turn` means 2π.

| Call | How to use it |
| --- | --- |
| `plane(width=1, height=1, nx=1, ny=1)` | XY rectangle facing +Z. Rotate −π/2 about X for a floor. |
| `box(width=1, height=1, depth=1, nx=1, ny=1, nz=1)` | Separate faces in +X, +Y, +Z, −X, −Y, −Z order. Each face has six indices per cell. |
| `circle(radius=1, segments=32, start=0, sweep=turn)` | Filled XY disc or sector facing +Z. |
| `ring(inner=.5, outer=1, segments=32, rings=1, start=0, sweep=turn)` | Flat annulus with radial subdivisions. Set the inner radius to zero for a subdivided disc. |
| `sphere(radius=1, segments=32, rings=16, start=0, sweep=turn, polarStart=0, polarSweep=π)` | Y axis. Polar angle starts at +Y. Use `sphere(1, 32, 8, 0, glm::radians(360.f), 0, glm::radians(90.f))` for a dome. |
| `cylinder(top=1, bottom=1, height=1, segments=32, rows=1, openEnded=false, start=0, sweep=turn)` | Top and bottom are radii. Choose unequal values for a taper. Sides come first, then the top and bottom caps where present. |
| `cone(radius=1, height=1, segments=32, rows=1, openEnded=false, start=0, sweep=turn)` | Tip at +Y. Each tip wedge uses a single triangle. |
| `capsule(radius=.5, length=1, segments=32, capRings=8, rows=1)` | Y axis. Length excludes the two hemispheres. Zero length makes a sphere. |
| `torus(radius=1, tube=.25, segments=48, sides=16, sweep=turn, start=0)` | XY centreline with a circular tube. Segments run along the centreline. Sides run around the tube. |
| `tetrahedron(radius=1, detail=0)`, `octahedron`, `icosahedron`, `dodecahedron` | Flat faces at zero detail. Positive detail projects a triangular grid onto a sphere with smooth normals. |
| `polyhedron(positions, indices, radius=1, detail=0)` | Supply spans of `glm::vec3` directions and `std::uint32_t` triangle indices. Face the triangles outwards around the origin. Each input triangle yields `(detail + 1)²` triangles. |

Angles start at +X and sweep toward +Y on XY shapes or −Z around the Y axis. Partial sweeps leave the cuts open. Cylinder caps cover only their angular interval.

### Keep edges and seams clean

The UV origin is at the top left of each box face. The sphere wraps in U and runs from north to south in V. Each pole uses a separate tangent per wedge. The cylinder side wraps once and each cap has its own planar UVs. Polyhedra use planar UVs for each source triangle, so adjacent faces can repeat a pattern. Keep duplicate vertices along UV seams, sharp corners and cap boundaries.

## Cost

More subdivisions mean more vertex and index storage. Smooth cells share indices, so a 256 × 128 sphere holds 33,151 vertices and 195,072 indices in 2,901,952 bytes. Storing every triangle corner separately would take 12,484,608 bytes for vertex data alone. These are CPU sizes. GPU upload, shading and frame time are separate.

## Limits

- **Sizes.** Use positive dimensions between 10⁻⁶ and 10⁶. One cylinder radius may be zero. Use at least three angular segments, two sphere rings and one subdivision elsewhere.
- **Angles.** Keep sweeps within one turn, polar angles in [0, π] and angular steps at least 10⁻⁶ radians.
- **Thin shapes.** The tube radius must be smaller than the torus radius and at least `1e-6 × sides × radius`. A ring needs `outer − inner ≥ 1e-6 × rings × outer`. Very thin shapes can hit floating-point precision limits earlier.
- **Counts.** Each subdivision parameter allows up to 4,096 steps. A zero-length capsule uses `2 × capRings` sphere rings. A polyhedron uses `detail + 1` steps per edge. Each result can contain up to 1,048,576 vertices and 2,097,152 triangles.
- **Fixed placement.** Polyhedron vertices are normalized before subdivision. For arbitrary distances from the origin or your own UVs, use [triangles or raw vertex data](../raysynapse/render/mesh.hpp).

## When it fails

- **A factory throws `std::invalid_argument`.** A dimension, count or angle is invalid, nonfinite or collapses a face. Retry with fewer subdivisions or a larger gap between radii.
- **A crisp edge shades as a streak.** Welding by position alone does this. Keep the duplicate vertices along seams, corners and cap boundaries.
- **Check the factories.** Run the [topology and material tests](../raysynapse/render/primitives-tests.cpp) from the project root:

```sh
make core
ctest --test-dir out/core -C Release -R raysynapse-primitives-tests -V
```

[Compiled example](../examples/orbit/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#built-in-shapes)
