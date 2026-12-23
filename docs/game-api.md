# Choose a rendering path

**Additional views, explicit ordering and depth options need a host decision.** A second view sharing history leaves trails and a wrong draw order changes transparency. In `raster.hpp` use [one profile](choose.md#one-profile-without-material-hooks) for `pipeline.setTargets(targets);` and use distinct view IDs. For CPU-visible geometry call `pipeline.setTriangleOrder(limits);` before drawing. Neither has a tier or Effects selector. Reverse only scene depth with `q.reversedDepth = true;` in `prepared`. Leave shadow space alone. Set `fx.samples = 16;` in `frame` for a 16-sample sun gather. Changing the count costs work and can change noise. Leave `fx.packedMotion` unset for inferred motion or set `fx.packedMotion = true;` only for a matching packed tail. Wrong data smears moving edges. These calls are the same in your own loop. Keep the stock pipeline shaders.

**Experimental choices** need separate builds. In `prepared` use `q.sceneSamples = 4; q.sampleCutouts = true;` and `engine_stage_photometric_cutouts(game)` to test foliage edges, or `q.sceneSamples = 4; q.separateCoverage = true;` for ordered transparency. Thin edges can still flash. For integrated lighting try `q.jointFiltering = true;` with `fx.jointFiltering = true; fx.filterNormals = true;` and `engine_stage_joint_filtering(game)`. Filtering can lose surface detail. For bend motion use `q.computeBend = true;` with `engine_stage_bend(game)`, the bend field and the packed tail. Incorrect bounds clip the silhouette. Use a single profile without material hooks for these experiments. For a separate Windows ray host use `q.tracing = engine::gpu::Tracing::required; fx.traceLocalShadows = true;`. Missing device support stops that path. Browser games keep raster shadows.

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR.

Want to play something first? [Create a game](../examples/starter/README.md) and open [main.cpp](../examples/starter/template/main.cpp). Want to draw in a game you already own? Start with [CMake](build.md#integrate-with-cmake) and pick the draw call that fits your loop. A game can use either graphics backend without changing its scene code.

## Which draw call should I use?

- **A lit 3D game with moving characters.** Start with [Stage](stage.md) and [`gpu::Pipeline::draw`](../engine/device/pipeline.hpp). Supply the camera view, lights, effects and Stage policy. The pipeline prepares and draws the frame.
- **Your own pixel shader or simulation.** Use [custom pixels and fields](fields.md) on the same Pipeline. Pass `Effects::resolve` to `draw` for a pixel shader, or supply a `FieldFrame` to `drawField` to update and display GPU state. With a custom policy, pass the field as the last argument to `draw`.
- **A forward renderer with your own draw policy.** Call [`gpu::Device::render`](../engine/device/device.hpp) with a prepared draw packet. You control preparation and submission.
- **Your own passes or a CPU test.** Call [`render::Renderer<>::prepare`](../engine/render/README.md) with a scene and a view. Inspect draw lists or send them to your own encoder. No window or GPU required.

The names above live under `engine`. Stage manages models and copies. It works with a Pipeline and does no rendering on its own. You can also give a fixed scene directly to a Pipeline. See [all CMake targets](../engine/README.md#choose-modules).

## How do I change the world?

- **Make a mesh.** [MeshBuilder](meshes.md) accepts [primitives](primitives.md), [paths](paths.md) or indexed triangles. Add a material, place a mesh, then call `finish()`. [Pocket Cosmos](drawing.md) shares one geometry across 144 marks.
- **Bring a character from Blender.** Put the GLB in the starter’s `models/` directory and bind its actions in [game.json](../examples/starter/template/game.json). For your own importer use the [model compiler](../engine/animation/README.md#import-a-model-for-play). Check the [clip and material report](engineering/import-report.md) before relying on a particular texture or animation.
- **Lay out a level in Blender.** Save a `.glb` into the starter's `levels/` and name it under `"level"` in `game.json`. Linked duplicates load once and draw as copies. Lights, cameras and custom properties such as the player's start come with it, and a save updates the running game. See [Build a level in Blender](levels.md). Outside the starter, [engine/stage/level.hpp](../engine/stage/level.hpp) puts the level file on your own Stage.
- **Spawn and remove objects during play.** Use [Stage](stage.md). Load a model once, keep its handle, and spawn a copy for each placement. Tint the object for a single hit flash. Editing the model’s material affects all of its copies.
- **Lay out ground.** Give [heightfield terrain](terrain.md) your heights and an optional weight map. It draws chunks whose detail follows the camera, answers height and ray queries and takes edits during play. [Hills](../examples/hills/README.md) walks the robot over it.
- **Reuse known slots or stream into a fixed budget.** Use [game::World](gameplay.md) for a prebuilt pool with CPU picking. Use [MeshStream](streaming.md) for a bounded set of replaceable geometry pages. [Tidal Relay](../examples/orbit/README.md) uses both. Pick one owner for each scene’s geometry and revisions.

## What happens every frame?

Follow the [working starter loop](../examples/starter/template/main.cpp) for the full setup.

1. Apply input and simulation. Move the character or start a clip, or set the parameters of its [animation graph](animation-graph.md#the-frame-with-stage) and apply its pose. Pass elapsed **seconds** to playback. A teleport should reset motion for that object.
2. Update the world once. For Stage, check [the result of `stage.update(seconds)`](stage-recovery.md), then call `stage.sync(pipeline)` before drawing. Stage animation supplies the previous-position layout. Leave `effects.packedMotion` unset to infer it. For a pool, call `world.update()`, then refit a stale picker. For raw scene nodes, call `scene.updateWorld()` after changing local transforms.
3. Build the [camera](cameras.md) and view for the actual render size. Vertical field of view is in radians. A positive `Perspective::orthoHeight` selects a parallel lens. Use the same camera for picks and projected labels.
4. Draw each view of the same pose. For a single view pass `stage.policy()` to `draw`. For [several views](display.md), call `renderTo` for each target, then `present` once. Each view needs its own history. Keep pose data unchanged through presentation.

**Lifetimes.** Keep the scene or Stage alive and at the same address for as long as its rendering objects use it. Treat `prepare` results as borrowed until the next preparation on that renderer. Keep handles instead of pointers into growing arrays. Reacquire borrowed material views after edits. Use handles only on the owner that issued them.

## Which features work together

For an already prepared `Quality::lobes` pipeline (`pipeline.hasLobes()`), set `effects.disableLobes = true` to use plain stock materials and their solid shadows without copying the scene. The allocation remains. Reset history at the switch. On an unprepared pipeline leave the flag false. The starter applies this on Low.?

| If you need | Choose | Watch for |
|---|---|---|
| Keep thin geometry visible | [Mesh widths](meshes.md#keep-a-wire-visible) on both players | Set `Scene::thin` before construction. Fixed opaque geometry, photometric raster, no atmosphere, alternate raster or compute bend. Rigid single-joint parts can supply their posed tangent frames. With reconstruction both players composite strips at output size. With one sample, mixed or posed rods use the opaque pass (`solidFallback`). Fully marked rigid rods select one foreground weight (`radialCoverage`). A width stream with only fallback draws takes `stock` at output size at 67%. Continuous lighting uses one weight instead of `splitCoverage`. Mixed draws use separate index ranges. Texture edits can keep the stream and refresh shadow caches. Rebuild for geometry edits. |
| Reconstruct a view at native, 67% or 50% | [Temporal resolve](lighting-motion.md) on both players | Select `Quality::temporalScale` with photometric raster and temporal sampling. Read `Pipeline::temporalState()` after drawing. `shared` uses output-sized history. `supersampled` adds a grid twice as wide and tall. With `TemporalHistory::surface` its `coverage` reports `estimated` or `samples` during a static hold, `none` during motion or on fallback. Mirrors work at both history sizes. A moving camera or a glass lobe keeps `coverage` at `none`. Use `Quality::temporalHistory = TemporalHistory::output` to limit memory. Single sampling stays full size. The raster depth and motion contract excludes tracing. |
| HDR and temporal resolve | Photometric raster in [Pipeline](../engine/device/README.md) | Set `Quality::photometric` and stage the photometric shaders in addition to the base shaders. The default is off. |
| Shade the camera image or draw persistent simulation data | [Custom pixels and fields](fields.md) with `Quality::resolve` or `Quality::field` | Choose one program at construction. Use the primary perspective view, photometric raster and 1× or 4× samples. Keep atmosphere, alternate raster, output pass and temporal scaling off. A custom resolve needs opaque or cutout geometry. For the ordinary image disable the resolve or omit the field inputs. |
| Changing the scene while playing | [Stage and Pipeline edits](stage.md) | Use raster, CPU or GPU skinning and fixed map bindings. Updating authored model data differs from live texture overrides. |
| A monitor or split view | [Photometric display targets](display.md) | Share one pose, CPU or GPU, with fixed maps. Prepared raster profile switching requires direct rendering. |
| Changing coverage and shadow resolution | [Prepared raster profiles](engineering/quality-plan.md#change-coverage-during-gameplay) | Prepare a supported pair during setup. Check the return value before changing the settings menu. Both profiles can use the same `Quality::shadowPages` pool. Pass the count and distance to `selectRaster` to change cascades with the profile. |
| Sun shadows over a whole level | [Sun cascades](sun-shadows.md) in shadow pages | Photometric raster only. Works with Stage and edits, CPU and GPU skinning, surface shaders, render targets, 4× samples and local pages in the same pool. `sunDistance` refuses `refineDirectional`, and `Effects::extendSunReceivers` refuses directional pages. A still view keeps its cascades when the pool has `cascades` pages per view. An animated caster redraws the cascades it reaches every frame. |
| Ground from a grid of heights | [Heightfield terrain](terrain.md) in a Scene or on a Stage | Works with the sun map, sun cascades, shadow pages from local lights, 4× samples, render targets, local lights and Stage, on D3D12 and WebGPU. Sun cascades work on terrain. Under a low sun, kit check finds 1 of 27,933 deep-lit pixels dark, down from 63 before 20 December 2026; a few specks can remain on steep curved ground ([parked](roadmap.md#parked-issues)). Placed by `Heights::origin`: a moved, rotated or scaled terrain throws in `update` and `sync`. The material must be opaque and single-sided; a blended or double-sided one throws naming the material. One scene per `Terrain`. Layer weights reach a [surface shader](shaders.md) through the vertex colour, so blended layers need the photometric Pipeline. |
| [Textured terrain layers](terrain.md#layers) (`terrain_layers` in `Quality::shaders`) | Photometric raster Pipeline, 1× and 4×, sun map, shadow pages and cascades, render targets, Stage, GPU skinning, automatic exposure and pyramid bloom as used by Hills, D3D12 and WebGPU | With ray tracing, `computeBend`, `materialMaps`, `alternateRaster` (the starter's optional Enter switch) or `atmosphere` the Pipeline is refused at construction naming them. With ambient occlusion, layered ground gets no contact shade; stock-material terrain does; terrain still occludes other objects. At most four materials with layers. Maps of one kind must match in size, mip count and format; UASTC needs `ENGINE_BASIS_TRANSCODER`, and no UASTC layer has been drawn in a check. Layers do not change depth. `Effects::filterNormals` does not average sun highlights within a pixel on layers, as for any host shader. `Material::lobes` on a layer is refused naming the layer and the field; lobes on the terrain material itself are not drawn, as on any host shader. Lobed meshes on the terrain, and glass in front of it, draw as elsewhere with `Quality::lobes`. |
| Terrain with ray tracing, `Quality::computeBend` or `Quality::materialMaps` | Refused | Terrain chunks change through scene edits, which these settings refuse. `TerrainScene::sync` and `render::checkTerrainDevice(pipeline)` throw naming `Tracing::raster`, `Quality::computeBend` and `Quality::materialMaps` before anything is sent. |
| Terrain on the forward `gpu::Device` | Refused | The Device has no `edit` and would keep its first chunks. `TerrainScene::sync` does not compile for it (`render::TerrainDevice`). Draw terrain with the Pipeline. |
| A level from Blender | [Level files](levels.md) on a Stage with the photometric Pipeline | Point and spot lights go to `Pipeline::setLights`, which needs `Quality::photometric`, up to 4096 of them. They cast shadows only with `Quality::shadowPages`, and the starter gives its pages to the sun. Skinned meshes are refused at import. Animated nodes stand still. Mirrored placements need no extra model and keep their normal maps (the ray-traced path was not checked with them). No colliders and no loading by distance. Checked in the starter on D3D12 and WebGPU. |
| GPU visibility | [Direct forward culling](culling.md) | Pipeline and offscreen views take direct packets. Check the actual path and fallback counters. |
| A character driven by game values | [Animation graph](animation-graph.md) with `Player::drive` | Works with Stage on CPU and GPU skinning, attachments and packed motion. The base layer takes no mask, additive blend or weight: these throw and name the layer. `Animator::bind` refuses a graph of another rig. |
| Glass, cloth and brushed metal | [Material lobes](meshes.md#glass-cloth-and-brushed-metal) with `Quality::lobes` in a photometric Pipeline | Stage `engine_stage_lobes`. Raster only: `Tracing::automatic` or `required` throws naming both. Works with 1× and 4× samples, blended and alpha-cutout lobed materials, shadow pages and sun cascades, render targets, the output pass with automatic exposure, HDR output (compared at headroom 1 only, paper white equal to peak; larger headroom not compared) and the bloom pyramid, resizes, host surface shaders, CPU and GPU skinning (a Stage with `Skin::gpu` and `Quality::skinning`, glass and sheen on the posed character and beside it), [textured terrain layers](terrain.md#layers) in the same pass (either draw order), [volumetric fog](fog.md) and `Lighting::fogDensity`, which glass passes once: the fog in front of a pane is not added twice. Fog with lobes was checked at 1× and 4× with the sun map and cascades and at 1× with a point light's shadow pages. Throws naming `Quality::lobes` and the other option with `atmosphere`, `sampleCutouts`, `directionalRefinement`, `jointFiltering`, `differentialMotion`, `separateCoverage`, `alternateRaster`, a compact or hard `pageFilter`, `materialMaps` and `computeBend`. With `Quality::ambientOcclusion` lobed surfaces are not occluded; stock surfaces in the same frame are. Takes one of the 16 host shader slots. A host shader on a lobed material, including one that moves vertices, draws without the lobes and casts its full moved shadow. A lobed caster casts no shadow when `1 − transmission × (1 − metallic)` is below 0.5 and a full one otherwise: no partial or coloured shadows. On WebGPU the lobed pass needs 3 bind groups. With shadow pages it uses 14 sampled textures for packed maps or 16 for independent maps, and 4 storage buffers. Without pages subtract one texture and one buffer. Ambient occlusion adds a storage buffer. Creation checks the larger layout so edits can switch to independent maps. These are counted from its bind group layouts, and a device below any of the three limits is refused naming `Quality::lobes`. The forward Device throws naming the material and the `MaterialLobes` field for transmission, `ior`, sheen, specular or a lobe map. |
| Surfaces that move vertices | [`materialVertex` in a surface shader](shaders.md#move-the-surface) | Photometric raster Pipeline only, with CPU or GPU skinning, 1 or 4 samples, display targets, the sun map, shadow pages and sun cascades. Declare the reach in `Material::displacement`, in mesh units. While it moves, the shadow pages its padded bounds touch redraw every frame. `Quality::computeBend` with a moving shader throws and names both. The forward `Device` draws the rest shape. Picking uses the rest shape. |
| Haze, mist and light shafts | [Volumetric fog](fog.md) in a photometric Pipeline | Set `Quality::fogTile` and stage `engine_stage_fog`. Photometric raster only. Checked on both backends with 1 or 4 samples, the sun map, shadow pages and cascades, local lights and `Lighting::point` with their shadow pages, render targets including a resized one, orthographic cameras, the bloom pyramid's off path and lobed glass and cloth (`Quality::lobes`: 1× and 4× with the sun map and cascades, 1× with a point light's shadow pages). Not run with fog: HDR output, and casters moved by a vertex function or skinning. `fogTile` with `Quality::atmosphere`, `alternateRaster`, `sampleCutouts`, `jointFiltering` or `differentialMotion` throws naming both, as does `Effects::fog` with `Lighting::fogDensity` or without `fogTile`. |
| Glossy floors and wet streets that reflect the scene | [Screen reflections](reflections.md) in a photometric Pipeline | Set `Quality::screenReflections` and stage `engine_stage_reflections`. Read `reflectionState()` after each successful view. Works with one or four samples, material and vertex programs, page filters, cutouts, joint filtering, differential motion, directional refinement, cascades and display targets. Supply `Quality::reflectionPlanes` to reserve a mirrored view of a glossy rectangle. Automatic selection reports `planar` and the chosen index. `movingMirror` signals a matched grid for moving solids. At native with one sample and no lobes or marked widths, a view using planes reports `stock` temporal resolve. `glassFallback` keeps probe or sky light on reconstructed panes. Check `roughFallback` for a fade to the local probe or sky on broad footprints. Low, an empty plane list or a view over budget uses `screen`. Curved surfaces can lose moving objects off screen. An empty screen sample uses the local box then the sky. The atmosphere and second raster profile remain incompatible. [Measurements and limits](progress.md#keep-the-lamp-in-the-floor). |
| Glossy reflections and ambient occlusion together | Stage [reflections](reflections.md) and [occlusion](ambient-occlusion.md) | Reserve `Quality::screenReflections` and `Quality::ambientOcclusion` at construction. The combined camera program shades the environment with occlusion before it blends in screen hits. Both effects can run on a scaled temporal view. |
| Glossy reflections and glass, cloth or brushed metal together | [Material lobes](meshes.md#glass-cloth-and-brushed-metal) with `Quality::screenReflections` | Stage both features. The front layer reflects at its own depth. The glass samples the opaque scene underneath. The transmitted and reflected light can change together. Supplied diffuse panels can stay on. |
| Automatic exposure or an HDR display | [Exposure](exposure.md) and [HDR output](hdr-display.md) in a photometric Pipeline | Set `Quality::outputPass` and stage `engine_stage_output`. Photometric raster only: `Tracing::automatic` or `Tracing::required` throws naming both. `Effects::measurement` throws with either. Render targets stay SDR. |
| [Indirect light from the scene](indirect-light.md#light-a-small-scene) | Photometric raster with `Quality::diffuseGrid`, `engine_stage_diffuse_grid` last and `Effects::diffuseLight`. The [kit](../examples/kit-check/README.md#raster-options) pairs it separately with fog, AO, reflections, glass, cloth, brushed metal, surface and vertex programs, terrain, cascades and GPU poses. | Keep `Quality::indirectSurfaces` off and `Quality::tracing` at raster. Shared and automatic use software visibility on both players. Only enhanced requests DXR 1.1 on Windows. The fallback is shared. Up to 128 nearby draws contribute. Read `diffuseLight()` and `diffuseLimited()` after each view. [Contact and coverage limits](indirect-light.md#limits) apply. |
| [Indirect light](indirect-light.md#keep-a-supplied-panel-list) from supplied walls and emitters | Photometric raster, `Quality::indirectSurfaces` and `engine_stage_indirect_light`. Sun map or soft pages, 1× or 4×, skinned receivers and render targets. Pair with ambient occlusion or [screen-space reflections](reflections.md). Stage both features on the same target | Refuses `Quality::diffuseGrid`, non-photometric, automatic or required tracing, atmosphere, differential motion, sample cutouts, joint filtering, directional refinement and compact or hard page filters. Supply blockers too. Empty removes the dynamic return. |
| `Quality::indirectSurfaces` with other raster settings or fog | Refused by name | Construction rejects `Quality::alternateRaster`, `Quality::separateCoverage`, `Quality::materialMaps` (live replacement), `Quality::computeBend` and `Quality::fogTile` (volumetric fog). A draw rejects positive `Lighting::fogDensity` (simple fog). Disable the conflicting setting or use the stock gather. |
| [Indirect light work limit](indirect-light.md#cost-and-limits) | `Effects::indirectGrid`² × reflecting or emitting rectangles × all rectangles ≤ 256 per active draw | Before the cap, 32 panels cost 9.71 / **38.4** / 154.8 ms at grids 2 / 4 / 8 (RTX 4090 D3D12 camera, 1672 × 941, 1×). The default grid 4 target stays **2.0 ms**. All three lists now throw naming `Effects::indirectGrid`. Reduce the grid or list. |
| Bounce, sky shade and lamp shadows worked out ahead of time | [Baked static light](baked-light.md) in a photometric Pipeline | Set `Quality::bakedLight` and stage `engine_stage_baked_light` last. Photometric raster only. Checked on both backends with 1 and 4 samples, the sun map, shadow pages, occlusion, fog, atmosphere, a mirrored floor, surface and vertex programs, thin meshes, GPU skinning and edits. Lobed materials ignore `DrawStyle::baked` |
| Dark contact and corners from sky and bounce light | [Ambient occlusion](ambient-occlusion.md) in a photometric Pipeline | Set `Quality::ambientOcclusion` and stage `engine_stage_ambient_occlusion`, with `OCCLUSION` on each `engine_stage_material`. Photometric raster only. Ray tracing, `alternateRaster`, `differentialMotion`, `jointFiltering`, `materialMaps` (live map replacement with `setMaterialMaps`; imported albedo, normal and ORM maps work), `sampleCutouts`, `separateCoverage`, `directionalRefinement` and the compact or hard page filters throw naming both settings. Works with 4× samples, orthographic views, the atmosphere, sun cascades, volumetric fog, material lobes (lobed surfaces are not occluded; stock surfaces beside them are), heightfield terrain (layered ground gets no contact shade; stock-material terrain does; terrain still occludes other objects), render targets, surface shaders that move vertices, `computeBend`, cutouts and CPU or GPU skinning. The [paired checks](../examples/kit-check/README.md#raster-options) cover scene bounce with occlusion. Room probes and HDR output with occlusion still need hardware checks. The starter and District leave it off for its cost. `Pipeline::lightPoints().occlusion` tells whether a view drew it at light points. [Other views](ambient-occlusion.md#limits) are one frame late and a moving occluder leaves a trail there (parked). |
| Soft shade under characters | [Body shade](body-shade.md) in a photometric Pipeline | Call `Pipeline::setBodyShade` each frame. No setting to reserve and nothing to stage. Checked on both backends with shadow pages, 4× samples, baked light, an environment, ambient occlusion, fog and a mirrored floor. Lamps with a shadow of their own keep it. Fog stays as it is. |
| Bloom on moving lights | [`BloomFilter::pyramid`](finish.md#bloom-pyramid) in a photometric Pipeline with the output pass | Set `Quality::bloomPyramid` and `Quality::outputPass`, and stage `engine_stage_bloom`. Throws naming both: the pyramid without `Quality::bloomPyramid`, `Quality::bloomPyramid` without `Quality::outputPass`, the pyramid with `Finish::coverageBloom` or with `Effects::measurement` while `bloom > 0`. Lights smaller than a pixel still pulse: use the filtered emitter. |
| Local ray shadows | Photometric `Quality::tracing = Tracing::automatic` and `Effects::traceLocalShadows = true` | [Windows DXR](../engine/device/README.md) or 48 raster pages of 256² for the built-in point and first seven local lights. Later lights stay unshadowed on fallback. Leave differential motion off and the manual pool empty. Read `shadowTechnique()` for the selected path. Keep `Tracing::required` for a hard failure on unsupported hardware. |
| Compressed and universal textures | [`--textures compressed`](../engine/assets/README.md#compressed-textures-for-every-webgpu-device) with `ENGINE_BASIS_TRANSCODER` | Works on initial scene upload, `Pipeline::edit`/Stage load, `stage.retexture`, `MeshStream` map batches (when `Limits::{bc7,astc,etc2,uastc}` opt in), `setMaterialMaps`/`cacheMaterialMaps`, and HUD sprites sampling resolved scene textures on both D3D12 and WebGPU (HUD sprites still reject HDR `rgba16f` and unresolved `uastc` naming the format and `"HUD sprite"`). `Stage` and `setMaterialMaps` charge resolved GPU bytes (4× stored size on uncompressed fallback) against their budgets. ETC2-only devices fall back to uncompressed RGBA8 for universal UASTC textures because 4 bpp ETC2 misses mip-1+ quality gates; `TextureStats::fallbackReason` reports `"ETC2 RGBA8 falls below quality bar on mipmaps; using uncompressed RGBA8"`. Transcoding runs synchronously on upload (~16.8 ms first-use init, then ~11.3 ms/MP BC7, 5.2 ms/MP ASTC, 6.6 ms/MP RGBA8 on multi-mode UASTC) unless pre-transcoded off-thread with `gpu::prepareSceneTextures` (native threads only unless browser builds use `-pthread`). Builds with `ENGINE_BASIS_TRANSCODER=OFF` reject `uastc`/`uastcsrgb` naming the format and option. |

[Signal Crossing](../examples/stage-check/README.md#signal-crossing) exercises both rows together. Switch size using preallocated targets. For a single view, see [automatic resolution and touch](reach.md). Compare [coverage bloom and history rejection](lighting-motion.md) with key 4 in a new starter.

Validate combinations early in a small scene. A working example for each feature separately does not establish that they can share one frame.

### Choose your features

Build a photometric `Quality` before creating the pipeline. Request `sunCascades = 3` and `sunDistance = 40` for three depth pages out to 40 metres. A zero pool size then reserves exactly three pages. Set `shadowPages` yourself to share capacity with local shadows or more cascades. A bare pool still supports `setShadowPages` and `setSunCascades`. The first draw without either fit prints a warning and uses the sun map.

For example, reserving both `Quality::atmosphere` and `Quality::screenReflections` throws `std::invalid_argument` at setup naming both. Turn off one reservation before retrying. Check frame and view choices before submitting them. For Stage animation, let the renderer infer `Effects::packedMotion` from the producer of previous positions. Raw dynamic vertices alone cannot identify that convention. `Effects::jointFiltering` requests normal filtering when the pipeline has reserved `Quality::jointFiltering`. An explicit `false` overrides either inference.

### Prepared tier costs

The [starter](../examples/starter/template/raster.hpp) draws the yard with one scene sample per pixel. Low uses a player-centred map. Medium and High fit three and four cascades, meter exposure, run pyramid bloom and [rebuild fine detail](lighting-motion.md). High also draws [reflections](reflections.md) on glossy surfaces. [District](../examples/district/main.cpp) draws a second camera into a monitor and fits three cascades per view. Its Low draws two thirds of each main dimension and enlarges it. Medium and High draw every pixel and rebuild fine detail. High adds pyramid bloom. Both games leave the experimental fog and contact shade passes off.

The programs of every tier are ready at startup. Only the chosen tier's views, histories, reflection images and shadow pages are in memory. This table gives `Pipeline::rasterStorage().total()` in MB in a browser window of 1920 × 1080 at pixel ratio 1, where Low draws 1280 × 720.

| Game | Low | Medium | High |
|---|---:|---:|---:|
| Starter | 38.7 | 129.8 | 290.3 |
| District | 85.1 | 228.4 | 369.4 |

High takes the larger history where it fits, 165.9 MB for a view of 1920 × 1080. The smaller one takes 33.2 MB. To give the difference back, write `History::output` in the High row. The bytes cover the depth, colour and motion attachments, histories, reflection images, sun maps, page arrays and extra targets. They exclude driver padding, display buffers, temporary effect storage and scene data.

GPU time depends on the card. On a [MacBook Air with an Apple M5](progress.md#rebuild-detail-by-default-on-a-macbook-air) Medium holds 60 frames a second in both games and High does not. The table below is from one shared RTX 4090, before Medium and High rebuilt detail and before High reflected. Order in each timing cell is Low / Medium / High at the given **fixed window extent**. Reflections [add](progress.md#reflect-glossy-surfaces-at-high) about 0.2 ms on D3D12.

| Game | Window | D3D12 ms | Chromium WebGPU ms |
|---|---|---|---|
| Starter | 1672 × 941 | 0.234 / 0.388 / 0.396 | 0.322 / 1.116 / 0.983 |
| Starter | 1920 × 1080 | 0.263 / 0.429 / 0.431 | 0.565 / 1.060 / 0.947 |
| District | 1672 × 941 | 1.350 / 1.365 / 1.586 | 1.617 / 1.619 / 1.812 |
| District | 1920 × 1080 | 1.397 / 1.405 / 1.682 | 1.485 / 1.929 / 2.255 |

See the [replay](../examples/starter/README.md#replay-tier-changes). These are upper medians of the last 100 of 120 scripted frames per setting. Native uses serialized GPU timestamps. The browser sums queue timestamp intervals around each submission. The crowd, animation and shared load vary during the turn. Use a serial comparison before pricing a feature from a difference between rows.

### Raster option reference

This table covers photometric raster. Ray tracing and non-photometric paths are outside its scope. The constructor checks reservations, each draw checks the effective `Effects` after inference, and calls such as `setTargets` check their own requirements before changing the pipeline. A dash means no direct exclusion in the matrix. Check the dependencies in the middle column and the view, resource and sampling limits above. The page filter row concerns compact and hard filtering. The terrain row refers to the built-in layered shader. Refresh this table with `node tools/raster-options.mjs --write`.

<!-- raster-options -->
| Option or call | Use | Direct exclusions |
|---|---|---|
| `Quality::shadowResolution` | Map side, 32 to 8192 | — |
| `Quality::tracing` | Only raster covered | `Quality::temporalScale`, `Quality::resolve`, `Quality::field`, `Quality::diffuseGrid`, `Quality::bakedLight`, `Quality::sky` |
| `Quality::computeBend` | Supply the bend field and packed motion | `Quality::indirectSurfaces`, `Pipeline::setTerrainLayers`, `Quality::alternateRaster`, `Pipeline::setTargets`, `Pipeline::setTriangleOrder`, `Pipeline::edit`, `Quality::skinning`, `Quality::lobes` |
| `Quality::sceneSamples` | One or four samples | — |
| `Quality::photometric` | Required for this table | — |
| `Quality::reversedDepth` | Perspective depth | — |
| `Quality::shadowPages` | Select pages explicitly or fit sun cascades | `Quality::differentialMotion`, `Quality::jointFiltering` |
| `Quality::pageSize` | Pixels per page | — |
| `Quality::environment` | Borrow a validated baked atlas | — |
| `Quality::sky` | Requires `Quality::environment` and `Quality::photometric`. Bake the light from the same picture. Use a photometric raster camera | `Quality::atmosphere`, `Quality::tracing`, `Quality::alternateRaster` |
| `Quality::atmosphere` | Use a perspective camera in the shell | `Quality::resolve`, `Quality::field`, `Quality::indirectSurfaces`, `Pipeline::setTerrainLayers`, `Quality::alternateRaster`, `Quality::fogTile`, `Quality::sky`, `Quality::screenReflections`, `Quality::differentialMotion`, `Quality::jointFiltering`, `Quality::pageFilter`, `Quality::shaders`, `Effects::recenter`, `Quality::lobes` |
| `Quality::benchmark` | Benchmark builds only | — |
| `Quality::sampleCutouts` | Requires `Quality::sceneSamples`. Use four scene samples | `Quality::bakedLight`, `Quality::indirectSurfaces`, `Quality::alternateRaster`, `Quality::ambientOcclusion`, `Quality::fogTile`, `Quality::differentialMotion`, `Quality::pageFilter`, `Quality::shaders`, `Quality::lobes` |
| `Quality::directionalRefinement` | Requires `Quality::shadowPages`. Reserve a page pool | `Quality::bakedLight`, `Quality::indirectSurfaces`, `Quality::ambientOcclusion`, `Quality::differentialMotion`, `Quality::pageFilter`, `Quality::shaders`, `Quality::lobes` |
| `Quality::pageFilter` | Requires `Quality::shadowPages`. Reserve a page pool or use the soft filter | `Quality::indirectSurfaces`, `Quality::ambientOcclusion`, `Quality::atmosphere`, `Quality::sampleCutouts`, `Quality::directionalRefinement`, `Quality::lobes` |
| `Quality::jointFiltering` | Reserve the integrated shader | `Quality::bakedLight`, `Quality::indirectSurfaces`, `Quality::alternateRaster`, `Quality::ambientOcclusion`, `Quality::fogTile`, `Quality::differentialMotion`, `Quality::shadowPages`, `Quality::atmosphere`, `Quality::shaders`, `Quality::lobes` |
| `Quality::materialMaps` | Requires ENGINE_MATERIAL_MAPS | `Quality::indirectSurfaces`, `Pipeline::setTerrainLayers`, `Quality::alternateRaster`, `Quality::ambientOcclusion`, `Pipeline::setTargets`, `Pipeline::edit`, `Quality::lobes` |
| `Quality::differentialMotion` | Use the photometric map pass | `Quality::bakedLight`, `Quality::indirectSurfaces`, `Quality::alternateRaster`, `Quality::ambientOcclusion`, `Quality::fogTile`, `Quality::shadowPages`, `Quality::directionalRefinement`, `Quality::atmosphere`, `Quality::sampleCutouts`, `Quality::jointFiltering`, `Quality::shaders`, `Quality::lobes` |
| `Quality::separateCoverage` | Requires `Quality::sceneSamples`. Use four scene samples | `Quality::indirectSurfaces`, `Quality::alternateRaster`, `Quality::ambientOcclusion`, `Quality::layerInspection`, `Quality::shaders`, `Quality::lobes` |
| `Quality::skinning` | Borrow the scene skinning setup | `Pipeline::setTriangleOrder`, `Quality::computeBend` |
| `Quality::layerInspection` | Single-frame raster inspection | `Quality::alternateRaster`, `Quality::separateCoverage` |
| `Quality::shaders` | Stage every named surface | `Quality::atmosphere`, `Quality::sampleCutouts`, `Quality::directionalRefinement`, `Quality::jointFiltering`, `Quality::differentialMotion`, `Quality::separateCoverage` |
| `Quality::fixedMaterials` | For a browser game whose materials keep their shader, blend and doubleSided | — |
| `Quality::alternateRaster` | A distinct prepared window profile | `Quality::resolve`, `Quality::field`, `Quality::indirectSurfaces`, `Pipeline::setTerrainLayers`, `Quality::computeBend`, `Quality::materialMaps`, `Quality::atmosphere`, `Quality::sampleCutouts`, `Quality::jointFiltering`, `Quality::differentialMotion`, `Quality::separateCoverage`, `Quality::layerInspection`, `Quality::ambientOcclusion`, `Quality::sky`, `Quality::fogTile`, `Pipeline::setTargets`, `Quality::lobes` |
| `Quality::outputPass` | Reserve display output and exposure | `Quality::resolve`, `Quality::field` |
| `Quality::lobes` | Reserve material lobes and stage the scene copy | `Quality::atmosphere`, `Quality::sampleCutouts`, `Quality::directionalRefinement`, `Quality::jointFiltering`, `Quality::differentialMotion`, `Quality::separateCoverage`, `Quality::alternateRaster`, `Quality::pageFilter`, `Quality::materialMaps`, `Quality::computeBend` |
| `Quality::ambientOcclusion` | Reserve horizons and stage occlusion | `Quality::alternateRaster`, `Quality::differentialMotion`, `Quality::jointFiltering`, `Quality::materialMaps`, `Quality::sampleCutouts`, `Quality::separateCoverage`, `Quality::directionalRefinement`, `Quality::pageFilter` |
| `Quality::fogTile` | Reserve the fog grid | `Quality::indirectSurfaces`, `Quality::atmosphere`, `Quality::alternateRaster`, `Quality::sampleCutouts`, `Quality::jointFiltering`, `Quality::differentialMotion` |
| `Quality::fogSlices` | Depth samples in that grid | — |
| `Quality::bloomPyramid` | Requires `Quality::outputPass`. Stage output before bloom | — |
| `Quality::screenReflections` | Stage the shared reflection pass | `Quality::atmosphere` |
| `Quality::reflectionPlanes` | Requires `Quality::screenReflections`. Enable the shared reflection pass or omit the planes | — |
| `Quality::reflectionTechnique` | Choose automatic or force the shared screen trace | — |
| `Quality::temporalHistory` | Limit opted-in temporal views to output-size history | — |
| `Quality::temporalScale` | Requires `Quality::photometric`. Use a photometric raster camera | `Quality::tracing`, `Quality::resolve`, `Quality::field` |
| `Quality::resolve` | Requires `Quality::photometric`. Stage engine_stage_resolve for the primary view | `Quality::field`, `Quality::tracing`, `Quality::atmosphere`, `Quality::alternateRaster`, `Quality::outputPass`, `Quality::temporalScale`, `Pipeline::setTargets` |
| `Quality::field` | Requires `Quality::photometric`. Stage engine_stage_field or engine_stage_field_graph for the primary view | `Quality::resolve`, `Quality::tracing`, `Quality::atmosphere`, `Quality::alternateRaster`, `Quality::outputPass`, `Quality::temporalScale`, `Pipeline::setTargets` |
| `Quality::diffuseGrid` | Requires `Quality::photometric`. Use a photometric raster camera | `Quality::indirectSurfaces`, `Quality::tracing`, `Quality::bakedLight` |
| `Quality::bakedLight` | Requires `Quality::photometric`. Use a photometric raster camera | `Quality::diffuseGrid`, `Quality::indirectSurfaces`, `Quality::tracing`, `Quality::sampleCutouts`, `Quality::jointFiltering`, `Quality::differentialMotion`, `Quality::directionalRefinement` |
| `Quality::indirectSurfaces` | Register opaque rectangles and stage indirect light | `Quality::diffuseGrid`, `Quality::bakedLight`, `Quality::alternateRaster`, `Quality::separateCoverage`, `Quality::materialMaps`, `Quality::computeBend`, `Quality::fogTile`, `Quality::differentialMotion`, `Quality::sampleCutouts`, `Quality::jointFiltering`, `Quality::directionalRefinement`, `Quality::pageFilter`, `Quality::atmosphere` |
| `Quality::sunCascades` | One to four fitted cascades | — |
| `Quality::sunDistance` | Positive metres with sunCascades | — |
| `Quality::probeEnvironment` | Requires `Quality::environment`. Supply the distant environment or omit the local bake | — |
| `Effects::center` | Focus of the directional map | — |
| `Effects::extent` | Positive extent in metres | — |
| `Effects::bias` | Receiver offset | — |
| `Effects::penumbra` | Directional filter width | — |
| `Effects::indirect` | Diffuse return strength | — |
| `Effects::bounceRadius` | Return radius in metres | — |
| `Effects::feedback` | Temporal view | — |
| `Effects::reflections` | Reflection strength | — |
| `Effects::shadows` | Enable shadowing | — |
| `Effects::samples` | Stock sun gather sample count | — |
| `Effects::packedMotion` | Explicit override or derive from a known packed tail | — |
| `Effects::environmentScale` | Scale baked environment light | — |
| `Effects::measurement` | Use fixed exposure and SDR | `Effects::exposure`, `Effects::recenter` |
| `Effects::channel` | Measurement channel | — |
| `Effects::traceLocalShadows` | Automatic DXR or raster shadow pages on fallback | — |
| `Effects::filterNormals` | Normal-footprint filtering | — |
| `Effects::continuousLighting` | Keep history across smooth edits | — |
| `Effects::seaLevel` | Requires `Quality::atmosphere`. Supply a baked atmosphere or leave seaLevel at zero | — |
| `Effects::atmosphereSteps` | Requires `Quality::atmosphere`. Supply a baked atmosphere or leave atmosphereSteps at 24 | — |
| `Effects::preciseShadowDepth` | Reflective map depth | — |
| `Effects::extendSunReceivers` | Use the directional reflective map | `Pipeline::setSunCascades` |
| `Effects::jointFiltering` | Requires `Quality::jointFiltering` and `Effects::filterNormals`. Reserve the integrated shader. Leave filterNormals unset or set it true | — |
| `Effects::exposedPeak` | Positive photometric peak | — |
| `Effects::finish` | Display finish | — |
| `Effects::recenter` | Temporal view with jitter | `Quality::atmosphere`, `Effects::measurement` |
| `Effects::firstPackedDraw` | Start in the packed dynamic suffix | — |
| `Effects::probes` | Requires `Quality::environment`. Supply a baked environment or clear the probes | — |
| `Effects::guardHistory` | Photometric raster | — |
| `Effects::exposure` | Requires `Quality::outputPass`. Stage output or use manual exposure | `Effects::measurement` |
| `Effects::ambientOcclusion` | Requires `Quality::ambientOcclusion`. Reserve the field or disable occlusion | — |
| `Effects::fog` | Requires `Quality::fogTile`. Reserve the grid or disable fog | — |
| `Effects::screenReflections` | Requires `Quality::screenReflections`. Reserve reflection history or use default settings | — |
| `Effects::disableLobes` | Requires `Quality::lobes`. Leave disableLobes false on a plain pipeline | — |
| `Effects::diffuseLight` | Requires `Quality::diffuseGrid`. Reserve the grid programs and stage engine_stage_diffuse_grid | — |
| `Effects::diffuseSamples` | 4, 8 or 16 area samples per emitter | — |
| `Effects::lightPoints` | Work out probe light and occlusion at every pixel, to compare | — |
| `Effects::indirectGrid` | One to eight cells per dimension | — |
| `Effects::resolve` | Requires `Quality::resolve`. Reserve a resolve program or leave it disabled | — |
| `Pipeline::setTerrainLayers` | Name terrain_layers in Quality::shaders | `Quality::computeBend`, `Quality::materialMaps`, `Quality::alternateRaster`, `Quality::atmosphere` |
| `Pipeline::setSunCascades` | Requires `Quality::shadowPages`. Reserve a page pool at construction | `Effects::extendSunReceivers` |
| `Pipeline::setShadowPages` | Requires `Quality::shadowPages`. Reserve a page pool at construction | — |
| `Pipeline::setTargets` | Fixed maps, no compute bend | `Quality::resolve`, `Quality::field`, `Quality::materialMaps`, `Quality::computeBend`, `Quality::alternateRaster` |
| `Pipeline::setIndirectSurfaces` | Requires `Quality::indirectSurfaces`. Reserve the indirect pass at construction | — |
| `Pipeline::setLights` | Supply validated local lights | — |
| `Pipeline::setBodyShade` | Supply capsules around characters on a photometric camera | — |
| `Pipeline::setOutput` | HDR requires outputPass | — |
| `Pipeline::setTriangleOrder` | CPU-visible geometry | `Quality::skinning`, `Quality::computeBend` |
| `Pipeline::edit` | No live material maps | `Quality::materialMaps`, `Quality::computeBend` |
| `Pipeline::setMaterialMaps` | Requires `Quality::materialMaps`. Reserve live material maps at construction | — |
| `Pipeline::selectRaster` | Preallocate alternateRaster | — |
| `Pipeline::selectViews` | Prepare temporalScale or screenReflections | — |
<!-- /raster-options -->

## What can I add later?

| Game need | Entry points |
|---|---|
| Material variations and world lighting | [Surface shaders](shaders.md), [PBR libraries](../engine/materials/README.md), [room probes](local-probes.md), [screen-space reflections](reflections.md), [local lights](many-lights.md) |
| Animation and contacts | [Animation graph](animation-graph.md), [clips and blends](playback.md), [attachments and picking](gameplay.md), [deformation uploads](skin-ranges.md), [device skinning](skinning.md) |
| Animation and contacts | [Clips and blends](playback.md), [attachments and picking](gameplay.md), [deformation uploads](skin-ranges.md), [device skinning](skinning.md) |
| Sun shadows out to a distance | [Sun cascades](sun-shadows.md) |
| Impacts and atmosphere | [Decals](fx.md), [bursts](fx-runtime.md), [trails](trails.md), [weather](weather.md), [volumetric fog](fog.md), [volume transport](medium.md) |
| UI and cameras | [HUD text](text.md), [lenses](game-optics.md), [camera takes](optics.md), [automatic exposure](exposure.md), [HDR displays](hdr-display.md) |
| Coloured bounce and emissive panels | [Indirect light](indirect-light.md) |
| Grounded characters and corners | [Ambient occlusion](ambient-occlusion.md) |
| Larger scenes | [Loading](loading.md), [detail levels](lod.md), [local coordinates and residency](../engine/world/README.md) |
| A frame that costs too much | [Draw counts](frame-stats.md), [game timings](../examples/game/measure/README.md), [qualification](qualification.md) |

Use [Night Shift](night-shift.md) to study a first-person camera and an animated character in a lit room. Use [Tidal Relay](../examples/orbit/README.md) to study a top-down game that replaces geometry during play. The [roadmap](roadmap.md#building-a-game) records which uses are limited and which tests are still open.
