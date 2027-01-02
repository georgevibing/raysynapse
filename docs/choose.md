# Choose your features

Medium and High already give you sun cascades, [contact shadows](contact-shadows.md), automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR. Low uses one sun map, fixed exposure and no bloom. All tiers keep temporal sampling and rebuild fine detail from earlier frames. Medium draws the scene at 67% of each side and Low at 50%. Thin detail can still flash.

## Change one setting

In your game, edit `raster.hpp` and CMakeLists.txt. Save, rebuild with `./dev check --all --json` and choose High on the quality menu or press F8 on Windows. The last row of `levels` is High: `{2048, .06f, true, 4, 1024, 80, 0, .01f, true, {}, History::automatic, true, 320, true}`. The `.06f` is the strength of bloom from 0 to 1. Keep the closing brace of the surrounding array. For your own loop, `q` is `raysynapse::gpu::Quality` before construction and `fx` is `raysynapse::gpu::Effects` passed to draw. Stage the Pipeline and photometric programs first. Use one view with a stable ID for temporal effects.

### [Fog](fog.md)

**Fog is off** because beams broaden during a pan. In `raster.hpp` change the `0` before `.01f` in the High row of `levels` to `8`. Use `16` for cheaper, wider cells. The `.01f` is extinction per metre. The starter stages `raysynapse_stage_fog(game)`. In your loop set `q.fogTile = 8;` before creating the Pipeline and `fx.fog.extinction = .01f;` each frame. Zero extinction removes the fog. Restore a zero tile on every tier to release the reservation on rebuild.

### [Fire and smoke](volumes.md)

**Fire is off** until you reserve room for it, because each fire takes graphics memory. In `CMakeLists.txt` add `raysynapse_stage_volumes(game)` after `raysynapse_stage_fog(game)`. In `prepared()` of `raster.hpp` add `q.volumes = 4;` for up to four fires at once. In your loop set the same field before creating the Pipeline. Then call `pipeline->setVolumes` once a frame, after `setLights` and before `draw`. An empty list puts every fire out at once. Remove the field to give the memory back.

### [Ambient occlusion](ambient-occlusion.md)

**Ambient occlusion is off** to keep the frame short on small machines. In `raster.hpp` change the empty `{}` in the High row to `{.enabled = true, .quality = raysynapse::gpu::OcclusionQuality::high}`. Add `raysynapse_stage_ambient_occlusion(game)` to CMakeLists.txt. Append `OCCLUSION` inside all three `raysynapse_stage_material(...)` calls, keeping `VERTEX` on wobble. In your loop set `q.ambientOcclusion = true;` and `fx.ambientOcclusion = {.enabled = true, .quality = raysynapse::gpu::OcclusionQuality::high};`. Clear the enabled flag to stop. Remove the reservation on every tier to reclaim memory.

### [Shade under characters](body-shade.md)

**Body shade is off by default** because it costs time for every character near the camera. Nothing in `raster.hpp` or CMakeLists.txt changes. In `main.cpp` of the [starter](../examples/starter/README.md), add `(void)world->stage.fitBodyShade(world->models.front().model);` at the end of the constructor and of `reload`. In `draw`, after `stage.sync`, add `pipeline->setBodyShade(world->stage.bodyShade(shot.eye));`. Remove that line to stop.

### [Sharpening](finish.md#sharpen-the-picture)

**Sharpening is off by default** because it also raises grain. In `raster.hpp`, after the line that starts with `fx.finish =` in `frame`, add `fx.finish.sharpen = .5f;`. The starter already sets `q.outputPass = true;`. No shader needs staging. Set it to zero to stop.

### [Outlines](outlines.md)

**Outlines are off by default** because each outlined object is drawn once more. In `raster.hpp`, after `q.outputPass = true;` in `quality`, add `q.outlineSamples = 4;`. After the line that starts with `fx.finish =` in `frame`, add `fx.outlines[0] = {.hiddenLine = {1, .5f, .1f, 1}, .hiddenFill = {1, .5f, .1f, .35f}};`. Add `raysynapse_stage_outlines(game)` to CMakeLists.txt. In `main.cpp`, at the end of the constructor and of `reload`, add `(void)world->stage.outline(world->models.front().object, 1);`. Walk behind something: the player's shape shows through it. Call `outline` with 0 to stop.

### [Shapes and words in the world](debug-draw.md)

**Debug shapes are off by default** because a finished game rarely needs them. In `raster.hpp`, after `q.outputPass = true;` in `quality`, add `q.debugDraw = true;`. Add `raysynapse_stage_debug_draw(game)` to CMakeLists.txt. In `main.cpp`, include `<raysynapse/render/debug-draw.hpp>` and add the member `raysynapse::render::DebugDraw draws;` to the game. At the start of `update` add `draws.frame(seconds);` and `draws.sphere(position, 2);`. In `draw`, after the line that starts with `auto effects =`, add `effects.debugDraw = &draws;`. A ball of lines follows the player.

### [The profiler](profiler.md)

**The profiler is off by default** because a finished game does not need it. Turn on [debug shapes](debug-draw.md#turn-it-on) in `raster.hpp` and CMakeLists.txt first, because the panel is drawn with them. In `main.cpp`, include `<raysynapse/render/profile-panel.hpp>` and add the members `raysynapse::render::Profiler profiler;` and `raysynapse::render::ProfilePanel panel;` to the game. At the end of the constructor add `profiler.start();`. At the start of `update` add `profiler.frame();`. In `draw`, before `effects.debugDraw = &draws;`, add `panel.draw(draws, profiler);`.

### [The console](console.md)

**The console is off by default** because players do not need it. Turn on [debug shapes](debug-draw.md#turn-it-on) in `raster.hpp` and CMakeLists.txt first, because the console is drawn with them. Then `main.cpp` needs a `Console`, its panel and a `Log`, as [this guide](console.md#turn-it-on) shows.

### [Roofs that open](cutaways.md)

**Holes are off by default** because only you know what may open. In `raster.hpp`, after the line that starts with `fx.finish =` in `frame`, add `fx.cutaways[0] = {.position = player + glm::vec3(0, 1, 0), .radius = 2};`. In `main.cpp`, at the end of the constructor and of `reload`, add `for (const auto i : world->level->having("pushable")) (void)world->stage.cutaway(world->level->object(i), true);`. Walk past a crate until it stands between the player and the camera: it opens. In a level of your own, give each roof and wall a custom property such as `opens` in Blender and use that name.

### [Screen-space reflections](reflections.md)

**Screen-space reflections are on at High** when the scene has a material under the `.5f` roughness cutoff or one with a roughness map. Low and Medium skip the extra surface draw. To turn them off, write `false` after `.01f` in the High row of `raster.hpp`. For a wet yard, lower Paving to `.3f`. Keep `raysynapse_stage_reflections(game)` in CMakeLists.txt. In your loop set `q.screenReflections = true;` and `fx.reflections = 1;`. Keep glass and occlusion enabled. Zero strength restores the baked reflection.

### [Indirect light](indirect-light.md)

**Bounce light is on at Medium and High.** `bounceLight` in `raster.hpp` turns on probes, which light a whole level. Low leaves it off. Set it to `false` and remove `raysynapse_stage_diffuse_grid` from `CMakeLists.txt` to save graphics memory and part of the download. In the game, look at a shaded wall beside sunlit ground. In your own loop set `q.diffuseGrid = true;` for the Pipeline and `fx.indirect = 1; fx.diffuseLight = raysynapse::gpu::DiffuseLight::probes;` for each draw. Set `fx.indirect = 0;` to compare.

### [Virtual geometry](virtual-geometry.md)

**Virtual geometry is on by default.** The next build gives each model with 10,000 triangles or more the pieces it needs, and plants from 1,000. Put a detailed model in `models/` and walk around it. To compare, change `set(GAME_VIRTUAL_GEOMETRY ON)` to `OFF` in CMakeLists.txt and detail levels draw everything. In your own loop `q.virtualGeometry = 0;` does the same.

### [Hidden objects](culling.md)

**Hidden objects are skipped on every tier with shadow pages, Medium and High in the starter.** A game does nothing for it. To compare, add `q.occlusionCulling = false;` before `return q;` at the end of the first `quality` in `raster.hpp`. In your own loop set `q.shadowPages = 4;` for the Pipeline and leave `q.occlusionCulling` alone.

### [Glass, cloth and metal](surfaces.md)

**Glass, sheen, anisotropy and clear coat follow the model** on every tier. In `raster.hpp` leave `switchQuality = false`. Load a GLB with one of them. Keep `raysynapse_stage_lobes(game)` in CMake. In your loop set `q.lobes = true;`. For a plain draw set `fx.disableLobes = true;`. A [reflective floor](reflections.md) can share the glass build. Compare with `fx.reflections = 0;` to isolate the reflected highlight.

### [Skin](skin.md)

**Skin is a material choice.** Set `lobes.scatter` on the material of a face. Medium and High then spread its light in the picture and Low softens the edge of its shadow. In `raster.hpp` leave `q.scatterBlur = scatter;` in `prepared` and keep `raysynapse_stage_scatter(game)` in CMakeLists.txt. In your loop set `q.lobes = q.scatterBlur = true;`. Compare with `fx.scatterBlur = false;`.

### [Eyes](eyes.md)

**An eye is a material choice.** Set `lobes.iris` on the material of an eyeball and it draws with a cornea on every tier. In `raster.hpp` leave `q.lobes = lobes;` in `prepared` and keep `raysynapse_stage_lobes(game)` in CMakeLists.txt. In your loop set `q.lobes = true;`. Compare with `fx.disableLobes = true;`, which draws the eye as painted.

### [Hair](hair.md)

**Hair is a material choice.** Set `lobes.hair` on the material of the hair and it draws with strands that let light through on every tier. In `raster.hpp` leave `q.lobes = lobes;` in `prepared` and keep `raysynapse_stage_lobes(game)` in CMakeLists.txt. In your loop set `q.lobes = true;`. Compare with `fx.disableLobes = true;`, which draws a brushed surface.

### [Moving a surface](shaders.md)

**Vertex motion is a material choice.** The starter already sets `q.shaders = looks::shaders;` in `raster.hpp`. No tier or Effects switch controls it. Stage `raysynapse_stage_material(game NAME wobble SOURCE shaders/wobble.slang VERTEX)` and select wobble with 3. Use 1 to restore the ordinary material. In your loop supply the same shader list and a matching material shader index and displacement bound. Motion cannot be inferred safely because an understated bound clips the moving silhouette.

### [Painted pictures](painted-pictures.md)

**Painted pictures are off** until you say how large they are. In `prepared()` of `raster.hpp` add `q.hostPictures = {{.width = 1024, .height = 1024}};` after `q.shaders = looks::shaders;`. In your loop set the same field before creating the Pipeline. Then call `pipeline->paint` with the part that changed, between two frames. Remove the field to give the memory back.

### [Terrain layers](terrain.md)

**Terrain is game content.** A new game's level has no heightfield. Supply your own samples to `TerrainModel` and call `update` before synchronising Stage. No tier or Effects switch creates geometry. For layers reserve `raysynapse::gpu::terrainLayersShader` in `q.shaders` in `raster.hpp`, stage `raysynapse_stage_terrain_layers(game)` and call `pipeline.setTerrainLayers(groundMaterial, layers, terrain);`. A single ground material needs none of these. Steep slopes stretch planar textures.

### More samples and alternate profiles

**Rebuilt detail is on at every level.** `steps` in `host/resolution.hpp` holds the size of the scene: `Scale::native` at High, `Scale::percent67` at Medium and `Scale::percent50` at Low. Each row of `raster.hpp` names the history, `History::output` at Low and Medium and `History::automatic` at High. To turn rebuilding off for a preset, write `Scale::off` in all of its `steps`.

The [starter check](../examples/starter/README.md#check-the-combined-effects) shows how to combine a 67% scene with ambient occlusion, screen reflections and fog. In the captured state, `rendering.temporal` reports `supersampled` when the larger history fits or `shared` when only output-sized history fits.

The starter leaves `inline constexpr bool switchQuality = false;` in `raster.hpp`. Set it to `true` and press Enter to compare 1× at 512 with 4× at 2048. In a separate loop set `q.alternateRaster = raysynapse::gpu::RasterProfile{4, 2048};` at creation and call `pipeline.selectRaster({4, 2048});`. There is no Effects field. Four samples consume more memory and can flash at a temporal edge. Key 4 separately toggles the older local bloom comparison with `fx.finish.coverageBloom = true; fx.guardHistory = true;`. It does not repair thin-line flashes. For a dedicated four-sample build set `q.sceneSamples = 4;` before creating a photometric Pipeline.

### One profile without material hooks

For options that exclude `alternateRaster` or custom shaders, leave `switchQuality = false`. In `raster.hpp` replace `q.shaders = looks::shaders;` in `prepared` with `q.shaders.clear();`. Remove the `choose` calls for keys 2 and 3 from `main.cpp` and use plain surfaces. Keep `raysynapse_stage_pipeline(game)` and `raysynapse_stage_photometric(game)`. All tiers then share one raster profile. Restore the original lines to return to the starter. For a caller with a fixed configuration, omit `q.alternateRaster` and `q.shaders` at creation.

### [Baked static light](baked-light.md)

**Baked light is off by default** because the renderer cannot invent the values. In CMake, call `raysynapse_stage_baked_light(game)` after the last camera, material and lobe call. In `raster.hpp` add `q.bakedLight = true;` after `q.shaders = looks::shaders;` in `prepared`. Set `bounceLight` to `false` there and remove `raysynapse_stage_diffuse_grid` from CMakeLists.txt, because a pipeline takes one of the two. Fill `Scene::baked` before you create the pipeline. Remove both to return to live light alone.

### Baked probes

**Local probes are off** because a baked reflection stays put when a door moves. There is no tier entry. In `raster.hpp` give `quality` your baked atlas in place of `sky` with `q.environment = &light.atlas;` and in `frame` set `fx.probes = light.probes;` using the room data below. The same fields apply in a custom loop. Keep `raysynapse_stage_photometric(game)`. Clear the probes with `fx.probes = {};` when you leave the room.

### [A picture as the sky](sky.md)

**A sky picture is off** because it is your content. Add `raysynapse_stage_sky(game)` to CMakeLists.txt. In `raster.hpp` include `raysynapse/materials/sky.hpp`, add `inline raysynapse::materials::SkyPicture picture;` above `quality` and write `if (picture.levels) q.sky = &picture;` after `q.shaders = looks::shaders;` in `prepared`. Fill `picture` as shown below. Leave it empty to return to one colour.

### [A sky with weather](open-sky.md)

**The open sky is off** because it replaces the sun and the sky light of your level. Add `raysynapse_stage_open_sky(game)` to CMakeLists.txt. In `raster.hpp` add `q.openSky = true;` after `q.shaders = looks::shaders;` in `prepared`. In `effects` add `fx.openSky.tier = raysynapse::render::SkyTier::low;` before `return fx;`, or `medium` or `high` for a faster card. Set the tier to `off` to return to your own light.

### [Rain, snow and wet ground](rain-and-snow.md)

**Weather is off** because rain needs a sky, a sun and a clock that fit it. Add `raysynapse_stage_weather(game)` to CMakeLists.txt. In `raster.hpp` include `raysynapse/render/weather-sky.hpp` and add `q.weather = true;` after `q.shaders = looks::shaders;` in `prepared`. In `effects` add `fx.weather.precipitation = 10;`, `fx.groundWater.wetness = 1;` and `fx.openSky = raysynapse::render::weatherSky(fx.openSky, fx.weather, fx.groundWater);` before `return fx;`. The last one closes the clouds of an [open sky](open-sky.md) over the rain. Set `fx.weather.seconds` to your game time each frame, or the drops hang still. Take the two numbers away for a dry day.

### Atmospheric sky

**A planetary sky is off** because an eye outside its shell or a wrong sea level places the horizon incorrectly. There is no tier entry in `raster.hpp`. Supply a baked Atlas and set `q.atmosphere = &atlas;` in `prepared` and `fx.seaLevel = 0; fx.atmosphereSteps = 24;` in `frame` for a world with sea level at zero metres. Use the same fields in a perspective loop. Stage `raysynapse_stage_atmosphere(game)`. Use the [single profile instructions](choose.md#one-profile-without-material-hooks) and plain materials. Omit fog and reflections. Rain and snow need separate scene data.

### GPU skinning

**CPU skinning is the default** because a missing palette or an incomplete deformation tail gives the wrong pose. A tier edit in `raster.hpp` cannot build a skeleton. In `prepared`, after supplying the setup below, set `q.skinning = &skinning;` and in CMake add `raysynapse_stage_skinning(game)`. In your loop keep the setup alive, set `scene.poser = &skinning;` and update its palettes before drawing. There is no Effects switch. Remove both pointers to return to CPU poses. Do not combine with compute bend or explicit triangle order.

### Page filtering

**The starter uses soft pages.** Hard edges and remaining receiver specks make the other filters a choice for your scene. In `raster.hpp` add `q.pageFilter = raysynapse::gpu::PageFilter::compact;` in `prepared` before returning q. Add `raysynapse_stage_page_filters(game)`. In your loop reserve pages with `q.shadowPages = 4;` before creating the Pipeline. There is no Effects selector. Use `raysynapse::gpu::PageFilter::soft` to restore the default. Keep the compact filter separate from lobes, occlusion, reflections, atmosphere and directional refinement.

### Material map replacements

**Live map overrides are off** because the starter needs scene edits and the renderer refuses overrides on that path. There is no tier entry in `raster.hpp`. Enable `RAYSYNAPSE_MATERIAL_MAPS` at build time and set `q.materialMaps = true;` in `prepared`. Use `pipeline.setMaterialMaps(maps);` with your own fixed scene. There is no Effects field. Keep `raysynapse_stage_photometric(game)`, use [one profile](choose.md#one-profile-without-material-hooks) and omit render targets and lobes. Use ordinary imports for a game that edits its scene.

### Streaming

**Mesh streaming needs your content.** A missing resident version can leave a hole during a swap. No `raster.hpp` tier, Quality or Effects field or extra shader starts the stream. In your scene code use `raysynapse::render::MeshStream stream(scene, {.capacity = 8, .triangles = 12});` for the small example below, then `stream.flush(budget)` before drawing. Use the same calls in a custom loop. Keep the old mesh until the replacement is ready.

### Particles

**Particles need your emitter.** An unbounded burst can hide the scene and miss the frame deadline. No `raster.hpp` tier, Quality or Effects field or extra shader creates geometry. Start with `raysynapse::render::fx::EmitterSpec sparks; sparks.emitRate = 24;` in your scene code for 24 particles per second. Use the same setup and bounded update below in either loop. Omit the emitter to turn it off.

### Timing and inspection

**Timing and inspection are off** because a blocking readback can hitch and diagnostic channels replace the normal picture. There is no tier entry in `raster.hpp`. With `RAYSYNAPSE_STUDIO_BENCHMARK` defined consistently in the host and device, set `q.benchmark = true;` in `prepared` and read `pipeline.benchmarkSample()` when ready. There is no Effects field for timing. To count overdraw use `q.layerInspection = true;` and `fx.finish.layer = raysynapse::gpu::PictureLayer::overdraw;` in a raster host with [one profile](choose.md#one-profile-without-material-hooks). [See the layers of a picture](picture-layers.md) has the others.

### Other raster settings

**Additional views, explicit ordering and depth options need a host decision.** A second view sharing history leaves trails and a wrong draw order changes transparency. In `raster.hpp` use [one profile](choose.md#one-profile-without-material-hooks) for `pipeline.setTargets(targets);` and use distinct view IDs. For CPU-visible geometry call `pipeline.setTriangleOrder(limits);` before drawing. Neither has a tier or Effects selector. Reverse only scene depth with `q.reversedDepth = true;` in `prepared`. Leave shadow space alone. Set `fx.samples = 16;` in `frame` for a 16-sample sun gather. Changing the count costs work and can change noise. Leave `fx.packedMotion` unset for inferred motion or set `fx.packedMotion = true;` only for a matching packed tail. Wrong data smears moving edges. These calls are the same in your own loop. Keep the stock pipeline shaders.

**Experimental choices** need separate builds. In `prepared` use `q.sceneSamples = 4; q.sampleCutouts = true;` and `raysynapse_stage_photometric_cutouts(game)` to test foliage edges, or `q.sceneSamples = 4; q.separateCoverage = true;` for ordered transparency. Thin edges can still flash. For integrated lighting try `q.jointFiltering = true;` with `fx.jointFiltering = true; fx.filterNormals = true;` and `raysynapse_stage_joint_filtering(game)`. Filtering can lose surface detail. For bend motion use `q.computeBend = true;` with `raysynapse_stage_bend(game)`, the bend field and the packed tail. Incorrect bounds clip the silhouette. Use a single profile without material hooks for these experiments. For a separate Windows ray host use `q.tracing = raysynapse::gpu::Tracing::required; fx.traceLocalShadows = true;`. Missing device support stops that path. Browser games keep raster shadows.

## Cost

Histories, reflection images and shadow pages follow the chosen tier. Fog, occlusion and glass reserve theirs on every tier, so an effect at High can keep memory allocated on Low. Read [measurements and restrictions](features.md) before combining settings.

## Limits

Glass cannot share a Pipeline with screen reflections or indirect panels. To combine reflections with ambient occlusion, stage both effects and include `OCCLUSION` as above. Fog and indirect panels need separate pipelines. Keep the optional Enter switch off when trying any of these. An exception names conflicting settings. Remove one reservation from every tier, rebuild and retry. A missing program during startup names the shader to stage. See [the full compatibility table](game-api.md#which-features-work-together).

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](progress.md#check-each-contribution-in-a-pair)
