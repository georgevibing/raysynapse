# Choose your features

Medium and High already give you sun cascades, automatic exposure, subtle bloom and temporal antialiasing while walking. The player requests HDR output on a capable display and otherwise uses SDR. Low uses one sun map, fixed exposure, plain materials and no bloom. All tiers keep temporal sampling. Thin detail can still flash.

## Change one setting

In your game, edit `raster.hpp` and CMakeLists.txt. Save, rebuild with `./dev check --all --json` and choose High on the quality menu or press F8 on Windows. The last row of `levels` starts as `{2048, .15f, true, 4, 1024, 80, 0, .01f}`. The `.15f` is the local bloom setting. With the default pyramid the player uses `pyramidBloom = .06f` instead. Keep the closing brace of the surrounding array. For your own loop, `q` is `engine::gpu::Quality` before construction and `fx` is `engine::gpu::Effects` passed to draw. Stage the Pipeline and photometric programs first. Use one view with a stable ID for temporal effects.

### [Fog](fog.md)

**Fog is off** because beams broaden during a pan. In `raster.hpp` replace the last High entry in `levels` with `{2048, .15f, true, 4, 1024, 80, 8, .01f}`. Use `16` instead of `8` for cheaper, wider cells. The last number is extinction per metre. The starter stages `engine_stage_fog(game)`. In your loop set `q.fogTile = 8;` before creating the Pipeline and `fx.fog.extinction = .01f;` each frame. Zero extinction removes the fog. Restore a zero tile on every tier to release the reservation on rebuild.

### [Ambient occlusion](ambient-occlusion.md)

**Ambient occlusion is off** because contact shade arrives one frame late and trails behind fast, close objects. In `raster.hpp` replace High with `{2048, .15f, true, 4, 1024, 80, 0, .01f, false, {.enabled = true, .quality = engine::gpu::OcclusionQuality::high}}`. Add `engine_stage_ambient_occlusion(game)` to CMakeLists.txt. Append `OCCLUSION` inside all three `engine_stage_material(...)` calls, keeping `VERTEX` on wobble. In your loop set `q.ambientOcclusion = true;` and `fx.ambientOcclusion = {.enabled = true, .quality = engine::gpu::OcclusionQuality::high};`. Clear the enabled flag to stop. Remove the reservation on every tier to reclaim memory.

### [Screen-space reflections](reflections.md)

**Screen-space reflections are off** because thin objects widen and the far tip can fall short. In `raster.hpp` replace High with `{2048, .15f, true, 4, 1024, 80, 0, .01f, true}`. Add `engine_stage_reflections(game)` to CMakeLists.txt. Use a visible floor with roughness `.3f`, below the `.5f` cutoff. The legacy Ground in `host/world.hpp` appears only without a level. In your loop set `q.screenReflections = true;` and `fx.reflections = 1;`. Zero strength restores environment reflections. Remove the reservation on all tiers for occlusion or glass.

### [Indirect light](indirect-light.md)

**Panel lighting is off** because missing dividers leak light and coarse contact can jump. There is no tier field for it. In `raster.hpp`, in `prepared`, replace `q.shaders = looks::shaders;` with `q.indirectSurfaces = true;`, start the `single` expression with `q.indirectSurfaces ||` and remove the `if constexpr (!switchQuality)` block in `select` to keep one map. In `frame` replace `fx.indirect = fx.bounceRadius = 0;` with `fx.indirect = 1; fx.bounceRadius = 8; fx.indirectGrid = 2;`. Add `engine_stage_indirect_light(game)` in CMake. Remove the `choose` calls for keys 2 and 3 in `main.cpp` and use plain materials without lobes. Supply opaque blockers and emitters with `pipeline.setIndirectSurfaces(walls);` before drawing. The same Quality and Effects assignments apply in your loop. Clear the list or set strength to zero. See [the working return build](../examples/meridian/create.mjs).

### [Glass, cloth and metal](meshes.md)

**Glass, sheen and anisotropy follow the model** on Medium and High. No tier edit is needed in `raster.hpp`. Leave `switchQuality = false` and load a GLB with transmission, sheen or anisotropy. Low uses plain surfaces to avoid the extra shading. Transmission casts a binary shadow at 0.5. Keep `engine_stage_lobes(game)` in CMake. In your loop set `q.lobes = true;` and `fx.disableLobes = false;`. Use `fx.disableLobes = true;` for a plain draw. Avoid reflections and supplied indirect surfaces in that Pipeline.

### [Moving a surface](shaders.md)

**Vertex motion is a material choice.** The starter already sets `q.shaders = looks::shaders;` in `raster.hpp`. No tier or Effects switch controls it. Stage `engine_stage_material(game NAME wobble SOURCE shaders/wobble.slang VERTEX)` and select wobble with 3. Use 1 to restore the ordinary material. In your loop supply the same shader list and a matching material shader index and displacement bound. Motion cannot be inferred safely because an understated bound clips the moving silhouette.

### [Terrain layers](terrain.md)

**Terrain is game content.** A new game's level has no heightfield. Supply your own samples to `TerrainModel` and call `update` before synchronising Stage. No tier or Effects switch creates geometry. For layers reserve `engine::gpu::terrainLayersShader` in `q.shaders` in `raster.hpp`, stage `engine_stage_terrain_layers(game)` and call `pipeline.setTerrainLayers(groundMaterial, layers, terrain);`. A single ground material needs none of these. Steep slopes stretch planar textures.

### More samples and alternate profiles

The starter leaves `inline constexpr bool switchQuality = false;` in `raster.hpp`. Set it to `true` and press Enter to compare 1× at 512 with 4× at 2048. In a separate loop set `q.alternateRaster = engine::gpu::RasterProfile{4, 2048};` at creation and call `pipeline.selectRaster({4, 2048});`. There is no Effects field. Four samples consume more memory and can flash at a temporal edge. Key 4 separately toggles the older local bloom comparison with `fx.finish.coverageBloom = true; fx.guardHistory = true;`. It does not repair thin-line flashes.

## Cost

Prepared tiers share resources. Reserving an effect on any tier can keep memory allocated on Low. Read [measurements and restrictions](features.md) before combining settings.

## Limits

Glass cannot share a Pipeline with screen reflections or indirect panels. Reflections cannot share it with ambient occlusion. Fog cannot share it with indirect panels. Keep the optional Enter switch off when trying any of these. An exception names conflicting settings. Remove one reservation from every tier, rebuild and retry. A missing program during startup names the shader to stage. See [the full compatibility table](game-api.md#which-features-work-together).

[Compiled example](../examples/meridian/main.cpp) · [How this was measured](progress.md#check-each-contribution-in-a-pair)
