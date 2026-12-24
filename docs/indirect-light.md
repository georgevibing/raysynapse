# Indirect light

A lit red wall can tint a white floor. A ceiling lamp can light a block after it leaves the picture. The renderer estimates this bounce from the meshes, materials and lights you draw. Keep doorways open in the wall mesh.

## Turn it on

**Bounce light is off by default.** Try it beside a sunlit wall or in the [light room](../examples/light-room/README.md). Add `engine_stage_diffuse_grid(game)` after the last material in `CMakeLists.txt`. In `raster.hpp`, add `q.diffuseGrid = true;` after `q.shaders = looks::shaders;` in `prepared`. In `frame`, after `fx.indirect = fx.bounceRadius = 0;`, add `fx.indirect = 1; fx.diffuseLight = engine::gpu::DiffuseLight::shared;`. Rebuild both players. Set `fx.indirect = 0;` to compare with the return disabled.

### Light a small scene

Run the [light room](../examples/light-room/README.md#run), turn bloom off with **Enter**, then switch between **1** and **2**. The panel should stay bright in both views. Look for light on the ceiling beside it, colour on the floor near the walls and a darker room through the doorway. Slide the short block with **Space**, move the light with **4** and change camera with **C**. Use **5** to add the walking character.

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

Create one [Pipeline](../engine/device/README.md#lighting-and-quality) with the reservation. Choose the light setting on each draw. The [day and night recipe](recipes/day-and-night.md) shows it in the starter.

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
| `probes` | `probes` on both players. Start here for a level with streets, rooms and moving characters. Points in space around the camera, 0.75 m apart nearby, collect bounce light and the share of the sky each place can see. |
| `shared` | `surface` on both players. Finer contact in one small room. Start there for a repeatable comparison. |
| `automatic` | Also `surface` on both players. It keeps Windows and WebGPU on the same path. |
| `low` | `surface` with a coarser grid, two area samples and eight visibility rays per cell. |
| `enhanced` | Explicit experimental request for `rayTraced` on Windows with DXR 1.1. WebGPU and unsupported configurations use `surface`. |

For a clean stock build leave `q.diffuseGrid` false and omit the grid staging call. Zero strength keeps the reserved memory. If a `grid-` program is missing, move the staging call after the last material and lobe calls, then rebuild and relink the player.

Use `fx.diffuseSamples` of 4, 8 or 16. Start with 8. Low and probes use fixed counts.

### Light a level with probes

Keep the reservation and staging above. Set `fx.diffuseLight = engine::gpu::DiffuseLight::probes;` and leave `fx.indirect` at 1. In the [light room](../examples/light-room/README.md) press **6**. In [District](../examples/district/README.md) set `DISTRICT=probes`. Look at a street in shadow: it picks up warm light from the sunlit side, and a covered place gets less sky.

For soft contact under small objects add [traced contact shadows](ambient-occlusion.md#contact-shadows-for-probes).

Probes also shade `Lighting::ambient` and the environment, so an alley or a room darkens without a bake. One field serves every view and follows the largest one. After 400 frames without a change nearby the updates stop until something moves.

To save time the renderer reads the probes at a few **light points** of the picture and spreads the result. Textures, normals and direct shadows keep every pixel. `pipeline.lightPoints()` tells whether the last view did so. Set `fx.lightPoints = engine::gpu::LightPoints::everyPixel;` to compare.

### Follow a moving receiver

Use `q.temporalScale = gpu::TemporalScale::native;` before creating the grid pipeline above and set `view.sampling = engine::render::Sampling::temporal;`. Keep `fx.indirect = 1`. Walk past a lit object, stop and check its contact shadow. [67% and 50%](lighting-motion.md) work too. Recreate the pipeline with `TemporalScale::off` to restore the stock filter.

A cut resets view history. Leave indirect light off if contact flashes.

### Check the energy

Hold exposure constant. Compare strength 1 with 0. In a room lit only by a panel, the ceiling beside it should darken. A metallic surface has no diffuse return. Use [reflections](reflections.md) for a glossy image.

### Keep a supplied panel list

Older games may use `Pipeline::setIndirectSurfaces` for a few hand-authored rectangles. The panels replace the sun gather with one diffuse bounce. Only those rectangles can reflect, emit or block this light. If a mesh moves or disappears, the game must update the list.

**To migrate**, make sure the visible meshes include the emitters and blockers. Remove `setIndirectSurfaces` calls, `Quality::indirectSurfaces` and `engine_stage_indirect_light`. Restore your material programs and follow [the scene setup](#in-your-own-loop). Compare the same camera at fixed exposure.

Light from a supplied list can [jump at a contact](progress.md#bound-indirect-light-work) while the camera turns.

### Try it in District

Run `./dev district` with `DISTRICT=manual,dusk,lamp`, then `DISTRICT=manual,dusk,bounce`. On Windows set `$env:DISTRICT` and use `.\dev.cmd district`. For `./dev district --web` append `?district=manual,dusk,bounce` to the player address. Walk toward the screen. The second run lights the street and the crowd below the same amber lamp. [District](../examples/district/main.cpp) shares the position, axes and radiance between the visible lamp and the lighting calculation. The game leaves both options off by default.

### Supply the surfaces

Stage `engine_stage_pipeline(game)`, `engine_stage_photometric(game)` and `engine_stage_indirect_light(game)`. For a glossy street also stage `engine_stage_reflections(game)`, reserve `Quality::screenReflections` and set `Effects::reflections` to 1. Add `engine_stage_ambient_occlusion(game)` and [ambient occlusion](ambient-occlusion.md) for contact shade.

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

In a loop keep the Pipeline. Call `setIndirectSurfaces` between draws when the **complete list** changes. It copies at most 32 entries. A list change marks every view's light history dirty. For continuous edits use `Effects::continuousLighting` and signal discontinuities with `ViewInput::cut`. For temporal targets use `renderTo` for every view and finish with one `present`. A direct window draw restarts the other views.

| Input | Meaning |
|---|---|
| `IndirectSurface::center` | World position in metres. Keep components within ±1,000,000 and use a nearby origin to preserve small gaps. |
| `u` and `v` | Perpendicular vectors from the centre to two edge midpoints. Each length is 0.001 to 10,000 m. Their cross product points toward the side that reflects and emits. Both sides block. |
| `albedo` and `emission` | Diffuse linear RGB reflectance in [0, 1] and outgoing RGB radiance in the scene's units, 0 to 10¹² per channel. Both default to black for a divider. Remove the metallic fraction from the supplied reflectance. |
| `Effects::indirect` | Nonnegative strength, default 1. |
| `Effects::bounceRadius` | Nonnegative metres, default 1.5. Full return to 80% of the radius, then smooth falloff to zero. Set the radius larger than the lamp height. |
| `Effects::indirectGrid` | 1–8 cells per axis, default 4. District uses 2 for fast and 4 for fine. Try 8 for one or two nearby reflectors if the list fits. The game owns these tiers. `Effects::samples` still controls the stock sun gather. |

Use `setIndirectSurfaces({})` to empty the list. An empty list, zero radius or zero strength contributes no dynamic return. To restore the stock sun gather create a Pipeline with `Quality::indirectSurfaces = false`. See the [compatibility table](game-api.md#which-features-work-together) for settings refused at construction. Light edits never recompile shaders.

## Cost

The grid reservation adds 4 MiB for surface data, 12 MiB for triangle trees and 16 MiB for probes beside the light list. `pipeline.diffuseBytes()` reports the renderer’s allocation and peak acceleration payload without driver overhead. See the [timing procedure](../examples/kit-check/README.md#time-the-room). Prepare the pipeline during loading, especially in Chromium. Light points add 6.5 bytes per pixel, 13.5 MB at 1920 × 1080.

On a MacBook Air, probes [do not hold 60 frames a second](progress.md#time-indirect-light-on-a-macbook-air) at Medium or High. [Colour history](lighting-motion.md#cost) costs extra. Check [room and level costs](progress.md#indirect-light-at-level-scale) and [panel measurements](engineering/measurements.md#indirect-light-68).

### Cost and limits

Keep `indirectGrid² × source rectangles × all rectangles ≤ 256` per active draw. Count every panel with albedo or emission as a source, even in darkness. Include black dividers in the last count. At grid 4, four sources alone fit, or one source with 15 dividers.

## Limits

**Probes alone miss small contact.** A ball or a table leg casts no soft shadow, because the probes stand 0.75 m apart. Turn on [traced contact shadows](ambient-occlusion.md#contact-shadows-for-probes) to add them, and [body shade](body-shade.md) for characters. A change of light takes up to half a second to settle. Probes see the 128 nearest draws, and an animated character in its rest pose.

**Some draws read the probes at every pixel**, with the same light at a higher cost: blended surfaces, mirrored views and some cut-outs. So does a whole view with layer inspection, `Effects::jointFiltering` or, on Direct3D 12, no shadow pages. Light points soften narrow corners.

Keep `Quality::tracing` at `Tracing::raster`. Choose the grid or supplied panels for one Pipeline. Both replace the sun gather. Ambient light and probes remain additive. Exclude dynamic light from the bake. Enhanced falls back to shared visibility if inline queries, complete uploads or memory are unavailable.

Moving contact shadows can flash. The grid can miss thin blockers or distant lamps. Secondary light uses material factors and can miss the detail of a texture, cutout or animated surface. Use finite transforms with perpendicular axes and nonzero scale. See [how the grid and panels work](engineering/how-it-works.md#indirect-lighting).

## When it fails

- **Light crosses a wall.** Probes need walls of 10 cm. Check openings, all dividers and any baked or ambient contribution.
- **Light vanishes or flashes.** Check `diffuseLimited()` and the nearest lights. Compare with strength zero. Use direct light and [baked probes](local-probes.md) if necessary.
- **The panel work limit throws.** Reduce the grid or register a smaller group with all its blockers. Never drop a required divider. Set strength or radius to zero to disable the return.
- **A grid program is missing.** Stage the grid last and rebuild both players. After an incomplete upload, recreate the Pipeline before retrying enhanced visibility.

[Compiled example](../examples/light-room/main.cpp) · [How this was measured](../examples/kit-check/README.md#automatic-diffuse-light) · [Contact comparisons](progress.md#measure-temporal-detail)
