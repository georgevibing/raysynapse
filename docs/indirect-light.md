# Bounce light across a room

**Bounce light is off by default.** Try it beside a sunlit wall or in the [light room](../examples/light-room/README.md). Add `engine_stage_diffuse_grid(game)` after the last material in `CMakeLists.txt`. In `raster.hpp`, add `q.diffuseGrid = true;` after `q.shaders = looks::shaders;` in `prepared`. In `frame`, after `fx.indirect = fx.bounceRadius = 0;`, add `fx.indirect = 1; fx.diffuseLight = engine::gpu::DiffuseLight::shared;`. Rebuild both players. Set `fx.indirect = 0;` to compare with the return disabled.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

## Light a small scene

A lit red wall should tint nearby white flooring. A ceiling lamp should light a block even when the lamp leaves the picture. The renderer can estimate both from the meshes, materials and lights you already draw. Leave openings in the mesh. A doorway can be part of a single indexed wall.

Start with a source checkout containing the [light room](../examples/light-room/README.md#run). The original C++ SDK 0.1.0-cpp.1 and alpha 4 predate these shaders. Run the example, turn bloom off with **Enter**, then switch between **1** and **2**. The panel should stay bright in both views. Look for light on the ceiling beside it, colour on the floor near the walls and a darker room through the doorway. Slide the short block with **Space**, move the light with **4** and change camera with **C**. Use **5** to add the walking character.

[![The white sphere picks up red and green light from the walls and casts a soft shadow on the floor](indirect-room.png)](../examples/light-room/README.md)

*Windows player at 1920 × 1080, High, experimental shared visibility. The panel is the only light. Bloom is off.*

### In your own loop

Link to `engine::device`. Stage the pipeline and photometric programs first. Add any optional materials, pages and effects before the grid. The last call builds the camera variants used by this target.

```cmake
engine_stage_pipeline(game)
engine_stage_photometric(game)
# Stage any optional camera and material programs here.
engine_stage_diffuse_grid(game)
```

Create one [Pipeline](../engine/device/README.md#lighting-and-quality) with the reservation. Choose the light setting on each draw. The [day and night recipe](recipes/day-and-night.md) shows the equivalent starter edits and how to save the selected technique in a shot.

```cpp
namespace gpu = engine::gpu;
gpu::Quality q{.photometric = true};
q.diffuseGrid = true;
gpu::Pipeline pipeline(scene, config, q);

gpu::Effects fx;
fx.diffuseLight = gpu::DiffuseLight::shared;
fx.diffuseSamples = 8;
fx.indirect = 1;
pipeline.draw(view, light, fx);

const auto technique = pipeline.diffuseLight();
const bool limited = pipeline.diffuseLimited();
const auto bytes = pipeline.diffuseBytes();
```

Read these values after a successful draw. For several cameras, read them after each view. `technique` reports the active `gpu::DiffuseTechnique`. A true `limited` means some geometry, lighting or surface detail was approximated or omitted to fit the solve. It can also indicate a deformed mesh. The camera still draws the scene.

| `gpu::DiffuseLight` request | What the player uses |
|---|---|
| `off` | Default. The previous sun gather can still run. Set `fx.indirect = 0` for a comparison without either return. |
| `shared` | `surface` on both players. Start here for a repeatable comparison. |
| `automatic` | Also `surface` on both players. It keeps Windows and WebGPU on the same path. |
| `low` | `surface` with a coarser grid, two area samples and eight visibility rays per cell. |
| `enhanced` | Explicit experimental request for `rayTraced` on Windows with DXR 1.1. WebGPU and unsupported configurations use `surface`. |

For a clean stock build leave `q.diffuseGrid` false and omit the grid staging call. Setting the strength to zero at runtime retains the reserved buffers and shader variants. If a `grid-` program is missing, move the staging call after the last material and lobe calls, then rebuild and relink the player.

### What changes when you move

1. **Find nearby surfaces.** The renderer chooses up to 128 enabled draws by distance to their world bounds. Offscreen objects can contribute. A larger level keeps drawing, with the solve concentrated around the camera. Distant geometry keeps its direct lighting but may lose bounce.
2. **Test visibility.** The shared compute shader traces a tree of instances, then a tree of indexed triangles in each mesh’s local coordinates. Rigid copies share mesh data. A verified closed box can use an exact intersection with its faces. A wall with an opening keeps its triangles. The renderer refreshes the instance tree when objects move. A geometry edit invalidates cached mesh data.
3. **Exchange diffuse light.** Surface grids hold up to 16,384 cells. The sun, built-in point, four [local lights](many-lights.md) nearest the camera and up to four emissive draws nearest the camera feed them. Flat emitters shine from the authored side. A thick source is approximated by a two-sided rectangle. The solver transfers light four times and the camera interpolates the result at each receiver.
4. **Update while moving.** The first solve fills the links between cells. Compatible window draws can update a quarter of those links at a time while recomputing the current illumination. A cut, a new layout or a change of technique starts a fresh solve. A settled view can reuse the result. Moving blockers can take several frames to settle.

Use `fx.diffuseSamples` of 4, 8 or 16. The default 8 gives eight samples per area source and 32 hemisphere rays for each full cell update. Low uses its fixed counts. Above 64 active draws the renderer uses six directional samples per resident draw, each with a single site. On sparse meshes the sites come from actual triangles. A short ray through the centre of a railing or ring can miss every bar. Non-box mesh lights use two triangle samples weighted by area. The default then uses eight hemisphere rays per site. This can leave broad changes in brightness across a whole material. The older `fx.samples`, `fx.bounceRadius` and `fx.indirectGrid` settings do not control this grid.

### Follow a moving receiver

For an experimental comparison, add `q.temporalScale = gpu::TemporalScale::native;` **before** creating the grid pipeline above. Draw the same view with `view.sampling = engine::render::Sampling::temporal;`. The [temporal settings](lighting-motion.md) also work at 67% and 50%. Turn past a lit character, stop, then move the lamp. Keep `fx.indirect = 1` for both runs. Recreate the pipeline with `q.temporalScale = gpu::TemporalScale::off` to restore the previous solve. A single-sampled view always uses that solve.

The hemisphere turns with each rigid receiver. Each view retains the light reaching a grid cell before applying the receiver's colour and exposure. The visible result follows the same motion vectors and depth checks as the rest of the scene. The analytic contact calculation still runs at the current position. It can change sharply as a real shadow moves.

Large changes get less weight for one four-frame cycle of visibility updates. This can delay a real lighting change. Set `view.cut = true` for one draw after an abrupt change, then clear it. A cut, a scene edit or an empty grid invalidates stored light. A cell also starts fresh if its draw, face or grid coordinates change. A moving skin still casts into the shared grid using the uploaded mesh pose. The camera follows the animated surface, but its secondary visibility can disagree. Keep the effect off if the character flashes or a light lingers.

Reserving both features adds 4,456,448 bytes to the grid on either player. That covers the window and up to 16 targets with 16 bytes per cell. There is no additional image or per-frame allocation for this history. Preparing the shared compute programs moves their setup into loading. An explicit DXR request can still prepare a hierarchy on first use.

### Check the energy

Start at strength 1 with exposure held constant. The return includes the first segment from a mesh emitter and light reflected by surfaces. The sun and point lights still illuminate visible receivers directly. A white floor shows most of the diffuse return, while a fully metallic surface has no diffuse component. The grid replaces the sun gather for the entire view. For glossy detail, see [screen-space reflections](reflections.md).

In a room lit only by an emissive panel, the ceiling beside it should darken when you set strength to zero. If a sealed room stays bright, check for ambient light, an environment or a baked probe as well as a missed blocker. If light vanishes as you move, check the coverage flag and the light list before raising the strength.

## Cost

The grid reservation adds 4 MiB for surface data and 12 MiB for triangle trees alongside the existing light list. Budget separately for uploads, CPU copies and shader preparation. `pipeline.diffuseBytes()` reports the renderer’s working allocation and peak acceleration payload. It excludes driver overhead. Check the [timing procedure](../examples/kit-check/README.md#time-the-room) for both working bytes and process or buffer deltas. Prepare the pipeline during loading, especially in Chromium.

In the light room at 1920 × 1080 High with temporal scale off, the RTX 4090 used 17,039,360 working bytes on both players. With eight samples, the largest added GPU median across three trials was 0.39 ms still and 0.69 ms moving on Windows, 0.29 and 0.85 ms in Chromium. A fresh process took 1.51 s and 2.44 s respectively to complete the first shared frame. Keep the loading screen until that frame is ready.

Large levels can cost more even with reduced coverage. Windows DXR was faster on the GPU in Meridian, but added 118 MB of process memory against 96 MB in the room. Keep automatic on the shared path. See the [room and level results](progress.md#indirect-light-at-level-scale) and [measurement plan](engineering/indirect-light-plan.md).

## Limits

- **Check moving actors before shipping.** In both players the light can change abruptly on a character’s head or wheel. Large surfaces can show rectangular patches of light. Compare the same route with `fx.indirect = 0`. Keep the effect off for affected views and use direct lights or [baked probes](local-probes.md). A true `diffuseLimited()` can help explain missing light, including from a mesh emitter too large for the triangle budget even when it casts no shadows.
- **Contact depends on geometry.** With one broad area emitter and up to 24 nearby draws, the camera can refine shadow edges and contact at each pixel for closed boxes and recognised rounded shapes. Low, multiple emitters and general mesh blockers use the surface estimate. Inspect feet, sill edges and curved surfaces in motion. Merging draws can change this approximation even when the opening stays clear.
- **Visibility and colour have different detail.** A ray can hit the correct triangle while the surface grid smooths a narrow strip or mixes details at a corner. Secondary lighting uses material factors. Fine texture patterns, cutouts, transmission and vertex shader displacement can disagree with the camera. Shared visibility uses the bind pose for GPU-skinned meshes, even when the visible pose changes. Check moving characters separately. Use finite transforms with nonzero scale and perpendicular axes.
- **Watch the working region.** The grid can reduce density, omit outlying surfaces or run out of mesh storage. Software rays stop at 256 tree visits in the room and 1,024 on the coarser path. An unresolved segment can lose light. Check `diffuseLimited()` as the camera travels and compare with strength zero. With more than four local lights, a different lamp can start contributing as you walk. Avoid relying on one distant emitter for the whole level.
- **Fallback has limits.** Enhanced uses shared when inline queries are unavailable, uploads are incomplete, indexed geometry exceeds 262,144 triangles or the hierarchy would exceed its 64 MiB reservation or available budget. Recreate the pipeline after an incomplete append to retry. Check `diffuseLight()` after the draw.
- **Keep the raster camera.** Set `Quality::tracing` to `Tracing::raster` and leave `Quality::indirectSurfaces` false. The [compatibility table](game-api.md#which-features-work-together) covers other settings. [Local probes](local-probes.md) and ambient light remain additive. Exclude the dynamic return from a bake to avoid double lighting.

[Compiled example](../examples/light-room/main.cpp) · [How this was measured](../examples/kit-check/README.md#automatic-diffuse-light)

## Keep a supplied panel list

Older games may use `Pipeline::setIndirectSurfaces` for a few hand-authored rectangles. The panels replace the sun gather with one diffuse bounce. Only those rectangles can reflect, emit or block this light. If a mesh moves or disappears, the game must update the list.

**To migrate**, make sure the visible meshes include the emitters and blockers. Remove `setIndirectSurfaces` calls, `Quality::indirectSurfaces` and `engine_stage_indirect_light`. Restore your material programs and follow [the scene setup](#in-your-own-loop). Compare the same camera at fixed exposure. A radius or panel count that worked for one bounce does not predict the new brightness.

The supplied list still has a [known contact failure](progress.md#bound-indirect-light-work). During the turn the floor strip jumped 64 codes against a limit of 4. The kit records this retired assertion and continues grading the other panel checks.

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

At grid 2 and eight source panels the RTX 4090 camera took 0.754 ms at 1672 × 941. Register opaque dividers to limit leakage. Avoid moving blockers unless you can keep every rectangle current.

[Meridian setup](../examples/meridian/create.mjs) · [Panel example](../examples/meridian/main.cpp) · [Panel measurements](engineering/measurements.md#indirect-light-68)

### Why rectangles

[Technical notes](engineering/measurements.md#indirect-light-80)
