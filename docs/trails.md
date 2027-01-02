# Turn any path into a ribbon

A ribbon follows a moving point, such as a particle in flight. It turns to face the camera, can narrow and fade with age, and breaks where you cut it. Try **Trail** in [Particle Lab](../examples/particle-lab/README.md).

## Use it

[fx::Trail](../raysynapse/render/trail.hpp) keeps a moving point's recent path. Your application supplies positions, time, size, colour, a camera and a material. The result uses the same indexed [geometry](../raysynapse/render/fx.hpp) as decals.

Build this C++23 file with the [emitter CMake example](fx-runtime.md#emit-from-a-point-and-a-line). Replace the input array with measurements from your simulation. Three points give six vertices and twelve indices.

```cpp
#include <raysynapse/render/trail.hpp>
#include <array>
#include <iostream>

namespace fx = raysynapse::render::fx;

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

Upload the vertices and indices, set your material and node slots in the view and submit `mesh.draw()` when the mesh is nonempty. Use a two-sided material. If you append geometry, offset the indices by the vertex base. [The editor host](../examples/particle-lab/lab.cpp) keeps separate histories keyed by particle ID.

- **Record** one sample per simulation tick in world metres. Push with `.cut = true` to skip a connection across a teleport. Use `clear()` before restarting the clock.
- **Build** once per view at or after the last timestamp. Points expire at the lifetime boundary. Width and opacity interpolate linearly from their recorded values to the chosen fractions at expiry.
- **Texture** with a wrapping sampler. U follows accumulated path distance in repeats, and whole repeats are rebased for precision. V runs across the width.

| Setting | Meaning | Default |
|---|---|---|
| `Trail(capacity)` | Points kept, 2 to 1,048,576. New points evict the oldest | none |
| `TrailPoint::width` | Full width, in metres | 1 |
| `TrailPoint::color` | Linear, nonnegative RGB with straight alpha from 0 to 1 | 1 |
| `TrailPoint::cut` | Start another strip at this point | false |
| `TrailView::lifetime` | Seconds a point lives. Above 0 | 1 |
| `TrailView::repeatMetres` | Metres of path for one texture repeat along U | 1 |
| `TrailView::tailScale` | Width at expiry, as a fraction of the recorded width, 0 to 1 | 1 |
| `TrailView::tailOpacity` | Opacity at expiry, as a fraction, 0 to 1 | 1 |
| `TrailView::node`, `material` | Slots written into the geometry | 0 |

## Cost

- **Geometry.** Each strip with N visible points uses 2N vertices and 6(N−1) indices. Longer trails retain more segments and increase overdraw.
- **Allocation.** `build` reuses the caller's output buffers. Reuse the same output object across frames to avoid new allocations.
- **Many trails.** For large counts, measure geometry upload and draw time separately from the simulation.

## Limits

- **Single points draw nothing.** A strip needs two live points.
- **Reset the history on a discontinuity** with `.cut = true` or `clear()`.
- **Tiny moves merge.** Moves shorter than 0.1 micrometres refresh the last sample without shifting its anchor. Downsample your path for larger spacing.
- **Keep samples in local coordinates** for small widths.
- **Overlaps.** End-on, reversing and intersecting strips can overlap or become edge-on.
- **No extras.** This primitive does not add caps, depth fading, twist correction for closed loops or collision detection.

## When it fails

Invalid samples or views throw `std::invalid_argument` before changing the path or output. Correct the input and rebuild.

- **`fx.trail capacity must be in [2,1048576]`.** Choose a capacity in that range.
- **`fx.trail invalid position, time, width or colour`.** A value is not finite, the width is negative, a colour channel is negative or alpha is outside 0 to 1.
- **`fx.trail timestamps must be nondecreasing`.** Push samples in time order, or `clear()` before restarting the clock.
- **`fx.trail invalid view or time before last point`.** Build at or after the last timestamp, with a positive lifetime and tail fractions from 0 to 1.

[Compiled example](../examples/particle-lab/lab.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#trails-and-ribbons)
