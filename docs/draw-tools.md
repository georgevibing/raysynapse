# Draw debug lines and sort glass

Draw boxes, axes and camera volumes over a running game, and fix blended meshes whose far walls cover their near walls. Both are experimental, opt-in headers. With the HDR Pipeline, [shapes and words in the world](debug-draw.md) do more.

## Use it

| Header | Use | Needs |
|---|---|---|
| [`render/debug.hpp`](../raysynapse/render/debug.hpp) | Collect 3D lines and convert them to pixel rectangles | GLM |
| [`device/debug.hpp`](../raysynapse/device/debug.hpp) | Put those rectangles in a `gpu::Hud` | GLM |
| [`render/transparency.hpp`](../raysynapse/render/transparency.hpp) | Split blended meshes and order their triangles | GLM |

### Run both on the CPU

Link `RaySynapse::render` as shown in [the build guide](build.md#integrate-with-cmake). This program orders the walls of a U-shaped glass block for one camera and outlines it, with no device.

```cpp
#include <raysynapse/device/debug.hpp>
#include <raysynapse/render/paths.hpp>
#include <raysynapse/render/renderer.hpp>
#include <raysynapse/render/transparency.hpp>

#include <iostream>
#include <vector>

int main() {
    using namespace raysynapse::render;
    const glm::vec2 outline[] = {{0, 0}, {3, 0}, {3, 3}, {2, 3}, {2, 1}, {1, 1}, {1, 3}, {0, 3}};
    auto block = extrude(outline, 1);
    const auto sections = splitSections(block); // One triangle per draw.

    MeshBuilder b;
    const auto glass = b.material(
        {.name = "glass", .base = {.6f, .8f, 1, .3f}, .roughness = .1f, .blend = true, .doubleSided = true});
    const auto shape = b.geometry(block, sections);
    b.mesh(shape, std::vector(sections.size(), glass));
    const auto scene = b.finish();

    const glm::vec3 eye(6, 4, 7), target(1.5f, 1.5f, .5f);
    const ViewInput view{.camera = {eye, glm::normalize(target - eye), 1.f, 16.f / 9, .1f, 100.f},
                         .width = 1280, .height = 720};
    Renderer<> renderer(scene);
    TriangleOrder order(scene);
    renderer.prepare(view);
    const auto sorted = order.apply(renderer.output(), view.camera);

    DebugLines lines;
    lines.box({0, 0, 0}, {3, 3, 1}, glm::mat4(1), {1, .8f, .2f, 1}).axes(glm::mat4(1));
    raysynapse::gpu::Hud hud;
    const auto drawn = raysynapse::gpu::drawDebug(hud, lines, view.camera, {0, 0, 1280, 720});

    std::cout << "Sorted " << sorted.triangles << " triangles, "
              << (sorted.result == TriangleOrderResult::exact ? "exact" : "check the statistics") << '\n'
              << "Drew " << drawn.drawn << " of " << drawn.lines << " lines\n";
}
```

The block has 28 triangles and the list has 15 lines.

### Use them in a frame

On the forward [Device](display.md), sort after `prepare` and before submission. Add lines after the image they describe and before panels that cover them.

```cpp
renderer.prepare(view, {}, policy);
order.apply(renderer.output(), view.camera);
device.renderTo(player, renderer.output(), light);

hud.clear();
hud.target(player, {0, 0, 960, 1080});
if (showDebug)
    raysynapse::gpu::drawDebug(hud, lines, view.camera, {0, 0, 960, 1080});
device.present(hud);
```

Use the same rectangle for `hud.target` and `drawDebug`, so lines stay inside their view.

With the HDR [Pipeline](display.md), call `pipeline.setTriangleOrder(raysynapse::render::TriangleOrderLimits{})` once before drawing. Both `draw` and `renderTo` then order each view after culling. Pass the Hud to `present(hud)` when targets fill the window. For a window with its own `draw`, use the whole window rectangle and call `setHud` before drawing.

### Draw debug lines

| Call | Draws |
|---|---|
| `line(from, to, color, width)` | One world-space line |
| `cross(center, size, color, width)` | Three short lines through a point |
| `axes(world, size, width)` | Local X, Y and Z in red, green and blue |
| `box(minimum, maximum, world, color, width)` | A local box, such as the bounds of a `Draw` |
| `circle(center, normal, radius, color, segments, width)` | A circle |
| `sphere(center, radius, color, segments, width)` | Three great circles |
| `frustum(camera, color, distance, width)` | The volume of another camera, shortened to `distance` when nonzero |

- **Colours** use straight alpha in display units from 0 to 1. **Widths** are pixels from 1 to 64, rounded to the nearest whole number.
- **Clipping.** Lines are clipped to the near and far planes, then to the rectangle. Perspective and parallel cameras both work.
- **Lifetime.** The list keeps its contents until `clear()`. Refill it each frame for moving objects.
- **Other outputs.** `lines.draw(camera, viewport, sink)` sends each pixel rectangle and colour to your sink.

### Choose a transparent path

The renderer sorts blended draws by the centre of their bounds and draws each one in index order, so one draw for a whole bowl or bottle can show its far wall over its near wall. Start with the first row and move down only if you still see the defect.

| Setup | Order | Cost |
|---|---|---|
| Unsplit mesh | By mesh centre | One draw |
| `trianglesPerDraw` above 1 | By group centre, fixed inside a group | One draw per group |
| One triangle per draw | By triangle centre, with no per-frame call | One draw per triangle |
| One triangle per draw with `TriangleOrder` | By depth where triangles overlap on screen | The same draws plus a CPU pass per view |

Set `doubleSided = true` to see the inner walls. With the default single-sided material, walls facing away are not drawn.

### Split a mesh

Use `splitSections(geometry, options)` before `MeshBuilder::geometry` and supply one material per section, as in the first example. Placements of that shape share the split mesh, which also suits [actor pools](gameplay.md#create-pools). For a scene that already exists, such as an imported one, call `splitDraw` before creating a renderer, device, `game::World` or deformation range.

```cpp
const auto split = splitDraw(scene, glassDraw, {.maxEdge = .25f, .trianglesPerDraw = 8});
```

The original draw ID remains valid and holds the first group. New draws follow at `split.firstAdded`, with the same node and material. A policy that selects this draw by ID must also accept the added IDs.

`maxEdge`, in local units, halves longer edges without opening cracks. Use it when long triangles sort badly by centre. `TriangleOrder` needs it only where triangles cross or form a cycle. `subdivide(geometry, maxEdge)` returns a refined mesh without grouping it.

### Run the tests

The tests need no GPU.

```sh
cmake -S raysynapse -B out/draw-tools -DCMAKE_BUILD_TYPE=Release
cmake --build out/draw-tools --config Release --target raysynapse-draw-tools-tests
ctest --test-dir out/draw-tools -C Release -R raysynapse-draw-tools-tests --output-on-failure
```

## Cost

- **Debug lines.** A HUD rectangle cannot rotate, so a diagonal line becomes a staircase of about one rectangle per pixel of its shorter side, up to 1024 across a 1080-pixel-high view. Reuse debug geometry between views when the inputs agree, and disable overlays before measuring the game.
- **Split draws.** Every draw adds a 256-byte instance per view and an indexed draw call, so keep splitting for the few meshes that need it.
- **Triangle order.** One CPU pass per view. Its time grows with the pairs that share screen columns. Turning it on or off in Pipeline resets temporal history.
- **Not benchmarked.** Neither the split nor the sort has been timed. Measure your own scene.

## Limits

- **Lines show through the scene**, because the HUD has no depth test. They have no antialiasing or temporal jitter. For thick world-space lines hidden by objects, use [line geometry](paths.md).
- **Capacity.** One list holds up to 65,536 lines. The Hud holds 65,536 rectangles, shared with your interface. `MeshBuilder` and `splitDraw` make up to 65,536 draws in a scene. An imported scene can have more, and `splitDraw` refuses that one.
- **Split defaults.** At most 4,096 triangles and 4,096 draws.
- **Sort defaults.** `TriangleOrder` compares up to 4,096 triangles and 1,048,576 pairs per view, across all single-triangle blended draws, including those of different meshes.
- **Mixed groups are approximate.** Blended draws with more than one triangle keep their slots in the list, and sorted triangles can move past them. Split every interacting surface for pairwise ordering.
- **CPU vertices only.** The sort reads CPU vertices and the prepared instance transforms. Do not use it for vertices moved only on the GPU.
- **Order only.** Sorting fixes blend order. It adds no refraction or coloured absorption.

## When it fails

- **Lines are missing or blocky.** Check the `DebugStats` that `drawDebug` returns. A line is drawn whole or dropped whole, and a full Hud never throws from `drawDebug`.

| Field | Meaning and response |
|---|---|
| `culled` | The line is outside the clip planes or rectangle |
| `dropped` | The line did not fit in `DebugOptions::maxQuads` or the space left in the Hud. Raise the budget or draw fewer lines |
| `coarse` | The line reached `quadsPerLine` and uses taller steps |

- **Glass still sorts wrongly.** Read the result of `apply`, or `pipeline.triangleOrderStats()` immediately after each view.

| Result | Meaning and response |
|---|---|
| `exact` | Every compared overlap is drawn back to front |
| `approximate` | `intersections` counts overlapping pairs that cross and `cycles` counts broken loops. Separate the meshes or set `maxEdge` to shrink the affected area |
| `skipped` | The view exceeds `maxTriangles` or `maxPairs`. The renderer order is unchanged. Raise the limit, use larger groups or split fewer meshes |

- **A call throws.** Bad input and a full scene throw `std::invalid_argument`. A full line list or a split past `maxTriangles` or `maxDraws` throws `std::length_error`. The list, geometry, scene or packet stays unchanged.
- **Check before shipping.** Inspect moving glass and lines on your target device.
- **Turn it off.** Stop calling `apply`, or pass `std::nullopt` to `pipeline.setTriangleOrder`. To remove the extra draws, load the scene without splitting it.

[Compiled example](../examples/district/main.cpp) · [How this was measured](progress.md) · [How it works](engineering/how-it-works.md#debug-lines-and-transparency)
