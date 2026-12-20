# Bounce light across a room

A red wall in the sun can tint a white floor. A lamp can light a character after it leaves the picture. On a photometric raster [Pipeline](../engine/device/README.md#lighting-and-quality), describe the important surfaces with a few opaque rectangles. They reflect the sun, the built-in point and [local lights](many-lights.md), including spots. They can also emit their own light.

**Use this for small areas you can describe accurately.** The renderer shades actual visible surfaces, including posed meshes. Only the supplied rectangles cast or block the return. Moving a mesh, changing a texture or unloading a building does not change the rectangles. Start with one lamp and the walls around it.

## Try it in District

Run `./dev district` with `DISTRICT=manual,dusk,lamp`, then `DISTRICT=manual,dusk,bounce`. On Windows set `$env:DISTRICT` and use `.\dev.cmd district`. For `./dev district --web` append `?district=manual,dusk,bounce` to the player address. Walk toward the screen. The second run lights the street and the crowd below the same amber lamp. [District](../examples/district/main.cpp) shares the position, axes and radiance between the visible lamp and the lighting calculation. The game leaves both options off by default.

## Supply the surfaces

Call `engine_stage_pipeline(game)`, `engine_stage_photometric(game)` and `engine_stage_indirect_light(game)` for a target linked to `engine::device`. The last call builds the camera programs for the sun map and soft pages, each with and without ambient occlusion. Stock users can omit this call.

For [screen-space reflections](reflections.md), also call `engine_stage_reflections(game)`. Calling the two staging functions in either order adds `physical-reflect-indirect-scene-ps` and `physical-reflect-indirect-center-pages-ps` to that target. Set `Quality::screenReflections` and `Quality::indirectSurfaces` before constructing the pipeline. Set `Effects::reflections` to 1 to see the glossy image over the diffuse light. A history cut removes the reflection for the first frame. The diffuse light still comes from the current surfaces. You can pair either reflections or ambient occlusion with indirect light. Enabling all three throws at construction.

Compare `DISTRICT=manual,dusk,lamp,wet` with `DISTRICT=manual,dusk,bounce,wet` to keep the glossy street in both runs.

```cpp
#include <engine/device/pipeline.hpp>
#include <array>

void drawRoom(engine::render::Scene& scene, const engine::gpu::Config& config,
              engine::render::ViewInput view, const engine::gpu::Lighting& light,
              const engine::gpu::IndirectSurface& wall,
              const engine::gpu::IndirectSurface& divider) {
    namespace gpu = engine::gpu;
    gpu::Quality quality{.photometric = true};
    quality.indirectSurfaces = true;
    gpu::Pipeline pipeline(scene, config, quality);
    const std::array surfaces{wall, divider};
    pipeline.setIndirectSurfaces(surfaces);
    gpu::Effects effects;
    effects.indirect = 1;
    effects.bounceRadius = 8;
    effects.indirectGrid = 4;
    pipeline.draw(view, light, effects);
}
```

In a loop keep the Pipeline. Call `setIndirectSurfaces` between draws when the **complete list** changes. It copies at most 32 entries. A failed validation leaves the old list available. A list change marks every view's light history dirty. For continuous edits use `Effects::continuousLighting` and signal discontinuities with `ViewInput::cut`. For temporal targets use `renderTo` for every view and finish with one `present`. A direct window draw restarts the other views.

| Input | Meaning |
|---|---|
| `IndirectSurface::center` | World position in metres. Keep components within ±1,000,000 and use a nearby origin to preserve small gaps. |
| `u` and `v` | Perpendicular vectors from the centre to two edge midpoints. Each length is 0.001 to 10,000 m. Their cross product points toward the side that reflects and emits. Both sides block. |
| `albedo` and `emission` | Diffuse linear RGB reflectance in [0, 1] and outgoing RGB radiance in the scene's units, 0 to 10¹² per channel. Both default to black for a divider. Remove the metallic fraction from the supplied reflectance. |
| `Effects::indirect` | Nonnegative strength, default 1. |
| `Effects::bounceRadius` | Nonnegative metres, default 1.5. Full return to 80% of the radius, then smooth falloff to zero. Set the radius larger than the lamp height. |
| `Effects::indirectGrid` | 1–8 cells per axis, default 4. District uses 2 for fast and 4 for fine. Try 8 near a wall. The game owns these tiers. `Effects::samples` still controls the stock sun gather. |

Use `setIndirectSurfaces({})` to empty the list. An empty list, zero radius or zero strength contributes no dynamic return. To restore the stock sun gather create a Pipeline with `Quality::indirectSurfaces = false`. See the [compatibility table](game-api.md#which-features-work-together) for settings refused at construction. Light edits never recompile shaders.

## Where the light goes

1. A supplied reflector or emitter stays active behind the camera. There is no screen-edge switch or previous-frame source colour. This replaces the reflective sun-map gather. The depth pass still runs for direct shadows.
2. As the patch contribution fades with distance, the [baked volume](local-probes.md) and its environment remain. The volume blends toward the distant atlas at the edge of its own box. Without an atlas the ambient term remains. These are additive background terms throughout. Exclude the dynamic contribution from the bake. A bright ambient, direct light or an inappropriate probe can still light a closed room.
3. [Ambient occlusion](ambient-occlusion.md) multiplies the diffuse return once alongside ambient light. The engine then applies receiver base colour, nonmetal fraction and exposure. Direct light and the visible emitter keep their existing treatment. Environment reflections still use the material and atlas. This path supplies no specular bounce.

## Cost and limits

Each view shades the rectangle cells on the CPU, checks the sun and lamps against the opaque rectangles and appends the lit cells to the local-light upload. The camera shader tests the open segment to each cell against the other rectangles. Contacts within 0.1 mm of the segment endpoints are ignored. The kernel uses the product of the two facing cosines times cell area divided by `π × distance² + area`. This disk approximation bounds a nearby sample. A large nearby panel can still show individual cells or miss a small spotlight. This is one diffuse bounce. It cannot infer blockers, holes, curves, transmission or moving silhouettes from the depth buffer.

There are **zero extra passes and zero extra bytes per pixel** at 1080p. A draw needs 16 header bytes, 64 per rectangle and 32 per lit cell, at most 67,600 extra bytes. The CPU reuses a vector containing a copy of the light list and this tail. The D3D12 upload can grow on first use. Both share the existing 4 MiB limit with light selection. On overflow increase tile size or reduce the list or grid. No new texture, descriptor, persistent history or readback is needed. CPU cost grows with lights × cells × walls and fragment cost with lit cells × walls. Limit the list to a room or lamp group.

On a shared RTX 4090, one wall and a 1672 × 941 receiver at 1× raised the D3D12 median camera time from 0.054 to 0.119–0.120 ms at grid 4, over 120 frames after 60 warmups. At grid 8 the camera took 0.302 ms. These are indicative timestamps for one fixture. They exclude CPU submission, shader setup and presentation. Browser timing, a full list and production pacing are open. See [measurements and remaining limits](progress.md#bounce-light-across-a-room).

## Why rectangles

A screen-space gather could reuse the horizon depth walk and recover fine on-screen detail. It loses both the emitter and blockers outside the image. A sun map keeps the emitter in light space but has no receiver-to-emitter visibility. On the [kit check](../examples/kit-check/README.md#indirect-light) that gather returned 15.58% as much indirect light in the closed room as in the lit room. Explicit blockers brought that ratio to zero. The tradeoff is the extra geometry description.

The area approximation follows [Bunnell, GPU Gems 2, chapter 14](https://developer.nvidia.com/gpugems/gpugems2/part-ii-shading-lighting-and-shadows/chapter-14-dynamic-ambient-occlusion-and). [Laine et al., Incremental Instant Radiosity](https://research.nvidia.com/sites/default/files/pubs/2007-06_Incremental-Instant-Radiosity/laine2007egsr_paper.pdf) use shadowed virtual point lights with cached visibility. For a small number of surfaces we can instead trace the short segments analytically. [OGRE-Next](https://raw.githubusercontent.com/OGRECave/ogre-next/master/Components/Hlms/Pbs/src/InstantRadiosity/OgreInstantRadiosity.cpp) samples diffuse colour and merges nearby virtual lights. [Q3Map2](https://raw.githubusercontent.com/id-Software/GtkRadiant/master/tools/quake3/q3map2/light_bounce.c) subdivides diffuse emitters. Fixed cells avoid a change of sample pattern as the viewer turns. No code or assets were imported.
