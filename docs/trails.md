# Turn any path into a ribbon

Use [fx::Trail](../engine/render/trail.hpp) to draw a moving point's recent path. Your application supplies positions, time, size, colour, a camera and a material. The result uses the same indexed [geometry](../engine/render/fx.hpp) as decals. Try **Trail** in [Particle Lab](../examples/particle-lab/README.md).

## Draw a path

Build this C++23 file with the [emitter CMake example](fx-runtime.md#emit-from-a-point-and-a-line). Replace the input array with measurements from your simulation. Three points give six vertices and twelve indices.

```cpp
#include <engine/render/trail.hpp>
#include <array>
#include <iostream>

namespace fx = engine::render::fx;

int main() {
    fx::Trail path(64);
    std::array<glm::vec3, 3> samples{{{0,0,0}, {1,1,0}, {2,1,0}}};
    for (unsigned i = 0; i < samples.size(); ++i)
        path.push({.position = samples[i], .seconds = i / 60., .width = .02f});

    fx::Geometry mesh;
    path.build({.eye = {0,0,3}, .seconds = 2/60., .lifetime = .5,
                .repeatMetres = .25f, .tailScale = 0, .tailOpacity = 0}, mesh);
    std::cout << mesh.vertices.size() << " vertices, " << mesh.indices.size() << " indices\n";
}
```

Upload the vertices and indices, set your material and node slots in the view and submit `mesh.draw()` when the mesh is nonempty. Use a two-sided material. Reuse the same output object across frames to avoid new allocations. If you append geometry, offset the indices by the vertex base. See [the editor host](../examples/particle-lab/lab.cpp) for separate histories keyed by particle ID.

- **Record** one sample per simulation tick in world metres. Width is the full width. Use linear, nonnegative RGB with straight alpha from zero to one. Push with `.cut = true` to skip a connection across a teleport. Use `clear()` before restarting the clock.
- **Bound** the history to 2–1,048,576 points. New points evict the oldest. Moves shorter than 0.1 micrometres refresh the last sample without shifting its anchor. Downsample your path for larger spacing. Each strip with N visible points uses 2N vertices and 6(N−1) indices. Single points draw nothing.
- **Build** once per view at or after the last timestamp. Points expire at the lifetime boundary. Width and opacity interpolate linearly from their recorded values to the chosen fractions at expiry. U follows accumulated path distance in repeats. Whole repeats are rebased for precision. V runs across the width. Use a wrapping sampler.
- **Recover** from invalid parameters by correcting the input and rebuilding. Invalid samples or views throw before changing the path or output. Keep samples in local coordinates for small widths. End-on, reversing and intersecting strips can overlap or become edge-on. This primitive does not add caps, depth fading, twist correction for closed loops or collision detection.

## Why this frame

[Hanson and Ma](https://hdl.handle.net/2022/34260) transport a frame along a curve, which remains useful on straight runs where the Frenet normal is undefined. [Wang et al.](https://www.microsoft.com/en-us/research/wp-content/uploads/2016/12/Computation-of-rotation-minimizing-frames.pdf) use two reflections to reduce transport error. Both are appropriate when following an authored orientation. Here the strip must face the viewer. We cross the eye vector with the tangent, preserve the side sign and project the previous side into the normal plane near alignment. The first aligned sample uses an orthogonal basis. A perfect reversal uses the outgoing tangent.

[Unity's trail API](https://docs.unity3d.com/ja/current/ScriptReference/TrailRenderer.html) exposes spacing and lifetime. [Godot's ribbon mesh](https://docs.godotengine.org/en/stable/classes/class_ribbontrailmesh.html) exposes sections and subdivisions. This API keeps sampling with the caller, bounds history independently and splits on discontinuities. The [tests](../engine/render/trail-tests.cpp) cover expiry, ring wraps, reversals, near-duplicate drift, texture coordinates and cuts. For large counts, measure geometry upload and draw time separately from the simulation.

## Cost

Longer trails retain more segments and increase overdraw.

## Limits

Reset the history on a discontinuity.

[Compiled example](../examples/particle-lab/lab.cpp) · [How this was measured](progress.md)
