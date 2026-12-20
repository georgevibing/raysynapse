# Draw debug lines and sort glass

**Experimental** · [Cameras](cameras.md) · [HUD](display.md) · [Meshes](drawing.md)

Draw boxes, axes and camera volumes over a running game, and fix blended meshes whose far walls cover their near walls. Both tools are opt-in headers. Projects that do not include them keep the same code and output.

| Header | Use | Needs |
|---|---|---|
| [`render/debug.hpp`](../engine/render/debug.hpp) | Collect 3D lines and convert them to pixel rectangles | GLM |
| [`device/debug.hpp`](../engine/device/debug.hpp) | Put those rectangles in a `gpu::Hud` | GLM |
| [`render/transparency.hpp`](../engine/render/transparency.hpp) | Split blended meshes and order their triangles | GLM |

## Run both on the CPU

Link `engine::render` as shown in [the build guide](build.md#integrate-with-cmake). This program builds a U-shaped glass block, orders its walls for one camera and outlines it. It needs no device.

```cpp
#include <engine/device/debug.hpp>
#include <engine/render/paths.hpp>
#include <engine/render/renderer.hpp>
#include <engine/render/transparency.hpp>

#include <iostream>
#include <vector>

int main() {
    using namespace engine::render;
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
    engine::gpu::Hud hud;
    const auto drawn = engine::gpu::drawDebug(hud, lines, view.camera, {0, 0, 1280, 720});

    std::cout << "Sorted " << sorted.triangles << " triangles, "
              << (sorted.result == TriangleOrderResult::exact ? "exact" : "check the statistics") << '\n'
              << "Drew " << drawn.drawn << " of " << drawn.lines << " lines\n";
}
```

The block has 28 triangles and the list has 15 lines.

## Use them in a frame

On the forward [Device](display.md), sort after `prepare` and before submission. Add lines after the image they describe and before panels that should cover them.

```cpp
renderer.prepare(view, {}, policy);
order.apply(renderer.output(), view.camera);
device.renderTo(player, renderer.output(), light);

hud.clear();
hud.target(player, {0, 0, 960, 1080});
if (showDebug)
    engine::gpu::drawDebug(hud, lines, view.camera, {0, 0, 960, 1080});
device.present(hud);
```

Use the same rectangle for `hud.target` and `drawDebug`. Lines stay inside it, so split views do not leak into each other. With the HDR [Pipeline](display.md), enable per-view ordering with `pipeline.setTriangleOrder(engine::render::TriangleOrderLimits{})`. The Pipeline prepares each view internally. Pass the Hud to `present(hud)` when drawing targets. For a direct `draw`, use the whole window rectangle and call `setHud` before drawing. Restore the default sort with `pipeline.setTriangleOrder(std::nullopt)`.

## Draw debug lines

| Call | Draws |
|---|---|
| `line(from, to, color, width)` | One world-space line |
| `cross(center, size, color, width)` | Three short lines through a point |
| `axes(world, size, width)` | Local X, Y and Z in red, green and blue |
| `box(minimum, maximum, world, color, width)` | A local box, such as the bounds of a `Draw` |
| `circle(center, normal, radius, color, segments, width)` | A circle |
| `sphere(center, radius, color, segments, width)` | Three great circles |
| `frustum(camera, color, distance, width)` | The volume of another camera, shortened to `distance` when nonzero |

- Colours use straight alpha in display units from 0 to 1. Widths are pixels from 1 to 64 and use the nearest whole number.
- Lines are clipped to the near and far planes, then to the rectangle. Perspective and parallel cameras both work.
- The list keeps its contents until `clear()`. Clear and refill it each frame for moving objects.
- For another output, call `lines.draw(camera, viewport, sink)`. The sink receives a pixel rectangle and a colour.

A HUD rectangle cannot rotate, so a diagonal line becomes a staircase with about one rectangle per pixel of its shorter side. A line across a 1080-pixel-high view can use 1024 of them. Check the returned `DebugStats`.

| Field | Meaning and response |
|---|---|
| `culled` | The line is outside the clip planes or rectangle |
| `dropped` | The line did not fit in `DebugOptions::maxQuads` or the space left in the Hud. Raise the budget or draw fewer lines |
| `coarse` | The line reached `quadsPerLine` and uses taller steps |

A line is drawn whole or dropped whole. A full Hud never throws from `drawDebug`.

## Choose a transparent path

The renderer sorts blended draws by the centre of their bounds and draws each one in index order. One draw for a whole bowl or bottle can therefore show its far wall over its near wall. Start with the first row and move down only if you still see the defect.

| Setup | Order | Cost |
|---|---|---|
| Unsplit mesh | By mesh centre | One draw |
| `trianglesPerDraw` above 1 | By group centre, fixed inside a group | One draw per group |
| One triangle per draw | By triangle centre, with no per-frame call | One draw per triangle |
| One triangle per draw with `TriangleOrder` | By depth where triangles overlap on screen | The same draws plus a CPU pass per view |

Set `doubleSided = true` to see the inner walls. With the default single-sided material, walls facing away are not drawn.

### Split a mesh

Use `splitSections(geometry, options)` before `MeshBuilder::geometry` and supply one material per section, as in the first example. Placements of that shape share the split mesh, which also suits [actor pools](gameplay.md#create-pools).

Use `splitDraw` for a scene that already exists, such as an imported one. Call it before creating a renderer, device, `game::World` or deformation range.

```cpp
const auto split = splitDraw(scene, glassDraw, {.maxEdge = .25f, .trianglesPerDraw = 8});
```

The original draw ID remains valid and holds the first group. New draws follow at `split.firstAdded`, with the same node and material. A policy that selects this draw by ID must also accept the added IDs.

`maxEdge` is in local units. It halves longer edges until none remain. Neighbouring triangles split shared edges at the same point, so no cracks open. Use it when long triangles sort badly by centre. `TriangleOrder` does not need it unless triangles cross or form a cycle. `subdivide(geometry, maxEdge)` returns a refined mesh without grouping it.

### Read the sorting result

`TriangleOrder` compares all single-triangle blended draws in the view together, including those of different meshes.

| Result | Meaning and response |
|---|---|
| `exact` | Every compared overlap is drawn back to front |
| `approximate` | `intersections` counts overlapping pairs that cross and `cycles` counts broken loops. Separate the meshes or set `maxEdge` to shrink the affected area |
| `skipped` | The view exceeds `maxTriangles` or `maxPairs`. The renderer order is unchanged. Raise the limit, use larger groups or split fewer meshes |

## Limits and recovery

- Debug lines always show through the scene, because the HUD has no depth test. They have no antialiasing or temporal jitter. For thick world-space lines hidden by objects, use [line geometry](paths.md).
- One list holds up to 65,536 lines. The Hud holds 65,536 rectangles, shared with your interface.
- Splits default to at most 4,096 triangles and 4,096 draws. A scene holds up to 65,536 draws. Every draw adds a 256-byte instance per view and an indexed draw call, so keep this for the few meshes that need it. Neither the split nor the sort has been benchmarked. Measure your own scene.
- `TriangleOrder` defaults to 4,096 triangles and 1,048,576 compared pairs per view. Its time grows with the pairs that share screen columns.
- Blended draws with more than one triangle keep their slots in the list. Sorted triangles can move past them, so the relative order of the two groups is approximate. Split every interacting surface for pairwise ordering.
- Call `pipeline.setTriangleOrder(engine::render::TriangleOrderLimits{})` once before drawing. Both `draw` and `renderTo` apply the order after culling. Inspect `pipeline.triangleOrderStats()` immediately after each view. Between batches, pass `std::nullopt` to restore the usual sort. Both changes reset temporal history.
- The sort reads CPU vertices and the prepared instance transforms. Do not use it for vertices moved only on the GPU.
- Sorting fixes blend order. It adds no refraction or coloured absorption.
- Bad input and a full scene throw `std::invalid_argument`. A full line list or a split past `maxTriangles` or `maxDraws` throws `std::length_error`. In both cases the list, geometry, scene or packet stays unchanged.
- To turn sorting off, stop calling `apply`. To remove the extra draws, load the scene without splitting it.

## Run the tests

The [tests](../engine/render/draw-tools-tests.cpp) compare lines with `Perspective::project`, check split meshes for open seams and cast rays through a concave mesh to verify the drawn order. They need no GPU.

```sh
cmake -S engine -B out/draw-tools -DCMAKE_BUILD_TYPE=Release
cmake --build out/draw-tools --config Release --target engine-draw-tools-tests
ctest --test-dir out/draw-tools -C Release -R engine-draw-tools-tests --output-on-failure
```

Inspect moving glass and lines on your target device before shipping.

## Cost

Reuse debug geometry between views when the inputs agree.

## Limits

Disable overlays before measuring the game.

[Compiled example](../examples/district/main.cpp) · [How this was measured](progress.md)
