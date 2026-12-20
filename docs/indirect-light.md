# Bounce light across a room

**Scene lighting is off by default.** Try it in a small interior with a ceiling emitter. Add `engine_stage_diffuse_grid(game)` after the last shader staging call in `CMakeLists.txt`. In `raster.hpp` add `q.diffuseGrid = true;` after `q.shaders = looks::shaders;` in `prepared`. In `frame` replace `fx.indirect = fx.bounceRadius = 0;` with `fx.indirect = 1; fx.diffuseLight = engine::gpu::DiffuseLight::shared;`. Keep the photometric pipeline and the existing shaders. The renderer uses the scene for visibility. No light rectangles or baked probes are required. Set `fx.indirect = 0` to disable the return. The [light room](../examples/light-room/README.md) shows the comparison.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

## Light a small scene

Use the renderer source that includes the light room. The original C++ SDK 0.1.0-cpp.1 and alpha 4 predate these shaders.

Press **2** in the [example](../examples/light-room/main.cpp) for shared visibility or **3** for automatic selection. Press **1** to check the unlit ceiling. Move the block with Space and the emitter with **4**. For a custom loop, stage `engine_stage_pipeline(game)` and `engine_stage_photometric(game)` and any optional camera or material shaders, then call `engine_stage_diffuse_grid(game)` last. Create the Pipeline with `q.photometric = true; q.diffuseGrid = true;`. If a `grid-` program is missing, move the staging call after the material and lobe calls, then rebuild and relink the player. Before drawing, set these fields on your Effects.

```cpp
fx.indirect = 1;
fx.diffuseLight = engine::gpu::DiffuseLight::shared;
fx.diffuseSamples = 8;
```

- **Shared** casts segments against oriented solid bounds. Smooth rounded draws can use ellipsoids. Split a wall around a door into separate meshes or its solid bound will close the opening. Use opaque, closed geometry. Moving shadows can step and contact can look detached, especially under rounded objects. Broad faces approximate emitters. Textures, glass transmission, vertex programs and small cutouts do not describe secondary visibility accurately.
- **Automatic** tries DXR 1.1 triangle visibility on Windows with the same raster camera. WebGPU, unavailable tracing, incomplete geometry uploads, more than 262,144 indexed triangles or a hierarchy above its 64 MiB reservation use shared visibility. Reload after a partial append to retry. Check `pipeline.diffuseLight()` after the draw for `off`, `surface` or `rayTraced`. Forced shared works on the same adapter. DXR remains experimental because its process memory exceeded the room budget. Use shared to avoid the first hierarchy allocation.
- **Low** uses a coarser grid, two area samples and eight visibility rays per cell. Set `fx.diffuseLight = engine::gpu::DiffuseLight::low;`. For shared or automatic use 4, 8 or 16 samples. Each cell traces four times that many hemisphere rays. At most 16,384 cells exchange light four times. A still solve is reused across camera moves. Light, surface and pose changes can trigger a full solve. In the 1080p light room on RTX 4090, Low added at most 0.065 ms median on D3D12 and 0.072 ms on WebGPU while the block and light moved. Allow for a loading pause on a fresh browser. The [test log](progress.md#light-a-scene-from-its-draws) includes timing, memory and failed controls.
- **Off** preserves the previous lighting settings, which can include a sun gather. Set strength to zero for a zero-return control. Leave `q.diffuseGrid` false and omit its staging call to retain the original camera binaries and package size. Existing supplied panels and [local probes](local-probes.md) keep their own controls.

The solve uses the sun, built-in point, first four local lights and first four emissive draws. Choose separate draws for significant walls and lights. More than 64 draw slots including hidden slots are refused. Split the level or disable this option. Use finite transforms with nonzero scale and orthogonal axes. If the combined light list cannot fit 4 MiB even at minimum grid density, increase `lights::Options::tileSize` or reduce local lights. `pipeline.diffuseBytes()` reports working data and peak acceleration payload, excluding driver overhead. Check [compatibility](game-api.md#which-features-work-together) before enabling the legacy ray camera or panel list. Both request another lighting path and are refused by name.

## Keep a supplied panel list

**Panel lighting is off** because missing dividers leak light and coarse contact can jump. There is no tier field for it. In `raster.hpp`, in `prepared`, replace `q.shaders = looks::shaders;` with `q.indirectSurfaces = true;`, start the `single` expression with `q.indirectSurfaces ||` and remove the `if constexpr (!switchQuality)` block in `select` to keep one map. In `frame` replace `fx.indirect = fx.bounceRadius = 0;` with `fx.indirect = 1; fx.bounceRadius = 8; fx.indirectGrid = 2;`. Add `engine_stage_indirect_light(game)` in CMake. Remove the `choose` calls for keys 2 and 3 in `main.cpp` and use plain materials without lobes. Supply opaque blockers and emitters with `pipeline.setIndirectSurfaces(walls);` before drawing. The same Quality and Effects assignments apply in your loop. Clear the list or set strength to zero. See [the working return build](../examples/meridian/create.mjs).

**Author light rectangles by hand** for every reflector, emitter and opaque divider. **Not with surface shaders, including the starter's toon, dissolve and wobble.** The starter cannot enable this feature while it registers those programs in `Quality::shaders`. Try it in District instead.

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

In a loop keep the Pipeline. Call `setIndirectSurfaces` between draws when the **complete list** changes. It copies at most 32 entries. An invalid entry leaves the old list available. A draw also checks the [work limit](#cost-and-limits) for its grid. A list change marks every view's light history dirty. For continuous edits use `Effects::continuousLighting` and signal discontinuities with `ViewInput::cut`. For temporal targets use `renderTo` for every view and finish with one `present`. A direct window draw restarts the other views.

| Input | Meaning |
|---|---|
| `IndirectSurface::center` | World position in metres. Keep components within ±1,000,000 and use a nearby origin to preserve small gaps. |
| `u` and `v` | Perpendicular vectors from the centre to two edge midpoints. Each length is 0.001 to 10,000 m. Their cross product points toward the side that reflects and emits. Both sides block. |
| `albedo` and `emission` | Diffuse linear RGB reflectance in [0, 1] and outgoing RGB radiance in the scene's units, 0 to 10¹² per channel. Both default to black for a divider. Remove the metallic fraction from the supplied reflectance. |
| `Effects::indirect` | Nonnegative strength, default 1. |
| `Effects::bounceRadius` | Nonnegative metres, default 1.5. Full return to 80% of the radius, then smooth falloff to zero. Set the radius larger than the lamp height. |
| `Effects::indirectGrid` | 1–8 cells per axis, default 4. District uses 2 for fast and 4 for fine. Try 8 for one or two nearby reflectors if the list fits. The game owns these tiers. `Effects::samples` still controls the stock sun gather. |

Use `setIndirectSurfaces({})` to empty the list. An empty list, zero radius or zero strength contributes no dynamic return. To restore the stock sun gather create a Pipeline with `Quality::indirectSurfaces = false`. See the [compatibility table](game-api.md#which-features-work-together) for settings refused at construction. Light edits never recompile shaders.

## Where the light goes

1. A supplied reflector or emitter stays active behind the camera. There is no screen-edge switch or previous-frame source colour. This replaces the reflective sun-map gather for the entire view, including geometry with no rectangle. There is no leak-corrected sun gather in the fallback. The depth pass still runs for direct shadows.
2. As the patch contribution fades with distance, the [baked volume](local-probes.md) and its environment remain. The volume blends toward the distant atlas at the edge of its own box. Without an atlas the ambient term remains. These are additive background terms throughout. Exclude the dynamic contribution from the bake. A bright ambient, direct light or an inappropriate probe can still light a closed room.
3. [Ambient occlusion](ambient-occlusion.md) multiplies the diffuse return once alongside ambient light. The engine then applies receiver base colour, nonmetal fraction and exposure. Direct light and the visible emitter keep their existing treatment. Environment reflections still use the material and atlas. This path supplies no specular bounce.

## Cost and limits

Each view shades the rectangle cells on the CPU, checks the sun and lamps against the opaque rectangles and appends the lit cells to the local-light upload. The camera shader tests the open segment to each cell against the other rectangles. Contacts within 0.1 mm of the segment endpoints are ignored. The kernel uses the product of the two facing cosines times cell area divided by `π × distance² + area`. This disk approximation bounds a nearby sample. A large nearby panel can still show individual cells or miss a small spotlight. This is one diffuse bounce. It cannot infer blockers, holes, curves, transmission or moving silhouettes from the depth buffer.

**Keep `indirectGrid² × source rectangles × all rectangles ≤ 256` per active draw.** Count each rectangle with any albedo or emission once as a source, even in darkness. Include black dividers in the last count. Moving a light cannot push a valid list over the limit. At the default grid 4, four sources alone fit, as does one source with 15 dividers. A fifth source in the first case or one more divider in the second throws `std::invalid_argument` naming `Effects::indirectGrid` before shading or submission. Retry the same list at a lower grid, register a smaller group with its blockers, or set strength or radius to zero. Never drop a required divider to fit.

There are **zero extra passes and zero extra bytes per pixel** at 1080p. A draw needs 16 header bytes, 64 per rectangle and 32 per lit cell, at most 4,240 extra bytes (two sources at grid 8). The CPU reuses a vector containing a copy of the light list and this tail. The D3D12 upload can grow on first use. Both share the existing 4 MiB limit with light selection. On overflow increase tile size or reduce the list or grid. No new texture, descriptor, persistent history or readback is needed.

## Cost

At grid 2 and eight source panels the RTX 4090 camera took 0.754 ms at 1672 × 941.

## Limits

Register opaque dividers. Missing walls leak light and the contact strip can jump 64 codes against a target of four. Avoid moving blockers.

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](engineering/measurements.md#indirect-light-68)

### Why rectangles

[Technical notes](engineering/measurements.md#indirect-light-80)
