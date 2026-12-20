# Choose a rendering path

Want to play something first? [Create a game](../examples/starter/README.md) and open [main.cpp](../examples/starter/template/main.cpp). Want to draw in a game you already own? Start with [CMake](build.md#integrate-with-cmake) and pick the draw call that fits your loop. A game can use either graphics backend without changing its scene code.

## Which draw call should I use?

- **A lit 3D game with moving characters.** Start with [Stage](stage.md) and [`gpu::Pipeline::draw`](../engine/device/pipeline.hpp). Supply the camera view, lights, effects and Stage policy. The pipeline prepares and draws the frame.
- **A forward renderer with your own draw policy.** Call [`gpu::Device::render`](../engine/device/device.hpp) with a prepared draw packet. You control preparation and submission.
- **Your own passes or a CPU test.** Call [`render::Renderer<>::prepare`](../engine/render/README.md) with a scene and a view. Inspect draw lists or send them to your own encoder. No window or GPU required.

The names above live under `engine`. Stage manages models and copies. It works with a Pipeline and does no rendering on its own. You can also give a fixed scene directly to a Pipeline. See [all CMake targets](../engine/README.md#choose-modules).

## How do I change the world?

- **Make a mesh.** [MeshBuilder](meshes.md) accepts [primitives](primitives.md), [paths](paths.md) or indexed triangles. Add a material, place a mesh, then call `finish()`. [Pocket Cosmos](drawing.md) shares one geometry across 144 marks.
- **Bring a character from Blender.** Put the GLB in the starter’s `models/` directory and bind its actions in [game.json](../examples/starter/template/game.json). For your own importer use the [model compiler](../engine/animation/README.md#import-a-model-for-play). Check the [clip and material report](import-report.md) before relying on a particular texture or animation.
- **Spawn and remove objects during play.** Use [Stage](stage.md). Load a model once, keep its handle, and spawn a copy for each placement. Tint the object for a single hit flash. Editing the model’s material affects all of its copies.
- **Lay out ground.** Give [heightfield terrain](terrain.md) your heights and an optional weight map. It draws chunks whose detail follows the camera, answers height and ray queries and takes edits during play. [Hills](../examples/hills/README.md) walks the robot over it.
- **Reuse known slots or stream into a fixed budget.** Use [game::World](gameplay.md) for a prebuilt pool with CPU picking. Use [MeshStream](streaming.md) for a bounded set of replaceable geometry pages. [Tidal Relay](../examples/orbit/README.md) uses both. Pick one owner for each scene’s geometry and revisions.

## What happens every frame?

Follow the [working starter loop](../examples/starter/template/main.cpp) for the full setup.

1. Apply input and simulation. Move the character or start a clip, or set the parameters of its [animation graph](animation-graph.md#the-frame-with-stage) and apply its pose. Pass elapsed **seconds** to playback. A teleport should reset motion for that object.
2. Update the world once. For Stage, check [the result of `stage.update(seconds)`](stage-recovery.md), then call `stage.sync(pipeline)` before drawing. For Stage animation set `effects.packedMotion = true` so the shader reads previous positions correctly. For a pool, call `world.update()`, then refit a stale picker. For raw scene nodes, call `scene.updateWorld()` after changing local transforms.
3. Build the [camera](cameras.md) and view for the actual render size. Vertical field of view is in radians. A positive `Perspective::orthoHeight` selects a parallel lens. Use the same camera for picks and projected labels.
4. Draw each view of the same pose. For a single view pass `stage.policy()` to `draw`. For [several views](display.md), call `renderTo` for each target, then `present` once. Each view needs its own history. Keep pose data unchanged through presentation.

**Lifetimes.** Keep the scene or Stage alive and at the same address for as long as its rendering objects use it. Treat `prepare` results as borrowed until the next preparation on that renderer. Keep handles instead of pointers into growing arrays. Reacquire borrowed material views after edits. Use handles only on the owner that issued them.

## Which features work together?

| If you need | Choose | Watch for |
|---|---|---|
| HDR and temporal resolve | Photometric raster in [Pipeline](../engine/device/README.md) | Set `Quality::photometric` and stage the photometric shaders in addition to the base shaders. The default is off. |
| Changing the scene while playing | [Stage and Pipeline edits](stage.md) | Use raster, CPU or GPU skinning and fixed map bindings. Updating authored model data differs from live texture overrides. |
| A monitor or split view | [Photometric display targets](display.md) | Share one pose, CPU or GPU, with fixed maps. Prepared raster profile switching requires direct rendering. |
| Changing coverage and shadow resolution | [Prepared raster profiles](quality-plan.md#change-coverage-during-gameplay) | Prepare a supported pair during setup. Check the return value before changing the settings menu. `Quality::alternateRaster` refuses `Quality::shadowPages`, so it cannot have sun cascades. |
| Sun shadows over a whole level | [Sun cascades](sun-shadows.md) in shadow pages | Photometric raster only. Works with Stage and edits, CPU and GPU skinning, surface shaders, render targets, 4× samples and local pages in the same pool. `sunDistance` refuses `refineDirectional`, and `Effects::extendSunReceivers` refuses directional pages. A still view keeps its cascades when the pool has `cascades` pages per view. An animated caster redraws the cascades it reaches every frame. |
| Ground from a grid of heights | [Heightfield terrain](terrain.md) in a Scene or on a Stage | Works with the sun map, sun cascades, shadow pages from local lights, 4× samples, render targets, local lights and Stage, on D3D12 and WebGPU. Sun cascades work on terrain. Under a low sun, kit check finds 1 of 27,933 deep-lit pixels dark, down from 63 before 20 December 2026; a few specks can remain on steep curved ground ([parked](roadmap.md#parked-issues)). Placed by `Heights::origin`: a moved, rotated or scaled terrain throws in `update` and `sync`. The material must be opaque and single-sided; a blended or double-sided one throws naming the material. One scene per `Terrain`. Layer weights reach a [surface shader](shaders.md) through the vertex colour, so blended layers need the photometric Pipeline. |
| [Textured terrain layers](terrain.md#layers) (`terrain_layers` in `Quality::shaders`) | Photometric raster Pipeline, 1× and 4×, sun map, shadow pages and cascades, render targets, Stage, D3D12 and WebGPU | With ray tracing, `computeBend`, `materialMaps`, `alternateRaster` or `atmosphere` the Pipeline is refused at construction naming them. At most four materials with layers. Maps of one kind must match in size, mip count and format; UASTC needs `ENGINE_BASIS_TRANSCODER`, and no UASTC layer has been drawn in a check. Layers do not change depth. `Effects::filterNormals` does not average sun highlights within a pixel on layers, as for any host shader. |
| Terrain with ray tracing, `Quality::computeBend` or `Quality::materialMaps` | Refused | Terrain chunks change through scene edits, which these settings refuse. `TerrainScene::sync` and `render::checkTerrainDevice(pipeline)` throw naming `Tracing::raster`, `Quality::computeBend` and `Quality::materialMaps` before anything is sent. |
| Terrain on the forward `gpu::Device` | Refused | The Device has no `edit` and would keep its first chunks. `TerrainScene::sync` does not compile for it (`render::TerrainDevice`). Draw terrain with the Pipeline. |
| GPU visibility | [Direct forward culling](culling.md) | Pipeline and offscreen views take direct packets. Check the actual path and fallback counters. |
| A character driven by game values | [Animation graph](animation-graph.md) with `Player::drive` | Works with Stage on CPU and GPU skinning, attachments and packed motion. The base layer takes no mask, additive blend or weight: these throw and name the layer. `Animator::bind` refuses a graph of another rig. |
| Surfaces that move vertices | [`materialVertex` in a surface shader](shaders.md#move-the-surface) | Photometric raster Pipeline only, with CPU or GPU skinning, 1 or 4 samples, display targets, the sun map, shadow pages and sun cascades. Declare the reach in `Material::displacement`, in mesh units. While it moves, the shadow pages its padded bounds touch redraw every frame. `Quality::computeBend` with a moving shader throws and names both. The forward `Device` draws the rest shape. Picking uses the rest shape. |
| Haze, mist and light shafts | [Volumetric fog](fog.md) in a photometric Pipeline | Set `Quality::fogTile` and stage `engine_stage_fog`. Photometric raster only. Checked on both backends with 1 or 4 samples, the sun map, shadow pages and cascades, local lights and `Lighting::point` with their shadow pages, render targets including a resized one, orthographic cameras and the bloom pyramid's off path. Not run with fog: HDR output, and casters moved by a vertex function or skinning. `fogTile` with `Quality::atmosphere`, `alternateRaster`, `sampleCutouts`, `jointFiltering` or `differentialMotion` throws naming both, as does `Effects::fog` with `Lighting::fogDensity` or without `fogTile`. |
| Automatic exposure or an HDR display | [Exposure](exposure.md) and [HDR output](hdr-display.md) in a photometric Pipeline | Set `Quality::outputPass` and stage `engine_stage_output`. Photometric raster only: `Tracing::automatic` or `Tracing::required` throws naming both. `Effects::measurement` throws with either. Render targets stay SDR. |
| Bloom on moving lights | [`BloomFilter::pyramid`](finish.md#bloom-pyramid) in a photometric Pipeline with the output pass | Set `Quality::bloomPyramid` and `Quality::outputPass`, and stage `engine_stage_bloom`. Throws naming both: the pyramid without `Quality::bloomPyramid`, `Quality::bloomPyramid` without `Quality::outputPass`, the pyramid with `Finish::coverageBloom` or with `Effects::measurement` while `bloom > 0`. Lights smaller than a pixel still pulse: use the filtered emitter. |
| Ray queries | [Windows DXR](../engine/device/README.md) | Check `tracing()`. Select raster for a shared Windows and browser baseline. |
| Compressed and universal textures | [`--textures compressed`](../engine/assets/README.md#compressed-textures-for-every-webgpu-device) with `ENGINE_BASIS_TRANSCODER` | Works on initial scene upload, `Pipeline::edit`/Stage load, `stage.retexture`, `MeshStream` map batches (when `Limits::{bc7,astc,etc2,uastc}` opt in), `setMaterialMaps`/`cacheMaterialMaps`, and HUD sprites sampling resolved scene textures on both D3D12 and WebGPU (HUD sprites still reject HDR `rgba16f` and unresolved `uastc` naming the format and `"HUD sprite"`). `Stage` and `setMaterialMaps` charge resolved GPU bytes (4× stored size on uncompressed fallback) against their budgets. ETC2-only devices fall back to uncompressed RGBA8 for universal UASTC textures because 4 bpp ETC2 misses mip-1+ quality gates; `TextureStats::fallbackReason` reports `"ETC2 RGBA8 falls below quality bar on mipmaps; using uncompressed RGBA8"`. Transcoding runs synchronously on upload (~16.8 ms first-use init, then ~11.3 ms/MP BC7, 5.2 ms/MP ASTC, 6.6 ms/MP RGBA8 on multi-mode UASTC) unless pre-transcoded off-thread with `gpu::prepareSceneTextures` (native threads only unless browser builds use `-pthread`). Builds with `ENGINE_BASIS_TRANSCODER=OFF` reject `uastc`/`uastcsrgb` naming the format and option. |

[Signal Crossing](../examples/stage-check/README.md#signal-crossing) exercises both rows together. Switch size using preallocated targets. For a single view, see [automatic resolution and touch](reach.md). Compare [coverage bloom and history rejection](lighting-motion.md) with key 4 in a new starter.

Validate combinations early in a small scene. A working example for each feature separately does not establish that they can share one frame.

## What can I add later?

| Game need | Entry points |
|---|---|
| Material variations and world lighting | [Surface shaders](shaders.md), [PBR libraries](../engine/materials/README.md), [room probes](local-probes.md), [local lights](many-lights.md) |
| Animation and contacts | [Animation graph](animation-graph.md), [clips and blends](playback.md), [attachments and picking](gameplay.md), [deformation uploads](skin-ranges.md), [device skinning](skinning.md) |
| Animation and contacts | [Clips and blends](playback.md), [attachments and picking](gameplay.md), [deformation uploads](skin-ranges.md), [device skinning](skinning.md) |
| Sun shadows out to a distance | [Sun cascades](sun-shadows.md) |
| Impacts and atmosphere | [Decals](fx.md), [bursts](fx-runtime.md), [trails](trails.md), [weather](weather.md), [volumetric fog](fog.md), [volume transport](medium.md) |
| UI and cameras | [HUD text](text.md), [lenses](game-optics.md), [camera takes](optics.md), [automatic exposure](exposure.md), [HDR displays](hdr-display.md) |
| Larger scenes | [Loading](loading.md), [detail levels](lod.md), [local coordinates and residency](../engine/world/README.md) |
| A frame that costs too much | [Draw counts](frame-stats.md), [game timings](../examples/game/measure/README.md), [qualification](qualification.md) |

Use [Night Shift](night-shift.md) to study a first-person camera and an animated character in a lit room. Use [Tidal Relay](../examples/orbit/README.md) to study a top-down game that replaces geometry during play. The [roadmap](roadmap.md#building-a-game) records which uses are limited and which tests are still open.
