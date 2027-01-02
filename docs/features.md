# What a new game gets

Use the [starter](../examples/starter/README.md) to play, then [choose your features](choose.md) to change the picture. The [game API](game-api.md) lists the exact staging, lifetime and rejection rules. The library's bare Quality and Effects structs use different defaults.

The starter matrix covers Windows D3D12 and browser WebGPU. For C++, select [native Vulkan](../examples/vulkan/README.md) with `-DRAYSYNAPSE_VULKAN=ON` (legacy alias `-DRAYSYNAPSE_EXPERIMENTAL_VULKAN=ON`). Windows defaults to D3D12 and browsers stay WebGPU-only. See [device coverage](devices.md#where-it-runs), [checks by feature](progress.md#bring-up-native-vulkan) and [frame time limits](progress.md#vulkan-depth-reuse-and-cloud-shadows).

| Native Vulkan | Checked path | Fallback or limit |
|---|---|---|
| [Scene and lighting](progress.md#vulkan-camera-and-lighting-checks) | Forward and photometric raster, live edits and temporal history | Check the device limits for the chosen samples and depth |
| [Ray queries](progress.md#vulkan-clusters-and-ray-queries) | Opaque and [stock cutout shadows](ray-traced-shadows.md) and full transport on RTX 4090 | Cutouts need indexed maps. Maps and raster when optional. Required transport reports an error |
| [Reconstruction](upscaling.md#vulkan) | Built-in FSR 3.1, temporal and spatial scaling | Inspect `upscaleState()` for the active size and reason. Vendor providers are unavailable |
| [Sky, weather and materials](progress.md#vulkan-studio-and-reconstructed-effects) | Shared cameras with effects and masks | [Clouds with FSR passed on Windows](progress.md#vulkan-depth-reuse-and-cloud-shadows). [Skin scattering passed the Windows comparison](progress.md#vulkan-diffusion-and-exposure) |
| [Pipeline cache](pipeline-cache.md#vulkan) | Opt-in graphics and compute cache | Disable it by unsetting `RAYSYNAPSE_PSO_CACHE`. Drivers may ignore cached data |
| [Display](progress.md#vulkan-hdr-and-installed-devices) | Windows SDR presentation and offscreen HDR | Automatic HDR needs an active HDR monitor signal, and physical HDR monitor runs remain pending. External surfaces default to SDR |

## Starter tiers

For an existing C++ project, [install the SDK](distribution.md) and pick the modules you need. The [installed example](../examples/installed/README.md) shows the forward path on both devices. A package only stages the shader profiles the application requests.

| Select | Sun shadows | Bounce light | Fine detail | Exposure and bloom | Materials |
|---|---|---|---|---|---|
| Low · F6 | One 512² map | None | [Rebuilt](lighting-motion.md) from 50% of each side, smaller history | Manual, no bloom | Same as Medium, with a softer shadow edge on [skin](skin.md) in place of the blur |
| Medium · F7 | Three 1024² cascades to 40 m | [Probes](indirect-light.md) | Rebuilt from 67% of each side, smaller history | Automatic, pyramid 0.06 | Glass, cloth, brushed metal, car paint, skin, eyes and hair when present |
| High · F8 | Four 1024² cascades to 80 m | Probes | Rebuilt at full size, larger history where it fits | Automatic, pyramid 0.06 | Same options as Medium, with [reflections](reflections.md) on glossy surfaces |

Each choice is one value in a row of [raster.hpp](../examples/starter/template/raster.hpp), and `false` turns reflections off. The size of the scene stands in [host/resolution.hpp](../examples/starter/template/host/resolution.hpp), where `Scale::off` turns rebuilt detail off. `bounceLight` above the rows turns bounce light off. Only the chosen tier's history, reflection images and shadow pages are in memory.

F5 restores Auto on Windows. Use the quality menu in the browser. All three use a temporal view while walking and request HDR when available. [Auto](reach.md#how-the-start-is-chosen) measures the graphics card in a browser and gives a phone Medium at most. Without a WebGPU adapter the page explains how to recover before downloading game data.

**What does High cost?** At 1920 × 1080 on an RTX 4090, [Meridian](../examples/meridian/README.md#compare-the-tiers) took 2.35 ms median through submission on Windows and 2.4 ms in Chromium. First draws took 68 and 55 ms. The level uses 94 m reach. A new game's cost depends on its content. Individual GPU figures below are indicative D3D12 measurements at 1672 × 941 on that card. Workloads differ, so do not sum them.

## Upscaling techniques

[Upscaling](upscaling.md) uses `Quality::upscale`, `Pipeline::setUpscale` and `upscaleState`. It is experimental and off by default. Built-in FSR is the normal choice on both backends. See the [limits and remaining checks](engineering/upscaling.md).

| Technique | Windows D3D12 | Browser WebGPU | What draws elsewhere |
|---|---|---|---|
| Built-in FSR 3.1.6 | Yes, except the [listed combinations](upscaling.md#limits) | Yes, except the same combinations; narrow storage when enabled, wide otherwise | Existing temporal reconstruction, then history-free enlargement or the last completed picture |
| DLSS | Experimental and off by default. The game must supply NVIDIA’s signed files. Up to four views. [Image quality missed the native comparison](engineering/upscaling.md#windows-dlss) | Unavailable | AMD runtime if available, then built-in FSR, existing temporal reconstruction or history-free enlargement |
| AMD runtime FSR 3.1 | Experimental; optional game-supplied signed runtime; exact queried provider; **not drawn or measured on a graphics card yet** | Unavailable | Built-in FSR, existing temporal reconstruction or history-free enlargement |
| AMD runtime FSR 4 | Experimental; optional queried provider; **not tried on a card that runs it** | Unavailable | Built-in FSR, existing temporal reconstruction or history-free enlargement |
| Existing temporal reconstruction | Yes | Yes | Spatial enlargement where compatible, or the last completed picture |

Choose Native, Quality, Balanced, Performance or Ultra Performance independently of the technique. Off restores the saved settings. Active upscaling uses one scene sample; actual dimensions, sample count and refusal reasons remain readable. See the [Windows comparison](engineering/upscaling.md#windows-dlss).

## Choose a capability

All means active on each starter tier. Opt-in needs an edit or explicit input. Experimental has outstanding checks or requires a specialised host. A supported backend can still have an unresolved image limit. The group of features below covers the public raster validator. Use [pair restrictions](#pair-restrictions) for the exact option names.

<!-- generated features -->

| Task | D3D12 | WebGPU | Starter / status | Fields or calls | Cost and limit |
|---|---|---|---|---|---|
| [Light with physical materials](meshes.md) | Yes | Yes | All | `Quality::photometric`, `Quality::environment`, `Effects::environmentScale` | Supply the environment for the life of the Pipeline. Its maps cost texture memory. |
| [Keep receding textures sharp](meshes.md#paint-and-texture) | Yes | Yes | All | `Quality::anisotropy` | Up to 16 samples. Lower it if texture reads slow a weak device down. textureStats().anisotropy is the value in use. |
| [Draw a sun shadow](sun-shadows.md) | Yes | Yes | All | `Quality::shadowResolution`, `Effects::center`, `Effects::extent`, `Effects::bias`, `Effects::penumbra`, `Effects::shadows` | A 512² depth map takes 1 MiB. A single map follows the player and has finite reach. |
| [Keep the shadows of a place while bodies move](sun-shadows.md#let-bodies-move-without-drawing-the-place-again) | Yes | Yes | Opt-in | `Quality::movingShadows` | Pages of the sun and of lamps keep the depth of what stands still. A second layer doubles page memory, adding up to 192 MiB. DrawStyle::moves marks what moves without a skeleton. Read shadowStats().kept. |
| [Fit distant shadows](sun-shadows.md) | Yes | Yes | Medium, High | `Quality::sunCascades`, `Quality::sunDistance`, `Quality::sunReach`, `Quality::sunCache`, `Quality::sunPoolMiB`, `Quality::pageSize`, `Quality::shadowPages`, `Pipeline::setSunCascades`, `Pipeline::setShadowPages` | High reuses sun tiles with 192 MiB available. The browser and smaller budgets keep 24 MiB of cascades and far maps to 320 m. A few specks and a slight leak remain. |
| [Draw fine shadows where things touch](contact-shadows.md) | Yes | Yes | Medium, High | `Quality::contactShadows`, `Effects::contactShadows` | The sun and up to four lamps with a shadow map, up to 6% of the height of the view, from what the picture shows. 4 bytes a pixel, 8 with lamps. The shadow map alone draws elsewhere. Read contactShadows() and contactLamps(). |
| [Adapt to the room](exposure.md) | Yes | Yes | Medium, High | `Effects::exposure` | Pass elapsed seconds. GPU metering and readback per view. A cut resets adaptation. |
| [Send highlights to the display](hdr-display.md) | Yes | Yes | All if available | `Quality::outputPass`, `Pipeline::setOutput` | One output pass. SDR on unsupported displays. Check actual headroom on the panel. |
| [Spread bright highlights](finish.md#bloom-pyramid) | Yes | Yes | Medium, High | `Quality::bloomPyramid`, `Effects::finish` | About 8.4 MB per view. Strength 0.06 is subtle. Subpixel lights still pulse. |
| [Blur what a lens leaves out of focus](game-optics.md) | Yes | Yes | All, with a lens stop | `Quality::focusBlur` | About 7 bytes a pixel and no time until a camera has a stop. A simpler filter draws without it. |
| [Sharpen a soft picture](finish.md#sharpen-the-picture) | Yes | Yes | Opt-in | See guide | Set Finish::sharpen, start at 0.5. Needs the output pass. Four more reads per pixel. Also raises grain and stair steps that are already there. |
| [Outline objects, also behind walls](outlines.md) | Yes | Yes | Opt-in | `Quality::outlineSamples`, `Effects::outlines`, `Effects::outlineMargin` | Draws the outlined objects once more, then three short passes over the part of the picture that holds them. Seven looks a frame. See-through surfaces hide nothing. Read outlineState. |
| [Trace shadows with rays](ray-traced-shadows.md) | Rays, or shadow maps with contact shadows | Shadow maps with contact shadows | High | `Quality::rayShadows`, `Effects::rayShadows` | The sun and up to four lamps with a shadow map. About 30 bytes a triangle of the different meshes and 12 a pixel. Read rayShadows(). |
| [See under roofs](cutaways.md) | Yes | Yes | Opt-in | `Effects::cutaways` | A soft hole in marked objects around up to four places. No memory. Shadows and mirrors keep the whole roof. DrawStyle::cutaway marks what may open. |
| [Smooth motion while walking](lighting-motion.md) | Yes | Yes | All | `Effects::feedback` | Use Sampling::temporal. History per view. Thin lines flash and 46 frozen results remain unmet. |
| [Rebuild a smaller scene](upscaling.md) | Built-in FSR, optional DLSS or AMD runtime, or existing reconstruction | Built-in FSR, otherwise existing reconstruction | Experimental | `Quality::upscale` | Absent by default. Preparing Off allows menu changes. Read `upscaleState` for dimensions, samples and fallback. The game supplies signed files for either Windows runtime. See [DLSS limits](upscaling.md#limits). |
| [Fill air with light](fog.md) | Yes | Yes | Opt-in | `Quality::fogTile`, `Quality::fogSlices`, `Effects::fog` | Tile 16 adds 0.05 ms, tile 8 adds 0.11 ms. Beam edges soften in pans. |
| [Burn a fire and let it smoke](volumes.md) | Yes | Yes | Opt-in | `Quality::volumes`, `Quality::volumeCells`, `Quality::volumeTechnique`, `Pipeline::setVolumes` | About 1 ms for one fire that fills the view, 30 MB each at the default cells. A weaker device draws fewer cells. No fire in mirrored views. |
| [Shade creases](ambient-occlusion.md) | Yes | Yes | Opt-in | `Quality::ambientOcclusion`, `Effects::ambientOcclusion` | Medium 0.82–0.85 ms with the camera at every pixel. Belongs to the frame on screen at light points. Views that need every pixel are one frame late and trail behind close moving objects. Traced adds contact shadows to probe light from light points, one frame late, and draws as High without probes. |
| [Ground characters in shade](body-shade.md) | Yes | Yes | Opt-in | `Pipeline::setBodyShade` | Fit capsules once per model, pass them every frame. 0.14 ms for eight people in view at 1080p, more with many lamps. At most 64 bodies. |
| [Reflect floors and glass](reflections.md) | Yes | Yes | High with data. Mirrored floor opt-in | `Quality::screenReflections`, `Quality::reflectionTechnique`, `Quality::reflectionPlanes`, `Effects::reflections`, `Effects::screenReflections` | Use High with one sample and a plane for moving objects off screen. Surfaces that can reflect draw once more. DrawStyle::reflects leaves one out. Read reflectionState for movingMirror and glassFallback. Plain native mirrors use stock history without lobes or marked widths. A reconstructed pane keeps local or sky light. Screen misses lose off-screen motion. |
| [Light from the scene](indirect-light.md) | Probes, shared or DXR | Probes or shared | Medium and High | `Quality::diffuseGrid`, `Quality::diffuseDraws`, `Effects::diffuseLight`, `Effects::diffuseSamples`, `Effects::lightPoints`, `Effects::probeTracing` | 128 draws in their simpler versions and up to 2048 if reserved. Grid and mesh storage grow on demand. Allow up to 32.47 MiB including probes, or 68.47 MiB with 2048 draws, plus light points and temporary copies. [Sudden sun turns](progress.md#refresh-probes-after-a-sun-turn) refresh two levels temporarily. Traced occlusion adds their small contact shadows. Check diffuseLimited(). Automatic selects shared. Enhanced requests DXR for the surface grid on Windows. With probes, preferHardware requests DXR traversal with software fallback. |
| [Texture colour at indirect hits](indirect-light.md) | Experimental | Experimental | Opt-in | `Quality::diffuseTextureMips` | Experimental. Complete uncompressed albedo and metallic maps supply one colour per draw. Unsupported materials use factors. |
| [Return light from panels](indirect-light.md#keep-a-supplied-panel-list) | Yes | Yes | Opt-in | `Quality::indirectSurfaces`, `Effects::indirect`, `Effects::bounceRadius`, `Effects::indirectGrid`, `Pipeline::setIndirectSurfaces` | Supply blockers. At grid 2 with eight panels the camera took 0.754 ms. Missing walls leak. Contact jumps 64 codes against four. |
| [Coat car paint and lacquer](surfaces.md#car-paint-and-lacquer) | Yes | Yes | With data | See guide | One more highlight per light on coated surfaces. A browser and Vulkan draw the coat evenly when its maps cannot share a texture. |
| [Spread light under skin](skin.md) | Blur or softer edge | Blur or softer edge | With data. Blur on Medium, High | `Quality::scatterBlur`, `Effects::scatterBlur` | The blur takes 33 bytes a pixel and up to 15 small passes in a view that shows skin. Elsewhere the shadow edge softens instead. |
| [Eyes](eyes.md) | Bent light behind a cornea | Bent light behind a cornea | With data | See guide | A second texture read and a longer light step where the iris shows. No pass or image. Elsewhere the eye draws as painted. |
| [Hair and fur](hair.md) | Two highlights and light through strands | Two highlights and light through strands | With data | See guide | A longer light step and sixteen shadow texels per light with shadow pages where hair shows. No pass or image. Elsewhere a brushed surface draws. |
| [Transmit glass, shade cloth and brush metal](surfaces.md#glass-cloth-and-brushed-metal) | Yes | Yes | With data | `Quality::lobes`, `Effects::disableLobes` | Scene copy about 10.7 bytes/pixel. Transmission shadows switch at 0.5. A material with your own shader keeps them when you stage it with LOBES. |
| [Write surface shaders in TypeScript](shaders.md#use-it-in-typescript) | No | Yes | Opt-in | See guide | npx raysynapse shaders compiles .slang files into one file for the page. About 40 kB for the first shader and 10 for each more, compressed. At most 16. |
| [Displace a surface](shaders.md) | Yes | Yes | Opt-in, staged by starter | `Quality::shaders` | Stage the vertex program and bound displacement. Extra camera and shadow programs. Saves can exceed 2 s. |
| [Look behind a surface](shaders.md#look-behind-the-surface) | Yes | Yes | Opt-in | See guide | For water, haze and soft edges in your own shaders. One copy of the solid scene in views that show one, which glass shares, about 15 bytes a pixel. It finds solid surfaces alone. |
| [Paint pictures that surfaces read](painted-pictures.md) | Yes | Yes | Opt-in | `Quality::hostPictures`, `Pipeline::paint` | Footprints, soot or a fog of war at one cost however many. 1 or 4 bytes a texel. Two pictures, for your own surface shaders alone. |
| [Start later visits sooner](shaders.md) | No effect | Yes | Opt-in | `Quality::fixedMaterials` | Materials must keep their shader, blending and sides. A new combination can hold the page for seconds. |
| [Shade pixels and update fields](fields.md) | Yes | Yes | Experimental | `Quality::field`, `Quality::resolve`, `Effects::resolve` | Supply Slang for the primary view. Storage scales with field records and uploaded images. |
| [Draw hills from heights](terrain.md) | Yes | Yes | Opt-in | See guide | TerrainModel updates visible chunks. 0.07–0.27 ms added on the 1 km test. Steep faces stretch. |
| [Blend terrain layers](terrain.md#layers) | Yes | Yes | Opt-in | `Pipeline::setTerrainLayers` | Supply terrain_layers and blend weights. 11 texture slots. No triplanar projection. |
| [Switch prepared profiles](game-api.md) | Yes | Yes | All, internal selection | `Quality::alternateRaster`, `Pipeline::selectRaster`, `Pipeline::selectViews` | A second raster profile is allocated up front. selectViews swaps history and reflection images between frames and compiles nothing. |
| [Sample geometry four times](lighting-motion.md) | Yes | Yes | Opt-in | `Quality::sceneSamples` | Use 4 in your own loop. More sample storage. A temporal edge can flash by 78 codes. |
| [Light only chosen objects](many-lights.md#light-only-chosen-objects) | Yes | Yes | With scene data | See guide | 16 layers on lamps, the sun and draws. Shadows, probes and baked light ignore them. |
| [Light from many lamps](many-lights.md) | Yes | Yes | With scene data | `Pipeline::setLights` | Upload light lists. Finite range and per-view selection. |
| [Bake bounce and lamp shadows](baked-light.md) | Yes | Yes | Opt-in | `Quality::bakedLight` | Supply values per vertex, or per draw with the side the light comes from. 12 bytes per vertex. Large Direct3D 12 scenes can share open lamp channels. Detail follows the mesh. Models with values per vertex draw from detail levels and not from clusters. Stage raysynapse_stage_baked_light last. |
| [Sample baked light](local-probes.md) | Yes | Yes | Opt-in | `Quality::probeEnvironment`, `Effects::probes` | Supply a box and a matching prefiltered room atlas. A static bake cannot follow a moving lamp. |
| [Put a picture behind the scene](sky.md) | Yes | Yes | Opt-in | `Quality::sky` | Supply a panorama and the environment baked from it. Takes 43 MiB at 4096 × 2048. One picture per Pipeline. |
| [Draw a sky with clouds, storms and night](open-sky.md) | Yes | Yes | Opt-in | `Quality::openSky`, `Effects::openSky` | State the sun, the clouds and the time each frame. Sets the sun and the light of the sky. 5 to 6 ms at medium and 1080p on a MacBook Air M5. Low draws coarser clouds. Read openSkyState(). |
| [Rain and snow on the player](rain-and-snow.md) | Yes | Yes | Opt-in | `Quality::weather`, `Effects::weather`, `Effects::groundWater`, `Effects::weatherLook` | Give the weather in units such as millimetres of rain an hour. Wet ground, puddles, shelter and snow that stays. A dry day draws nothing extra, the drops of 10 mm/h take about 1 ms or less at 1080p. Read weatherState(). |
| [Draw a sky from altitude](weather.md) | Yes | Yes | Opt-in | `Quality::atmosphere`, `Effects::atmosphereSteps`, `Effects::seaLevel` | Perspective view within the shell. More integration steps cost more per pixel. |
| [Keep a wire visible](meshes.md#keep-a-wire-visible) | Yes | Yes | Opt-in | See guide | Scene::thin takes 32 bytes per vertex. Opaque fixed meshes or a rigid single-joint part. With one sample, flat strips can use split coverage. Closed rods stay opaque. |
| [Follow, blend and cut cameras](game-cameras.md) | Yes | Yes | New games | See guide | Runs on the CPU. Offer your cameras each frame and the highest priority wins. Keeps a whole fight in the picture. A wall check asks five rays a step. |
| [Film a cutscene](film-shots.md) | Yes | Yes | All | See guide | Runs on the CPU. Give each shot a few keys. Focus and motion blur cost time on the graphics card. |
| [Animate a rig](animation-graph.md) | Yes | Yes | Starter robot | See guide | Keep a controller per actor. Pose work grows with active layers and joints. |
| [Show expressions, blinks and gaze](faces.md) | Yes | Yes | All | See guide | The model brings shape keys or eye joints. Microseconds a face on the CPU. Small faces far away stop blinking. |
| [Move a mouth with a voice](speech.md) | Yes | Yes | All | See guide | From the sound alone, in any language. A file is listened to once, beside the game. Every voice can speak. |
| [Swing hair, tails and straps](swinging-parts.md) | Yes | Yes | All | See guide | Needs joints along the part. Stays out of the body and pushes nothing. Capes need cloth, which is to do. |
| [Repeat an imported assembly](meshes.md#repeat-an-imported-assembly) | Yes | Yes | Opt-in | See guide | Use instanceStatic before binding. Copies share geometry and surface data, with their own nodes and draws. |
| [Skin on the device](skinning.md) | Yes | Yes | Opt-in | `Quality::skinning` | Fixed setups can borrow rest vertices, share CPU and Direct3D 12 weights and pose straight into the scene. Direct3D 12 can share identical immutable shapes too. Compact weights take 32 bytes per row with up to four active slots, otherwise 48. Default and shared full weights take 64. WebGPU needs separate output for misaligned tails. |
| [Render another view](game-api.md) | Yes | Yes | Opt-in | `Pipeline::setTargets` | Reserve render targets and retain histories per view. Each extra camera repeats its draws. |
| [Edit the scene](stage.md) | Yes | Yes | All | `Pipeline::edit` | Synchronise changes before draw. Replacement may allocate and retire buffers. `Pipeline::limits()` gives the largest buffer: 4 GB on Windows, and what the adapter allows in a browser. |
| [Order triangles explicitly](game-api.md) | Yes | Yes | Opt-in | `Pipeline::setTriangleOrder` | Supply a valid order for the mesh. Uploads scale with index count. |
| [Replace material maps](meshes.md) | Yes | Yes | Opt-in | `Quality::materialMaps`, `Pipeline::setMaterialMaps` | Reserve RAYSYNAPSE_MATERIAL_MAPS. Extra descriptors, no simultaneous scene edits. |
| [Request ray shadows](game-api.md) | DXR or pages | Pages | Experimental | `Quality::tracing`, `Effects::traceLocalShadows` | Photometric automatic falls back to local pages. Read shadowTechnique(). Required DXR throws if unavailable. |
| [Reverse depth](game-api.md) | Yes | Yes | Opt-in | `Quality::reversedDepth` | Match the view convention. No additional image allocation. |
| [Filter sun pages](sun-shadows.md) | Yes | Yes | Opt-in | `Quality::pageFilter`, `Quality::directionalRefinement`, `Effects::preciseShadowDepth`, `Effects::extendSunReceivers` | Select the page filter at creation. Extra taps or more precise receivers trade work for coverage. |
| [Test cutouts or separate coverage per sample](game-api.md) | Yes | Yes | Experimental | `Quality::sampleCutouts`, `Quality::separateCoverage` | Requires four samples. Coverage storage and shading use more bandwidth. |
| [Bend meshes in compute](game-api.md) | Yes | Yes | Experimental | `Quality::computeBend` | Supply a bend field and packed motion. Compute and additional buffers per update. |
| [Carry packed motion](game-api.md) | Yes | Yes | Opt-in | `Quality::differentialMotion`, `Effects::packedMotion`, `Effects::firstPackedDraw` | Match the packed tail to draw order. Motion uses previous vertex data. |
| [Filter surface normals and lights together](game-api.md) | Yes | Yes | Experimental | `Quality::jointFiltering`, `Effects::jointFiltering` | Reserve the integrated shader. Requires filterNormals. Cost scales with shaded pixels. |
| [Limit temporal history memory](lighting-motion.md) | Yes | Yes | Experimental | `Quality::temporalHistory` | Use output for the smaller history, automatic for the finer one when it fits or surface to test stationary coverage. Check historyBytes. |
| [Reconstruct a temporal view](lighting-motion.md) | Yes | Yes | Experimental | `Quality::temporalScale` | Use one sample at native or 67%. Read temporalState for history size, radialCoverage and solidFallback. Direct3D 12 can defer target history until first use. At 50% narrow slats can disappear. Keep off for stock. |
| [Recover lit edges](lighting-motion.md) | Yes | Yes | Experimental | `Effects::recoverEdges` | At 67% with output-size history, budget two native frames after a cut. Check for persistent highlights. |
| [Compare history filters](lighting-motion.md) | Yes | Yes | Experimental | `Effects::guardHistory`, `Effects::recenter` | Key 4 changes two controls together. Extra history taps do not solve the thin-line gate. |
| [Inspect lighting](frame-stats.md) | Yes | Yes | Experimental | `Quality::benchmark`, `Quality::layerInspection`, `Effects::measurement`, `Effects::channel`, `Effects::exposedPeak` | Diagnostics and readbacks affect timing. Disable for play. |
| [Tune sampling](game-api.md) | Yes | Yes | Opt-in | `Effects::samples`, `Effects::filterNormals`, `Effects::continuousLighting` | Cost depends on shading, samples and the active path. Measure with the same view. |
| [Load a Blender level](levels.md) | Yes | Yes | Starter yard | See guide | Set level in game.json. One GLB, authored lights and cameras. Import and upload on first use. |
| [Draw distant models with fewer triangles](lod.md) | Yes | Yes | All | See guide | Models from a file on a stage, animated ones when [imported for it](lod.md#animated-models-on-a-stage). Stage::detail sets the error, one pixel by default. Each shadow page picks its own version. Indices take about twice the memory. |
| [Draw scanned models and dense foliage](virtual-geometry.md) | Clusters, or detail levels | Clusters, or detail levels | All | `Quality::virtualGeometry` | Clusters picked on the graphics card, for models from 10,000 triangles, animated ones too, and plants in the wind. Detail and images can load from disk or a server while the game plays. Memory follows the scene, 25 to 232 MB of lists. 0 turns it off. |
| [Skip objects behind others](culling.md) | Occlusion, or the view alone | Occlusion, or the view alone | All | `Quality::occlusionCulling` | On by default with shadow pages. The picture stays the same. Uses the bounds of each draw. Objects below 128 triangles draw without a test. |
| [Import FBX, OBJ, USD, STL, PLY and VRM](import-support.md) | Yes | Yes | All | See guide | Converted once, when you build. The picture is the same as from a GLB. A level is a GLB. |
| [Compress maps](import-support.md) | Yes | Yes | Packages | See guide | UASTC transcodes once. BC7 or ASTC where supported. ETC2-only devices fall back to uncompressed maps. |
| [Hear keys, mouse, gamepads and touch](input.md) | Window messages, raw input, XInput and PlayStation and Switch gamepads by HID | Page events and the Gamepad API | All | See guide | Link RaySynapse::input and name the actions. Under 0.01 ms a frame and 35 kB in the browser. Browsers show a gamepad after its first button. Joy-Cons need Steam on Windows. |
| [Let players choose their controls](own-controls.md) | Yes | Yes | All | See guide | listen() waits for the next press, bind() swaps with an action that has it already, and save() writes only the changes. One control at a time, no chords. |
| [Record and replay input](input-recordings.md) | Yes | Yes | All | See guide | The same presses in the same steps when the frames take the same time. Up to 2 MB a minute. Keys that no action uses are left out. |
| [Find the way](navigation.md) | Ground built on threads | Ground built in small steps | All | See guide | Link RaySynapse::navigation and give it the triangles of the level. Shortest ways, obstacles, doors, ladders, lifts, ships and crowds of dogs, people and giants, who also crouch and jump. 1,000 people take about 0.4 ms a frame, or 0.6 ms in a browser. |
| [Fly and swim](flying.md) | Air built on threads | Air built in small steps | All | See guide | Part of RaySynapse::navigation. Name the rooms of air or water. Short ways over roofs and through windows, and flocks that fly around each other. 500 birds take about 0.3 ms a frame, or 0.4 ms in a browser. Everybody can hover. |
| [Save games and settings](saving.md) | Files, on a thread | Browser storage, in small steps | All | See guide | Link RaySynapse::save and name what belongs to a type. Slots, autosaves, pictures and older versions. Under 2 ms a frame while it saves. A browser may delete what a site stores. |
| [Bodies that fall and collide](physics.md) | Threads | One thread | All | See guide | Link RaySynapse::physics. 1,000 bodies in one restless pile take about 2 ms a step on one core. 200 kB in the browser. The same run gives the same result on both. |
| [A character that walks](walking.md) | Yes | Yes | All | See guide | Part of RaySynapse::physics. Stairs, slopes, lifts, crouching, ladders and shoving. Under 0.01 ms a step. |
| [A character that falls](ragdolls.md) | Yes | Yes | All | See guide | Part of RaySynapse::physics. Flinches, falls and gets up. 15 limbs, limits from your clips. Fifty falling take about 1.2 ms a step. |
| [Cars, bikes and tanks](vehicles.md) | Yes | Yes | All | See guide | Part of RaySynapse::physics. Engine, gears, brakes, grip by material, trailers. About 0.01 ms a step each. |
| [Things that break](breaking.md) | Yes | Yes | All | See guide | Part of RaySynapse::physics. You cut the pieces. One body and one object while it is whole. Breaking 24 of 1,000 pieces off takes 0.1 ms, all of them 0.4 ms. No dents and no bending. |
| [Things that float](floating.md) | Yes | Yes | All | See guide | Part of RaySynapse::physics. You draw the water and give its waves. Currents, splashes, boats and swimmers. 1,000 things that float take 0.1 ms a step, 0.2 ms with waves. A ship makes no waves. |
| [Save the physics and go back](physics-saves.md) | Yes | Yes | All | See guide | Part of RaySynapse::physics. The world goes on exactly as it did. 1,000 moving bodies take 0.3 ms to save and 0.2 ms to load, and 560 kB in a file that works on both. |
| [Play sounds](sound.md) | WASAPI | AudioWorklet | All | See guide | Link RaySynapse::sound and supply the files. Mixes beside the game. A second of stereo takes 192 kB. Browsers wait for the first click or key. |
| [Place sounds in the world](sound-space.md) | Headphones, stereo, 5.1 or 7.1 | Headphones, stereo or 5.1 | All | See guide | Pass a place and the camera. Distance, direction, air, cones and Doppler. 64 moving sounds take 0.15 ms of every 21 ms with headphones. Browsers do not tell headphones from speakers. |
| [Mix music, speech and effects](sound-mix.md) | Yes | Yes | All | See guide | duck() turns music down under speech. Saved mixes blend. hold() keeps a crowd of sounds from pressing the rest down. level() brings files to one loudness. A limiter and a loudness meter take 0.01 ms of every 21 ms. |
| [Play many sounds at once](sound-voices.md) | Yes | Yes | All | See guide | 512 at once by default, of which the 64 most important are mixed. The rest go on in silence and come back in time. Priorities, and limits for a sound or a group. |
| [Echo and walls](sound-rooms.md) | Yes | Yes | All | See guide | Name boxes that echo. Zones blend as the listener moves. The game answers what stands between a sound and the player. 0.04 ms of every 21 ms and 0.6 MB. |
| [Music that follows the game](music.md) | Yes | Yes | All | See guide | music() changes to another piece on the beat, the bar or the end. Layers stay in step. Files over 20 seconds are read while they play, 16 of them at once by default. |
| [Sounds that feel alive](sound-feel.md) | Yes | Yes | All | See guide | play("step") takes step1, step2 or step3 and never the same twice in a row. vary() changes pitch and volume a little. drive() lets loops follow a value such as the revs of an engine. |
| [See and fix sounds](sound-tools.md) | Yes | Yes | All | See guide | why("alarm") says in one line why a sound is silent. voices() lists all that plays with level and distance. A file saved in sounds/ is heard in the running game. |
| [Draw text](text.md) | Yes | Yes | All | See guide | Pack your fonts and provide glyph coverage. Glyph atlases cost texture memory. |
| [Write in any script](text.md#write-in-any-script) | Yes | Yes | All | See guide | Link RaySynapse::shaping and supply a font for each script. Arabic, Hebrew, the scripts of India, Thai, Khmer and more. 103 kB in the browser. No colour emoji and no vertical text. |
| [Draw a HUD that turns, sweeps and glows](display.md#turn-sweep-and-light-up-the-hud) | Yes | Yes | All | See guide | Give a rectangle, sprite or view a HudStyle. 96 bytes for each quad on screen. Supply the smaller levels of a picture that is drawn small. |
| [Show a live view in the HUD](display.md#show-a-live-view-in-the-hud) | Yes | Yes | All | See guide | A character in an inventory, a portrait or a mirror over a window that draws as before. One more view of its scene. Opaque background. Uses the bounce light of the window, or none. |
| [Leave large textures in the pack](loading.md#leave-large-textures-in-the-pack) | Yes | Keeps owned bytes | Direct Pipeline | See guide | Set ReadOptions::deferTextureBytes for a fixed scene. Save CPU memory and reread the pack at each upload. |
| [Stream a level](streaming.md) | Yes | Yes | Opt-in | See guide | Set a resident budget. Include in-flight and replacement uploads. |
| [Drive a game with an agent](agents.md) | Yes | Yes | Developer tools | See guide | Use ./dev check --all --json in C++ and npx raysynapse shot in TypeScript. Both take pictures and say what looks wrong. Rebuilds cost time. GPU-free Linux play is unavailable. |
| [Draw shapes and words in the world](debug-draw.md) | Yes | Yes | Opt-in | `Quality::debugDraw`, `Effects::debugDraw` | Lines, solid shapes and names for whoever makes the game, dimmed behind walls. One draw for all of them, 48 bytes for each line or triangle. Up to 65,536 a view. Nothing without shapes. |
| [See the layers of a picture](picture-layers.md) | Yes | Yes | Developer tools | See guide | Show colour, roughness, light, shadow maps, texture levels, overdraw or broken numbers alone, by name or with a key. Nothing while off. Ray tracing has the layers of the light only. |
| [Find what makes a frame slow](profiler.md) | Yes | Yes | Opt-in | See guide | Times of the game and of every pass, what holds the frame back, and why it stuttered. On the screen, in code and as a file for a timeline viewer. Browsers round to 0.1 ms. |
| [Change the game while it runs](console.md) | Yes | Yes | Opt-in | See guide | A console with your settings and commands over the picture, and a log. The same lines work from a script. No keyboard on a touchscreen. |
| [Know why the graphics card failed](graphics-failures.md) | Yes | Yes | Developer tools | See guide | The reason in words and the steps that were running. Browsers do not tell the step, so there the last frame is named. Mistakes go to the log. |
| [Look back at what just happened](look-back.md) | Yes | Yes | Developer tools | See guide | Pause and go back frame by frame through the debug shapes, values and notes of the last twenty seconds. |
| [Draw your own tools over the picture](own-panels.md) | Yes | Yes | Developer tools | `Effects::lastPass` | An object of yours draws last in each frame, for example the panels of Dear ImGui. |
| [Record a frame for RenderDoc or PIX](frame-capture.md) | Yes | Yes | Developer tools | See guide | One call or console command records a frame on Windows. The steps have the names of the profiler. |
| [Pause the game and look at one thing](pause-and-inspect.md) | Yes | Yes | Developer tools | See guide | Pause, single steps and slow motion. Point at an object to read its model, part, triangles, material and images. |
| [Check if a change made it slower](measure.md) | Yes | Yes | Developer tools | See guide | `./dev measure` plays two builds in turns and names the part of the frame that grew. Chromium in the browser. |
| [See what fills the memory](memory.md) | Yes | Yes | Developer tools | See guide | Live graphics allocations by name. Windows also reports process, heap, transfer and adapter counters where available. Browser sizes are estimates. |
| [Count what each camera draws](frame-stats.md) | Yes | Yes | Opt-in | See guide | Draws, triangles and target memory on the processor. A cap for the frame rate. |
| [Run particles](fx.md) | Yes | Yes | Opt-in | See guide | Use an explicit particle budget. Simulation and draw costs scale with live count. |

## Pair restrictions

The renderer checks both construction and draw state. This list uses the same direct exclusions and requirements. A dash means no direct exclusion in that rule. A combination can still require staging, particular scene data or a supported device. See [the full contract](game-api.md#which-features-work-together).

| Option or call | Use | Direct exclusions |
|---|---|---|
| `Quality::shadowResolution` | Map side, 32 to 8192 | — |
| `Quality::tracing` | Only raster covered | `Quality::temporalScale`, `Quality::resolve`, `Quality::field`, `Quality::outlineSamples`, `Quality::debugDraw`, `Quality::diffuseGrid`, `Quality::bakedLight`, `Quality::volumes`, `Quality::sky`, `Quality::openSky`, `Quality::weather` |
| `Quality::computeBend` | Supply the bend field and packed motion | `Quality::indirectSurfaces`, `Pipeline::setTerrainLayers`, `Quality::alternateRaster`, `Pipeline::setTargets`, `Pipeline::setTriangleOrder`, `Pipeline::edit`, `Quality::skinning`, `Quality::lobes` |
| `Quality::sceneSamples` | One or four samples | — |
| `Quality::photometric` | Required for this table | — |
| `Quality::reversedDepth` | Perspective depth | — |
| `Quality::anisotropy` | 1 to 16. The device can allow fewer | — |
| `Quality::shadowPages` | Select pages explicitly or fit sun cascades | `Quality::differentialMotion`, `Quality::jointFiltering` |
| `Quality::pageSize` | Pixels per page | — |
| `Quality::movingShadows` | Keep still depth apart in shadow pages | — |
| `Quality::virtualGeometry` | On by default for models with clusters. Where another setting is in the way, detail levels draw | — |
| `Quality::occlusionCulling` | On by default with shadow pages. Where another setting is in the way, every object in view draws | — |
| `Quality::environment` | Borrow a validated baked atlas | — |
| `Quality::sky` | Requires `Quality::environment` and `Quality::photometric`. Bake the light from the same picture. Use a photometric raster camera | `Quality::atmosphere`, `Quality::tracing`, `Quality::alternateRaster`, `Quality::openSky` |
| `Quality::openSky` | Requires `Quality::photometric`. Use a photometric raster camera | `Quality::sky`, `Quality::atmosphere`, `Quality::tracing` |
| `Quality::weather` | Requires `Quality::photometric` and `Quality::outputPass`. Use a photometric raster camera. Stage output, which draws drops over the picture before it tones | `Quality::atmosphere`, `Quality::tracing` |
| `Quality::atmosphere` | Use a perspective camera in the shell | `Quality::resolve`, `Quality::field`, `Quality::indirectSurfaces`, `Pipeline::setTerrainLayers`, `Quality::alternateRaster`, `Quality::fogTile`, `Quality::volumes`, `Quality::sky`, `Quality::openSky`, `Quality::weather`, `Quality::screenReflections`, `Quality::differentialMotion`, `Quality::jointFiltering`, `Quality::pageFilter`, `Quality::shaders`, `Effects::recenter`, `Quality::lobes` |
| `Quality::benchmark` | Benchmark builds only | — |
| `Quality::sampleCutouts` | Requires `Quality::sceneSamples`. Use four scene samples | `Quality::bakedLight`, `Quality::indirectSurfaces`, `Quality::alternateRaster`, `Quality::ambientOcclusion`, `Quality::fogTile`, `Quality::differentialMotion`, `Quality::pageFilter`, `Quality::shaders`, `Quality::lobes` |
| `Quality::directionalRefinement` | Requires `Quality::shadowPages`. Reserve a page pool | `Quality::bakedLight`, `Quality::indirectSurfaces`, `Quality::ambientOcclusion`, `Quality::differentialMotion`, `Quality::pageFilter`, `Quality::shaders`, `Quality::lobes` |
| `Quality::pageFilter` | Requires `Quality::shadowPages`. Reserve a page pool or use the soft filter | `Quality::indirectSurfaces`, `Quality::ambientOcclusion`, `Quality::atmosphere`, `Quality::sampleCutouts`, `Quality::directionalRefinement`, `Quality::lobes` |
| `Quality::jointFiltering` | Reserve the integrated shader | `Quality::bakedLight`, `Quality::indirectSurfaces`, `Quality::alternateRaster`, `Quality::ambientOcclusion`, `Quality::volumes`, `Quality::fogTile`, `Quality::differentialMotion`, `Quality::shadowPages`, `Quality::atmosphere`, `Quality::shaders`, `Quality::lobes` |
| `Quality::materialMaps` | Requires RAYSYNAPSE_MATERIAL_MAPS | `Quality::indirectSurfaces`, `Pipeline::setTerrainLayers`, `Quality::alternateRaster`, `Quality::ambientOcclusion`, `Quality::volumes`, `Pipeline::setTargets`, `Pipeline::edit`, `Quality::lobes` |
| `Quality::differentialMotion` | Use the photometric map pass | `Quality::bakedLight`, `Quality::indirectSurfaces`, `Quality::alternateRaster`, `Quality::ambientOcclusion`, `Quality::volumes`, `Quality::fogTile`, `Quality::shadowPages`, `Quality::directionalRefinement`, `Quality::atmosphere`, `Quality::sampleCutouts`, `Quality::jointFiltering`, `Quality::shaders`, `Quality::lobes` |
| `Quality::separateCoverage` | Requires `Quality::sceneSamples`. Use four scene samples | `Quality::indirectSurfaces`, `Quality::alternateRaster`, `Quality::ambientOcclusion`, `Quality::layerInspection`, `Quality::shaders`, `Quality::lobes` |
| `Quality::skinning` | Borrow the scene skinning setup | `Pipeline::setTriangleOrder`, `Quality::computeBend` |
| `Quality::layerInspection` | Single-frame raster inspection | `Quality::alternateRaster`, `Quality::separateCoverage` |
| `Quality::shaders` | Stage every named surface | `Quality::atmosphere`, `Quality::sampleCutouts`, `Quality::directionalRefinement`, `Quality::jointFiltering`, `Quality::differentialMotion`, `Quality::separateCoverage` |
| `Quality::hostPictures` | Requires `Quality::shaders`. Name the surface shader that reads them, or omit the pictures | — |
| `Quality::fixedMaterials` | For a browser game whose materials keep their shader, blend and doubleSided | — |
| `Quality::alternateRaster` | A distinct prepared window profile | `Quality::resolve`, `Quality::field`, `Quality::indirectSurfaces`, `Pipeline::setTerrainLayers`, `Quality::computeBend`, `Quality::materialMaps`, `Quality::atmosphere`, `Quality::sampleCutouts`, `Quality::jointFiltering`, `Quality::differentialMotion`, `Quality::separateCoverage`, `Quality::layerInspection`, `Quality::ambientOcclusion`, `Quality::volumes`, `Quality::sky`, `Quality::fogTile`, `Pipeline::setTargets`, `Quality::lobes` |
| `Quality::outputPass` | Reserve display output and exposure | `Quality::resolve`, `Quality::field` |
| `Quality::lobes` | Reserve material lobes and stage the scene copy | `Quality::atmosphere`, `Quality::sampleCutouts`, `Quality::directionalRefinement`, `Quality::jointFiltering`, `Quality::differentialMotion`, `Quality::separateCoverage`, `Quality::alternateRaster`, `Quality::pageFilter`, `Quality::materialMaps`, `Quality::computeBend` |
| `Quality::scatterBlur` | Requires `Quality::lobes`. Reserve lobes, which draw the surface itself | — |
| `Quality::ambientOcclusion` | Reserve horizons and stage occlusion | `Quality::alternateRaster`, `Quality::differentialMotion`, `Quality::jointFiltering`, `Quality::materialMaps`, `Quality::sampleCutouts`, `Quality::separateCoverage`, `Quality::directionalRefinement`, `Quality::pageFilter` |
| `Quality::contactShadows` | Reserve the shade and stage raysynapse_stage_contact_shadows | — |
| `Quality::rayShadows` | Reserve the rays and stage raysynapse_stage_ray_shadows | — |
| `Quality::fogTile` | Reserve the fog grid | `Quality::indirectSurfaces`, `Quality::atmosphere`, `Quality::alternateRaster`, `Quality::sampleCutouts`, `Quality::jointFiltering`, `Quality::differentialMotion` |
| `Quality::fogSlices` | Depth samples in that grid | — |
| `Quality::volumes` | Requires `Quality::photometric`. Use a photometric raster camera | `Quality::tracing`, `Quality::atmosphere`, `Quality::alternateRaster`, `Quality::jointFiltering`, `Quality::differentialMotion`, `Quality::materialMaps` |
| `Quality::volumeCells` | Cells of each volume | — |
| `Quality::volumeTechnique` | Ask for the fallback of volumes | — |
| `Quality::bloomPyramid` | Requires `Quality::outputPass`. Stage output before bloom | — |
| `Quality::focusBlur` | Requires `Quality::outputPass`. Stage output before focus | — |
| `Quality::outlineSamples` | Requires `Quality::photometric`. Use a photometric raster camera | `Quality::resolve`, `Quality::field`, `Quality::tracing` |
| `Quality::debugDraw` | Requires `Quality::photometric`. Use a photometric raster camera | `Quality::resolve`, `Quality::field`, `Quality::tracing` |
| `Quality::screenReflections` | Stage the shared reflection pass | `Quality::atmosphere` |
| `Quality::reflectionPlanes` | Requires `Quality::screenReflections`. Enable the shared reflection pass or omit the planes | — |
| `Quality::reflectionTechnique` | Choose automatic or force the shared screen trace | — |
| `Quality::temporalHistory` | Limit opted-in temporal views to output-size history | — |
| `Quality::temporalScale` | Requires `Quality::photometric`. Use a photometric raster camera | `Quality::tracing`, `Quality::resolve`, `Quality::field` |
| `Quality::upscale` | Prepare optional upscaling; state reports the active fallback | — |
| `Quality::resolve` | Requires `Quality::photometric`. Stage raysynapse_stage_resolve for the primary view | `Quality::field`, `Quality::tracing`, `Quality::atmosphere`, `Quality::alternateRaster`, `Quality::outputPass`, `Quality::temporalScale`, `Pipeline::setTargets`, `Quality::outlineSamples`, `Quality::debugDraw` |
| `Quality::field` | Requires `Quality::photometric`. Stage raysynapse_stage_field or raysynapse_stage_field_graph for the primary view | `Quality::resolve`, `Quality::tracing`, `Quality::atmosphere`, `Quality::alternateRaster`, `Quality::outputPass`, `Quality::temporalScale`, `Pipeline::setTargets`, `Quality::outlineSamples`, `Quality::debugDraw` |
| `Quality::diffuseGrid` | Requires `Quality::photometric`. Use a photometric raster camera | `Quality::indirectSurfaces`, `Quality::tracing`, `Quality::bakedLight` |
| `Quality::diffuseDraws` | 1 to 2048 draws | — |
| `Quality::diffuseTextureMips` | Requires `Quality::diffuseGrid`. Reserve the grid for textured bounce | — |
| `Quality::bakedLight` | Requires `Quality::photometric`. Use a photometric raster camera | `Quality::diffuseGrid`, `Quality::indirectSurfaces`, `Quality::tracing`, `Quality::sampleCutouts`, `Quality::jointFiltering`, `Quality::differentialMotion`, `Quality::directionalRefinement` |
| `Quality::indirectSurfaces` | Register opaque rectangles and stage indirect light | `Quality::diffuseGrid`, `Quality::bakedLight`, `Quality::alternateRaster`, `Quality::separateCoverage`, `Quality::materialMaps`, `Quality::computeBend`, `Quality::fogTile`, `Quality::differentialMotion`, `Quality::sampleCutouts`, `Quality::jointFiltering`, `Quality::directionalRefinement`, `Quality::pageFilter`, `Quality::atmosphere` |
| `Quality::sunCascades` | One to four fitted cascades | — |
| `Quality::sunDistance` | Positive metres with sunCascades | — |
| `Quality::sunReach` | More metres than sunDistance | — |
| `Quality::sunCache` | Cache fitted sun shadows when the reserved pages fit | — |
| `Quality::sunPoolMiB` | Optional depth budget in MiB for fitted sun tiles | — |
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
| `Effects::recoverEdges` | Try native samples after cuts with 67% output history | — |
| `Effects::filterNormals` | Normal-footprint filtering | — |
| `Effects::continuousLighting` | Keep history across smooth edits | — |
| `Effects::seaLevel` | Requires `Quality::atmosphere`. Supply a baked atmosphere or leave seaLevel at zero | — |
| `Effects::atmosphereSteps` | Requires `Quality::atmosphere`. Supply a baked atmosphere or leave atmosphereSteps at 24 | — |
| `Effects::preciseShadowDepth` | Reflective map depth | — |
| `Effects::extendSunReceivers` | Use the directional reflective map | `Pipeline::setSunCascades` |
| `Effects::jointFiltering` | Requires `Quality::jointFiltering` and `Effects::filterNormals`. Reserve the integrated shader. Leave filterNormals unset or set it true | — |
| `Effects::exposedPeak` | Positive photometric peak | — |
| `Effects::finish` | Display finish | — |
| `Effects::outlines` | Requires `Quality::outlineSamples`. Reserve outlines with 1 or 4 samples and stage raysynapse_stage_outlines | — |
| `Effects::outlineMargin` | Metres from 0 to 1000 | — |
| `Effects::debugDraw` | Requires `Quality::debugDraw`. Reserve debug shapes and stage raysynapse_stage_debug_draw | — |
| `Effects::lastPass` | Your own drawing over the picture of the window | — |
| `Effects::cutaways` | Up to four soft holes | — |
| `Effects::recenter` | Temporal view with jitter | `Quality::atmosphere`, `Effects::measurement` |
| `Effects::firstPackedDraw` | Start in the packed dynamic suffix | — |
| `Effects::probes` | Requires `Quality::environment`. Supply a baked environment or clear the probes | — |
| `Effects::guardHistory` | Photometric raster | — |
| `Effects::exposure` | Requires `Quality::outputPass`. Stage output or use manual exposure | `Effects::measurement` |
| `Effects::ambientOcclusion` | Requires `Quality::ambientOcclusion`. Reserve the field or disable occlusion | — |
| `Effects::contactShadows` | Requires `Quality::contactShadows`. Reserve the shade or disable contact shadows | — |
| `Effects::rayShadows` | Requires `Quality::rayShadows`. Reserve the rays or disable them | — |
| `Effects::fog` | Requires `Quality::fogTile`. Reserve the grid or disable fog | — |
| `Effects::openSky` | Requires `Quality::openSky`. Reserve the sky and stage raysynapse_stage_open_sky, or leave its tier off | — |
| `Effects::weather` | Requires `Quality::weather`. Reserve the weather and stage raysynapse_stage_weather, or leave the weather clear | — |
| `Effects::groundWater` | Requires `Quality::weather`. Reserve the weather and stage raysynapse_stage_weather, or leave the ground dry | — |
| `Effects::weatherLook` | Requires Quality::weather | — |
| `Effects::screenReflections` | Requires `Quality::screenReflections`. Reserve reflection history or use default settings | — |
| `Effects::disableLobes` | Requires `Quality::lobes`. Leave disableLobes false on a plain pipeline | — |
| `Effects::scatterBlur` | Quality::scatterBlur reserves it. False draws the softer shadow edge | — |
| `Effects::diffuseLight` | Requires `Quality::diffuseGrid`. Reserve the grid programs and stage raysynapse_stage_diffuse_grid | — |
| `Effects::diffuseSamples` | 4, 8 or 16 area samples per emitter | — |
| `Effects::probeTracing` | Prefer hardware traversal for probes where available | — |
| `Effects::lightPoints` | Work out probe light and occlusion at every pixel, to compare | — |
| `Effects::indirectGrid` | One to eight cells per dimension | — |
| `Effects::resolve` | Requires `Quality::resolve`. Reserve a resolve program or leave it disabled | — |
| `Pipeline::setTerrainLayers` | Name terrain_layers in Quality::shaders | `Quality::computeBend`, `Quality::materialMaps`, `Quality::alternateRaster`, `Quality::atmosphere` |
| `Pipeline::paint` | Requires `Quality::hostPictures`. Reserve the pictures at construction | — |
| `Pipeline::setSunCascades` | Requires `Quality::shadowPages`. Reserve a page pool at construction | `Effects::extendSunReceivers` |
| `Pipeline::setShadowPages` | Requires `Quality::shadowPages`. Reserve a page pool at construction | — |
| `Pipeline::setTargets` | Fixed maps, no compute bend | `Quality::resolve`, `Quality::field`, `Quality::materialMaps`, `Quality::computeBend`, `Quality::alternateRaster` |
| `Pipeline::setIndirectSurfaces` | Requires `Quality::indirectSurfaces`. Reserve the indirect pass at construction | — |
| `Pipeline::setLights` | Supply validated local lights | — |
| `Pipeline::setBodyShade` | Supply capsules around characters on a photometric camera | — |
| `Pipeline::setVolumes` | Requires `Quality::volumes`. Reserve volumes at construction | — |
| `Pipeline::setOutput` | HDR requires outputPass | — |
| `Pipeline::setTriangleOrder` | CPU-visible geometry | `Quality::skinning`, `Quality::computeBend` |
| `Pipeline::edit` | No live material maps | `Quality::materialMaps`, `Quality::computeBend` |
| `Pipeline::setMaterialMaps` | Requires `Quality::materialMaps`. Reserve live material maps at construction | — |
| `Pipeline::selectRaster` | Preallocate alternateRaster | — |
| `Pipeline::selectViews` | Prepare temporalScale or screenReflections | — |
