# Build a mesh from a shape

Start with a teal cylinder and give its two ends a polished metal finish. The side and caps share one transform. Their material assignments can change independently.

```cpp
#include <engine/render/mesh.hpp>
#include <engine/render/primitives.hpp>
#include <array>

engine::render::Scene drum() {
    using namespace engine::render;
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

Link [engine::render](../engine/README.md#use-it-in-another-cmake-project). This function builds one node with three indexed draws. Pass the scene to [your renderer](../engine/render/README.md#first-frame) and aim the camera slightly down to see the top. For a single finish, replace the section counts and placement with `builder.mesh(cylinder(.5f, .5f, .75f, 32), shell);`. For copies, register the geometry once and reuse the shape handle with different local transforms before calling `finish()`.

See how [Pocket Cosmos](../examples/model-viewer/orrery.hpp) turns a sphere and a torus into a planet, paints the surface with per-vertex colours and reuses a single box for the scale marks. Try changing the ring tilt or the number of segments, then [rebuild the viewer](../examples/model-viewer/README.md).

## Choose a shape

Each [factory](../engine/render/primitives.hpp) returns an owning [Geometry](../engine/render/geometry.hpp) with local 32-bit triangle indices, white vertex colours, UVs and tangent frames. The table shows parameter order and defaults. Use scene units for dimensions, integer counts for subdivisions and radians for angles. Here `turn` means 2π.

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

Angles start at +X and sweep toward +Y on XY shapes or −Z around the Y axis. Partial sweeps leave the cuts open. Cylinder caps cover only their angular interval. Polyhedron vertices are normalized before subdivision. For arbitrary distances from the origin or your own UVs, use [triangles or raw vertex data](../engine/render/mesh.hpp).

## Keep edges and seams clean

The UV origin is at the top left of each box face. The sphere wraps in U and runs from north to south in V. Each pole uses a separate tangent per wedge. The cylinder side wraps once and each cap has its own planar UVs. Polyhedra use planar UVs for each source triangle, so adjacent faces can repeat a pattern. Keep duplicate vertices along UV seams, sharp corners and cap boundaries. Welding by position alone can turn a crisp edge into a shading streak.

Invalid dimensions, counts, nonfinite angles or collapsed faces throw `std::invalid_argument`. Retry with fewer subdivisions or a larger gap between radii.

- Use positive dimensions between 10⁻⁶ and 10⁶. One cylinder radius may be zero. Use at least three angular segments, two sphere rings and one subdivision elsewhere.
- Keep sweeps within one turn, polar angles in [0, π] and angular steps at least 10⁻⁶ radians. The tube radius must be smaller than the torus radius and at least `1e-6 × sides × radius`. A ring needs `outer − inner ≥ 1e-6 × rings × outer`.
- Each subdivision parameter allows up to 4,096 steps. A zero-length capsule uses `2 × capRings` sphere rings. A polyhedron uses `detail + 1` steps per edge. Each result can contain up to 1,048,576 vertices and 2,097,152 triangles. Very thin shapes can hit floating-point precision limits earlier.

## Check the result

Run the [topology and material controls](../engine/render/primitives-tests.cpp) from the project root.

```sh
make core
ctest --test-dir out/core -C Release -R engine-primitives-tests -V
```

The test checks winding, matching edge positions on closed shapes, tangent frames, UV orientation and the three cylinder sections above. It also times CPU construction of a 256 × 128 sphere, including allocation and validation. The 33,151 vertices and 195,072 indices occupy 2,901,952 bytes. Storing all triangle corners separately would take 12,484,608 bytes for vertex data alone. GPU upload, shading and frame time require separate measurements.

### Design references

The angular controls follow familiar [Three.js sphere](https://threejs.org/docs/pages/SphereGeometry.html) and [cylinder](https://threejs.org/docs/pages/CylinderGeometry.html) concepts. Check axis, angle and UV conventions when porting. [Godot's primitive meshes](https://github.com/godotengine/godot/blob/master/scene/resources/3d/primitive_meshes.cpp) illustrate preallocation and cap separation. RaySynapse samples each angular column once and shares indices across smooth cells. See [PBRT on spherical parameterization](https://pbr-book.org/4ed/Shapes/Spheres) for the pole singularity, [triangle storage](https://pbr-book.org/4ed/Shapes/Triangle_Meshes) for the memory tradeoff and [Lengyel on tangent frames](https://www.terathon.com/lengyel/Lengyel-SelectedPapers.pdf#page=9) for the handedness used to recover the bitangent.

## Cost

Additional subdivisions increase vertex and index storage.

## Limits

Set dimensions in scene units and avoid degenerate shapes.

[Compiled example](../examples/orbit/main.cpp) · [How this was measured](progress.md)
