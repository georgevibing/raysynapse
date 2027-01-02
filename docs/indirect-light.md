# Indirect light

A lit red wall can tint a white floor even off screen. Light bounces from your materials and geometry. Leave doorways open in wall meshes.

## Turn it on

**Bounce light is on at Medium and High.** `bounceLight` in `raster.hpp` turns on probes, which light a whole level. Low leaves it off. Set it to `false` and remove `raysynapse_stage_diffuse_grid` from `CMakeLists.txt` to save graphics memory and part of the download. In the game, look at a shaded wall beside sunlit ground. In your own loop set `q.diffuseGrid = true;` for the Pipeline and `fx.indirect = 1; fx.diffuseLight = raysynapse::gpu::DiffuseLight::probes;` for each draw. Set `fx.indirect = 0;` to compare.

### Light a small scene

Run the [light room](../examples/light-room/README.md#run), turn bloom off with **Enter**, then switch between **1** and **2**. Look for light on the ceiling beside the panel and colour on the floor near the walls. Slide the short block with **Space**, move the light with **4**, change camera with **C** and add the walking character with **5**.

[![The white sphere picks up red and green light from the walls and casts a soft shadow on the floor](indirect-room.png)](../examples/light-room/README.md)

*Windows player at 1920 × 1080, High, experimental shared visibility. The panel is the only light. Bloom is off.*

[Replay a sun turn in Intel Sponza](../examples/sponza-gi/README.md#replay-a-light-change). A sharp turn refreshes half the field for 16 draws. A still camera can refresh the view ahead first. [Check flicker at rest](../examples/sponza-gi/README.md#check-a-stationary-camera).

### In your own loop

Link `RaySynapse::device`. Stage the pipeline and photometric programs, then optional materials, pages and effects. Stage the grid last to build camera variants.

```cmake
raysynapse_stage_pipeline(game)
raysynapse_stage_photometric(game)
# Stage any optional camera and material programs here.
raysynapse_stage_diffuse_grid(game)
```

Create one [Pipeline](../raysynapse/device/README.md#lighting-and-quality) with the reservation. The [day and night recipe](recipes/day-and-night.md) shows it in the starter.

```cpp
namespace gpu = raysynapse::gpu;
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

Read these values after each draw. `technique` is the active `gpu::DiffuseTechnique`. A true `limited` means that some geometry, lighting or detail was simplified to fit, or that a mesh is deformed.

| `gpu::DiffuseLight` request | What the player uses |
|---|---|
| `off` | Default. The previous sun gather can still run. Set `fx.indirect = 0` for a comparison without either return. |
| `probes` | `probes` by default, or [hardware tracing](#try-hardware-tracing-for-probes) on supported devices. Start here for a level with streets, rooms and moving characters. Nearby probes sit 0.75 m apart and collect bounce and [sky light](progress.md#keep-the-sky-out-of-closed-rooms). [Bounce range](progress.md#estimate-the-distance-to-reflected-light) and [nearby blockers](progress.md#keep-reflections-behind-folds). |
| `shared` | `surface` on both players. Finer contact in one small room. Start there for a repeatable comparison. |
| `automatic` | Also `surface` on both players. It keeps Windows and WebGPU on the same path. |
| `low` | `surface` with a coarser grid, two area samples and eight visibility rays per cell. |
| `enhanced` | Explicit experimental request for `rayTraced` on Windows with DXR 1.1. WebGPU, unsupported configurations and a graphics card without memory for the rays use `surface`. |

Use `fx.diffuseSamples` of 4, 8 or 16. Start with 8. Low and probes use fixed counts.

### Light a level with probes

Restage [`diffuse-snapshot` and `diffuse-field` together](progress.md#reuse-geometry-when-a-probe-step-rounds-away). Set `fx.diffuseLight = raysynapse::gpu::DiffuseLight::probes;` and `fx.indirect = 1;`. In [District](../examples/district/README.md) set `DISTRICT=probes` for warm light across the street.

In the [light room](../examples/light-room/README.md) press **6** twice for probes and **Space** to slide the block. Watch the wall. A covered probe can move outside the box and retrace its rays. Press **6** again for [traced contact](ambient-occlusion.md#contact-shadows-for-probes).

[Check sky leaks](../examples/sponza-gi/README.md#look-under-the-arcade) beneath [small skylights](progress.md#check-the-support-for-a-small-skylight). [Disagreement limits spill](progress.md#blend-sky-under-small-openings). [Brightness steps](progress.md#keep-the-ceiling-shadow-steady) remain. [Test sky history](../examples/sponza-gi/README.md#check-the-sky-above-the-arch). Views share unbaked probes for `Lighting::ambient` and environment light. Updates pause after 400 idle frames. [Long jumps](progress.md#keep-light-in-its-own-room) can dim until probes refill.

**Light points** share probes across nearby pixels. Everything else keeps full resolution. `pipeline.lightPoints()` reports the path, in a browser once its program has compiled. Set `fx.lightPoints = raysynapse::gpu::LightPoints::everyPixel;` to compare.

### Try hardware tracing for probes

Rebuild and restage the grid shaders. Press **Left Shift + 6** in the [light room](../examples/light-room/README.md#compare-probe-tracing).

```cpp
fx.diffuseLight = gpu::DiffuseLight::probes;
fx.probeTracing = gpu::ProbeTracing::preferHardware;
fx.indirect = 1;
pipeline.draw(view, light, fx);
const bool accelerated = pipeline.diffuseLight() == gpu::DiffuseTechnique::hardwareProbes;
```

| Active technique | What ran |
|---|---|
| `hardwareProbes` | Experimental Windows DXR 1.1. [Check the limits](../raysynapse/device/README.md#hardware-traversal-for-probes) and [time your scene](progress.md#trace-the-probe-field-with-dxr). |
| `probes` | Software on WebGPU, incompatible geometry and unsupported devices. Set `fx.probeTracing = gpu::ProbeTracing::software;` to restore the default. |

[Compare indexed levels in Sponza](../examples/sponza-gi/README.md#compare-hardware-and-software). Recheck the technique when geometry changes.

### Light a place full of detailed models

Import scans and props as they are. The light traces the simplest version of each model that strays at most 9 cm. The [importer](lod.md) makes these versions and a [Stage](stage.md) hands them over. In your own loop they come from `DrawStyle::levels`, `Scene::levels` or `Scene::clusters`. A mesh without simpler versions counts in full, and there is room for about 185,000 triangles. A [streamed](virtual-geometry.md#read-the-detail-while-you-play) model gives what loads with it.

Live light sees 128 draws at once, large ones near the camera first. A lamp whose walls do not fit gives no bounce light. For a hall of props or a camera high above a level set `q.diffuseDraws = 1024;`, up to 2048. `diffuseLimited()` stays false once everything fits.

Leave out what is small and many, such as bolts and cables. Set `style.bounces = false;` in the [draw policy](reflections.md#leave-out-what-never-mirrors). It still receives the light, and neither stops, returns nor gives it.

### Follow a moving receiver

Use `q.temporalScale = gpu::TemporalScale::native;` before creating the grid pipeline above and set `view.sampling = raysynapse::render::Sampling::temporal;`. Keep `fx.indirect = 1`. [67% and 50%](lighting-motion.md) work too.

### Keep a supplied panel list

Older games may use `Pipeline::setIndirectSurfaces` for a few rectangles. They replace the sun gather with one diffuse bounce. Only they can reflect, emit or block this light, and the game must keep the list up to date.

**To migrate**, make sure the visible meshes include the emitters and blockers. Remove `setIndirectSurfaces`, `Quality::indirectSurfaces` and `raysynapse_stage_indirect_light`. Follow [the scene setup](#in-your-own-loop).

Light from a supplied list can [jump at a contact](progress.md#bound-indirect-light-work) while the camera turns.

### Try it in District

Run `./dev district` with `DISTRICT=manual,dusk,lamp`, then `DISTRICT=manual,dusk,bounce`. For `--web` append `?district=manual,dusk,bounce` to the player address. Walk toward the screen. The second run lights the crowd below the amber lamp.

### Supply the surfaces

Stage `raysynapse_stage_pipeline(game)`, `raysynapse_stage_photometric(game)` and `raysynapse_stage_indirect_light(game)`. For a glossy street also stage `raysynapse_stage_reflections(game)`, reserve `Quality::screenReflections` and set `Effects::reflections` to 1. Add `raysynapse_stage_ambient_occlusion(game)` and [ambient occlusion](ambient-occlusion.md) for contact shade.

```cpp
#include <raysynapse/device/pipeline.hpp>
#include <array>

void drawRoom(raysynapse::render::Scene& scene, const raysynapse::gpu::Config& config,
              raysynapse::render::ViewInput view, const raysynapse::gpu::Lighting& light,
              const raysynapse::gpu::IndirectSurface& wall,
              const raysynapse::gpu::IndirectSurface& divider) {
    namespace gpu = raysynapse::gpu;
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

In a loop keep the Pipeline. Call `setIndirectSurfaces` between draws when the **complete list** changes. It copies at most 32 entries and restarts the light history of every view. For steady edits use `Effects::continuousLighting`, and `ViewInput::cut` for jumps.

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

Probes use 16.47 MiB. The grid grows from 64 KiB to 4 MiB, trees from 256 KiB to 12 MiB per 512 draws. Points add 6.5 bytes per pixel. [Warm up](../examples/kit-check/README.md#time-the-room) during loading. Growth can stall Windows. `pipeline.diffuseBytes()` excludes [replacement overlap](progress.md#grow-the-grid-and-mesh-storage-as-needed). After [rapid cuts](progress.md#bring-light-back-after-a-cut), allow two dark draws.

A still scene costs no update once its light has settled. Moving clouds of an [open sky](open-sky.md) keep it busy. On a fast desktop card the grid takes [about a millisecond](progress.md#light-a-level-from-probes) of a frame and the probes two thirds.

On a MacBook Air, probes [hold 60 frames a second](progress.md#time-bounce-light-again-on-a-macbook-air) at Medium and High. [Colour history](lighting-motion.md#cost) costs extra. Check [detailed places](progress.md#light-a-place-full-of-detailed-models), [room and level costs](progress.md#indirect-light-at-level-scale) and [panel measurements](engineering/measurements.md#indirect-light-68).

### Cost and limits

Keep `indirectGrid² × source rectangles × all rectangles ≤ 256` per active draw. Count every panel with albedo or emission as a source, even in darkness. Include black dividers in the last count. At grid 4, four sources alone fit, or one source with 15 dividers.

## Limits

**Probes alone miss small contact.** A ball or a table leg casts no soft shadow. Turn on [traced contact shadows](ambient-occlusion.md#contact-shadows-for-probes) to add them, and [body shade](body-shade.md) for characters. A change of light, or the first clouds, take up to half a second to settle. Probes see `Quality::diffuseDraws` draws, and no animated character.

**Per-pixel reads** cost more for blends, mirrors, some cut-outs, layer inspection, `Effects::jointFiltering` and native builds without shadow pages. Light points [limit backlighting](progress.md#light-both-sides-of-a-sheet) and [check blockers](progress.md#check-a-skylight-from-the-surface) as [sunlight returns](progress.md#renew-a-reflection-after-sunrise). Restage both [depth variants](../raysynapse/device/README.md#lighting-and-quality).

Keep `Quality::tracing` at `Tracing::raster`. Choose the grid or supplied panels for one Pipeline. Both replace the sun gather. Ambient light and probes remain additive. Exclude dynamic light from the bake.

**Only probes carry light of the sky.** The other settings return none of it.

Without `Quality::diffuseGrid`, a dim lamp on a white wall loses some of its bounce under dark clouds.

A metal needs [reflections](reflections.md) instead. Moving contact shadows can flash. The grid can miss thin blockers. Secondary hits use factors or [whole-map averages](../raysynapse/device/README.md#texture-colour-at-indirect-hits) with `quality.diffuseTextureMips = true`. Neither captures cut-outs or local variation. Use finite transforms with perpendicular axes and nonzero scale. See [how the grid and panels work](engineering/how-it-works.md#indirect-lighting).

## When it fails

- **Light crosses a wall.** Probes need walls of 10 cm. If `diffuseLimited()` is true, import the models again so that they have [simpler versions](#light-a-place-full-of-detailed-models). Check openings, all dividers and any baked or ambient contribution.
- **Light vanishes or flashes.** Check `diffuseLimited()` and the nearest lights. Compare with strength zero, or use [baked probes](local-probes.md).
- **The panel work limit throws.** Reduce the grid or register a smaller group with all its blockers. Never drop a required divider. Set strength or radius to zero to disable the return.
- **A `grid-` program is missing.** Stage the grid after the last material and lobe calls and rebuild both players. After an incomplete upload, recreate the Pipeline before retrying enhanced visibility.

[Compiled example](../examples/light-room/main.cpp) · [How this was measured](../examples/kit-check/README.md#automatic-diffuse-light) · [Contact comparisons](progress.md#measure-temporal-detail)
