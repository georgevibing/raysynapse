// SPDX-License-Identifier: MIT
// One row owns each switch. The renderer owns the constraints, the starter owns its defaults.
import { readFileSync, writeFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { table, rules, pipeline } from './raster-options.mjs';

const file = path => new URL('../' + path, import.meta.url);
const tiers = readFileSync(file('examples/starter/template/raster.hpp'), 'utf8');
const code = v => '`' + v + '`';
const rows = [
  // Linked task, guide, startup or opt-in, controls, limit and indicative cost.
  ['Light with physical materials','meshes','All','Q.photometric Q.environment E.environmentScale','Supply the environment for the life of the Pipeline. Its maps cost texture memory.'],
  ['Keep receding textures sharp','meshes#paint-and-texture','All','Q.anisotropy','Up to 16 samples. Lower it if texture reads slow a weak device down. textureStats().anisotropy is the value in use.'],
  ['Draw a sun shadow','sun-shadows','All','Q.shadowResolution E.center E.extent E.bias E.penumbra E.shadows','A 512² depth map takes 1 MiB. A single map follows the player and has finite reach.'],
  ['Keep the shadows of a place while bodies move','sun-shadows#let-bodies-move-without-drawing-the-place-again','Opt-in','Q.movingShadows','Pages of the sun and of lamps keep the depth of what stands still. A second layer doubles page memory, adding up to 192 MiB. DrawStyle::moves marks what moves without a skeleton. Read shadowStats().kept.'],
  ['Fit distant shadows','sun-shadows','Medium, High','Q.sunCascades Q.sunDistance Q.sunReach Q.sunCache Q.sunPoolMiB Q.pageSize Q.shadowPages P.setSunCascades P.setShadowPages','High reuses sun tiles with 192 MiB available. The browser and smaller budgets keep 24 MiB of cascades and far maps to 320 m. A few specks and a slight leak remain.'],
  ['Draw fine shadows where things touch','contact-shadows','Medium, High','Q.contactShadows E.contactShadows','The sun and up to four lamps with a shadow map, up to 6% of the height of the view, from what the picture shows. 4 bytes a pixel, 8 with lamps. The shadow map alone draws elsewhere. Read contactShadows() and contactLamps().'],
  ['Adapt to the room','exposure','Medium, High','E.exposure','Pass elapsed seconds. GPU metering and readback per view. A cut resets adaptation.'],
  ['Send highlights to the display','hdr-display','All if available','Q.outputPass P.setOutput','One output pass. SDR on unsupported displays. Check actual headroom on the panel.'],
  ['Spread bright highlights','finish#bloom-pyramid','Medium, High','Q.bloomPyramid E.finish','About 8.4 MB per view. Strength 0.06 is subtle. Subpixel lights still pulse.'],
  ['Blur what a lens leaves out of focus','game-optics','All, with a lens stop','Q.focusBlur','About 7 bytes a pixel and no time until a camera has a stop. A simpler filter draws without it.'],
  ['Sharpen a soft picture','finish#sharpen-the-picture','Opt-in','','Set Finish::sharpen, start at 0.5. Needs the output pass. Four more reads per pixel. Also raises grain and stair steps that are already there.'],
  ['Outline objects, also behind walls','outlines','Opt-in','Q.outlineSamples E.outlines E.outlineMargin','Draws the outlined objects once more, then three short passes over the part of the picture that holds them. Seven looks a frame. See-through surfaces hide nothing. Read outlineState.'],
  ['Trace shadows with rays','ray-traced-shadows','High','Q.rayShadows E.rayShadows','The sun and up to four lamps with a shadow map. About 30 bytes a triangle of the different meshes and 12 a pixel. Read rayShadows().','Rays, or shadow maps with contact shadows','Shadow maps with contact shadows'],
  ['See under roofs','cutaways','Opt-in','E.cutaways','A soft hole in marked objects around up to four places. No memory. Shadows and mirrors keep the whole roof. DrawStyle::cutaway marks what may open.'],
  ['Smooth motion while walking','lighting-motion','All','E.feedback','Use Sampling::temporal. History per view. Thin lines flash and 46 frozen results remain unmet.'],
  ['Rebuild a smaller scene','upscaling','Experimental','Q.upscale','Absent by default. Preparing Off allows menu changes. Read `upscaleState` for dimensions, samples and fallback. The game supplies signed files for either Windows runtime. See [DLSS limits](upscaling.md#limits).','Built-in FSR, optional DLSS or AMD runtime, or existing reconstruction','Built-in FSR, otherwise existing reconstruction'],
  ['Fill air with light','fog','Opt-in','Q.fogTile Q.fogSlices E.fog','Tile 16 adds 0.05 ms, tile 8 adds 0.11 ms. Beam edges soften in pans.'],
  ['Burn a fire and let it smoke','volumes','Opt-in','Q.volumes Q.volumeCells Q.volumeTechnique P.setVolumes','About 1 ms for one fire that fills the view, 30 MB each at the default cells. A weaker device draws fewer cells. No fire in mirrored views.'],
  ['Shade creases','ambient-occlusion','Opt-in','Q.ambientOcclusion E.ambientOcclusion','Medium 0.82–0.85 ms with the camera at every pixel. Belongs to the frame on screen at light points. Views that need every pixel are one frame late and trail behind close moving objects. Traced adds contact shadows to probe light from light points, one frame late, and draws as High without probes.'],
  ['Ground characters in shade','body-shade','Opt-in','P.setBodyShade','Fit capsules once per model, pass them every frame. 0.14 ms for eight people in view at 1080p, more with many lamps. At most 64 bodies.'],
  ['Reflect floors and glass','reflections','High with data. Mirrored floor opt-in','Q.screenReflections Q.reflectionTechnique Q.reflectionPlanes E.reflections E.screenReflections','Use High with one sample and a plane for moving objects off screen. Surfaces that can reflect draw once more. DrawStyle::reflects leaves one out. Read reflectionState for movingMirror and glassFallback. Plain native mirrors use stock history without lobes or marked widths. A reconstructed pane keeps local or sky light. Screen misses lose off-screen motion.'],
  ['Light from the scene','indirect-light','Medium and High','Q.diffuseGrid Q.diffuseDraws E.diffuseLight E.diffuseSamples E.lightPoints E.probeTracing','128 draws in their simpler versions and up to 2048 if reserved. Grid and mesh storage grow on demand. Allow up to 32.47 MiB including probes, or 68.47 MiB with 2048 draws, plus light points and temporary copies. [Sudden sun turns](progress.md#refresh-probes-after-a-sun-turn) refresh two levels temporarily. Traced occlusion adds their small contact shadows. Check diffuseLimited(). Automatic selects shared. Enhanced requests DXR for the surface grid on Windows. With probes, preferHardware requests DXR traversal with software fallback.','Probes, shared or DXR','Probes or shared'],
  ['Texture colour at indirect hits','indirect-light','Opt-in','Q.diffuseTextureMips','Experimental. Complete uncompressed albedo and metallic maps supply one colour per draw. Unsupported materials use factors.','Experimental','Experimental'],
  ['Return light from panels','indirect-light#keep-a-supplied-panel-list','Opt-in','Q.indirectSurfaces E.indirect E.bounceRadius E.indirectGrid P.setIndirectSurfaces','Supply blockers. At grid 2 with eight panels the camera took 0.754 ms. Missing walls leak. Contact jumps 64 codes against four.'],
  ['Coat car paint and lacquer','surfaces#car-paint-and-lacquer','With data','','One more highlight per light on coated surfaces. A browser and Vulkan draw the coat evenly when its maps cannot share a texture.'],
  ['Spread light under skin','skin','With data. Blur on Medium, High','Q.scatterBlur E.scatterBlur','The blur takes 33 bytes a pixel and up to 15 small passes in a view that shows skin. Elsewhere the shadow edge softens instead.','Blur or softer edge','Blur or softer edge'],
  ['Eyes','eyes','With data','','A second texture read and a longer light step where the iris shows. No pass or image. Elsewhere the eye draws as painted.','Bent light behind a cornea','Bent light behind a cornea'],
  ['Hair and fur','hair','With data','','A longer light step and sixteen shadow texels per light with shadow pages where hair shows. No pass or image. Elsewhere a brushed surface draws.','Two highlights and light through strands','Two highlights and light through strands'],
  ['Transmit glass, shade cloth and brush metal','surfaces#glass-cloth-and-brushed-metal','With data','Q.lobes E.disableLobes','Scene copy about 10.7 bytes/pixel. Transmission shadows switch at 0.5. A material with your own shader keeps them when you stage it with LOBES.'],
  ['Write surface shaders in TypeScript','shaders#use-it-in-typescript','Opt-in','','npx raysynapse shaders compiles .slang files into one file for the page. About 40 kB for the first shader and 10 for each more, compressed. At most 16.','No'],
  ['Displace a surface','shaders','Opt-in, staged by starter','Q.shaders','Stage the vertex program and bound displacement. Extra camera and shadow programs. Saves can exceed 2 s.'],
  ['Look behind a surface','shaders#look-behind-the-surface','Opt-in','','For water, haze and soft edges in your own shaders. One copy of the solid scene in views that show one, which glass shares, about 15 bytes a pixel. It finds solid surfaces alone.'],
  ['Paint pictures that surfaces read','painted-pictures','Opt-in','Q.hostPictures P.paint','Footprints, soot or a fog of war at one cost however many. 1 or 4 bytes a texel. Two pictures, for your own surface shaders alone.'],
  ['Start later visits sooner','shaders','Opt-in','Q.fixedMaterials','Materials must keep their shader, blending and sides. A new combination can hold the page for seconds.','No effect','Yes'],
  ['Shade pixels and update fields','fields','Experimental','Q.field Q.resolve E.resolve','Supply Slang for the primary view. Storage scales with field records and uploaded images.'],
  ['Draw hills from heights','terrain','Opt-in','','TerrainModel updates visible chunks. 0.07–0.27 ms added on the 1 km test. Steep faces stretch.'],
  ['Blend terrain layers','terrain#layers','Opt-in','P.setTerrainLayers','Supply terrain_layers and blend weights. 11 texture slots. No triplanar projection.'],
  ['Switch prepared profiles','game-api','All, internal selection','Q.alternateRaster P.selectRaster P.selectViews','A second raster profile is allocated up front. selectViews swaps history and reflection images between frames and compiles nothing.'],
  ['Sample geometry four times','lighting-motion','Opt-in','Q.sceneSamples','Use 4 in your own loop. More sample storage. A temporal edge can flash by 78 codes.'],
  ['Light only chosen objects','many-lights#light-only-chosen-objects','With scene data','','16 layers on lamps, the sun and draws. Shadows, probes and baked light ignore them.'],
  ['Light from many lamps','many-lights','With scene data','P.setLights','Upload light lists. Finite range and per-view selection.'],
  ['Bake bounce and lamp shadows','baked-light','Opt-in','Q.bakedLight','Supply values per vertex, or per draw with the side the light comes from. 12 bytes per vertex. Large Direct3D 12 scenes can share open lamp channels. Detail follows the mesh. Models with values per vertex draw from detail levels and not from clusters. Stage raysynapse_stage_baked_light last.'],
  ['Sample baked light','local-probes','Opt-in','Q.probeEnvironment E.probes','Supply a box and a matching prefiltered room atlas. A static bake cannot follow a moving lamp.'],
  ['Put a picture behind the scene','sky','Opt-in','Q.sky','Supply a panorama and the environment baked from it. Takes 43 MiB at 4096 × 2048. One picture per Pipeline.'],
  ['Draw a sky with clouds, storms and night','open-sky','Opt-in','Q.openSky E.openSky','State the sun, the clouds and the time each frame. Sets the sun and the light of the sky. 5 to 6 ms at medium and 1080p on a MacBook Air M5. Low draws coarser clouds. Read openSkyState().'],
  ['Rain and snow on the player','rain-and-snow','Opt-in','Q.weather E.weather E.groundWater E.weatherLook','Give the weather in units such as millimetres of rain an hour. Wet ground, puddles, shelter and snow that stays. A dry day draws nothing extra, the drops of 10 mm/h take about 1 ms or less at 1080p. Read weatherState().'],
  ['Draw a sky from altitude','weather','Opt-in','Q.atmosphere E.atmosphereSteps E.seaLevel','Perspective view within the shell. More integration steps cost more per pixel.'],
  ['Keep a wire visible','meshes#keep-a-wire-visible','Opt-in','','Scene::thin takes 32 bytes per vertex. Opaque fixed meshes or a rigid single-joint part. With one sample, flat strips can use split coverage. Closed rods stay opaque.'],
  ['Follow, blend and cut cameras','game-cameras','New games','','Runs on the CPU. Offer your cameras each frame and the highest priority wins. Keeps a whole fight in the picture. A wall check asks five rays a step.'],
  ['Film a cutscene','film-shots','All','','Runs on the CPU. Give each shot a few keys. Focus and motion blur cost time on the graphics card.'],
  ['Animate a rig','animation-graph','Starter robot','','Keep a controller per actor. Pose work grows with active layers and joints.'],
  ['Show expressions, blinks and gaze','faces','All','','The model brings shape keys or eye joints. Microseconds a face on the CPU. Small faces far away stop blinking.'],
  ['Move a mouth with a voice','speech','All','','From the sound alone, in any language. A file is listened to once, beside the game. Every voice can speak.'],
  ['Swing hair, tails and straps','swinging-parts','All','','Needs joints along the part. Stays out of the body and pushes nothing. Capes need cloth, which is to do.'],
  ['Repeat an imported assembly','meshes#repeat-an-imported-assembly','Opt-in','','Use instanceStatic before binding. Copies share geometry and surface data, with their own nodes and draws.'],
  ['Skin on the device','skinning','Opt-in','Q.skinning','Fixed setups can borrow rest vertices, share CPU and Direct3D 12 weights and pose straight into the scene. Direct3D 12 can share identical immutable shapes too. Compact weights take 32 bytes per row with up to four active slots, otherwise 48. Default and shared full weights take 64. WebGPU needs separate output for misaligned tails.'],
  ['Render another view','game-api','Opt-in','P.setTargets','Reserve render targets and retain histories per view. Each extra camera repeats its draws.'],
  ['Edit the scene','stage','All','P.edit','Synchronise changes before draw. Replacement may allocate and retire buffers. `Pipeline::limits()` gives the largest buffer: 4 GB on Windows, and what the adapter allows in a browser.'],
  ['Order triangles explicitly','game-api','Opt-in','P.setTriangleOrder','Supply a valid order for the mesh. Uploads scale with index count.'],
  ['Replace material maps','meshes','Opt-in','Q.materialMaps P.setMaterialMaps','Reserve RAYSYNAPSE_MATERIAL_MAPS. Extra descriptors, no simultaneous scene edits.'],
  ['Request ray shadows','game-api','Experimental','Q.tracing E.traceLocalShadows','Photometric automatic falls back to local pages. Read shadowTechnique(). Required DXR throws if unavailable.','DXR or pages','Pages'],
  ['Reverse depth','game-api','Opt-in','Q.reversedDepth','Match the view convention. No additional image allocation.'],
  ['Filter sun pages','sun-shadows','Opt-in','Q.pageFilter Q.directionalRefinement E.preciseShadowDepth E.extendSunReceivers','Select the page filter at creation. Extra taps or more precise receivers trade work for coverage.'],
  ['Test cutouts or separate coverage per sample','game-api','Experimental','Q.sampleCutouts Q.separateCoverage','Requires four samples. Coverage storage and shading use more bandwidth.'],
  ['Bend meshes in compute','game-api','Experimental','Q.computeBend','Supply a bend field and packed motion. Compute and additional buffers per update.'],
  ['Carry packed motion','game-api','Opt-in','Q.differentialMotion E.packedMotion E.firstPackedDraw','Match the packed tail to draw order. Motion uses previous vertex data.'],
  ['Filter surface normals and lights together','game-api','Experimental','Q.jointFiltering E.jointFiltering','Reserve the integrated shader. Requires filterNormals. Cost scales with shaded pixels.'],
  ['Limit temporal history memory','lighting-motion','Experimental','Q.temporalHistory','Use output for the smaller history, automatic for the finer one when it fits or surface to test stationary coverage. Check historyBytes.'],
  ['Reconstruct a temporal view','lighting-motion','Experimental','Q.temporalScale','Use one sample at native or 67%. Read temporalState for history size, radialCoverage and solidFallback. Direct3D 12 can defer target history until first use. At 50% narrow slats can disappear. Keep off for stock.'],
  ['Recover lit edges','lighting-motion','Experimental','E.recoverEdges','At 67% with output-size history, budget two native frames after a cut. Check for persistent highlights.'],
  ['Compare history filters','lighting-motion','Experimental','E.guardHistory E.recenter','Key 4 changes two controls together. Extra history taps do not solve the thin-line gate.'],
  ['Inspect lighting','frame-stats','Experimental','Q.benchmark Q.layerInspection E.measurement E.channel E.exposedPeak','Diagnostics and readbacks affect timing. Disable for play.'],
  ['Tune sampling','game-api','Opt-in','E.samples E.filterNormals E.continuousLighting','Cost depends on shading, samples and the active path. Measure with the same view.'],
  ['Load a Blender level','levels','Starter yard','','Set level in game.json. One GLB, authored lights and cameras. Import and upload on first use.'],
  ['Draw distant models with fewer triangles','lod','All','','Models from a file on a stage, animated ones when [imported for it](lod.md#animated-models-on-a-stage). Stage::detail sets the error, one pixel by default. Each shadow page picks its own version. Indices take about twice the memory.'],
  ['Draw scanned models and dense foliage','virtual-geometry','All','Q.virtualGeometry','Clusters picked on the graphics card, for models from 10,000 triangles, animated ones too, and plants in the wind. Detail and images can load from disk or a server while the game plays. Memory follows the scene, 25 to 232 MB of lists. 0 turns it off.','Clusters, or detail levels','Clusters, or detail levels'],
  ['Skip objects behind others','culling','All','Q.occlusionCulling','On by default with shadow pages. The picture stays the same. Uses the bounds of each draw. Objects below 128 triangles draw without a test.','Occlusion, or the view alone','Occlusion, or the view alone'],
  ['Import FBX, OBJ, USD, STL, PLY and VRM','import-support','All','','Converted once, when you build. The picture is the same as from a GLB. A level is a GLB.'],
  ['Compress maps','import-support','Packages','','UASTC transcodes once. BC7 or ASTC where supported. ETC2-only devices fall back to uncompressed maps.'],
  ['Hear keys, mouse, gamepads and touch','input','All','','Link RaySynapse::input and name the actions. Under 0.01 ms a frame and 35 kB in the browser. Browsers show a gamepad after its first button. Joy-Cons need Steam on Windows.','Window messages, raw input, XInput and PlayStation and Switch gamepads by HID','Page events and the Gamepad API'],
  ['Let players choose their controls','own-controls','All','','listen() waits for the next press, bind() swaps with an action that has it already, and save() writes only the changes. One control at a time, no chords.'],
  ['Record and replay input','input-recordings','All','','The same presses in the same steps when the frames take the same time. Up to 2 MB a minute. Keys that no action uses are left out.'],
  ['Find the way','navigation','All','','Link RaySynapse::navigation and give it the triangles of the level. Shortest ways, obstacles, doors, ladders, lifts, ships and crowds of dogs, people and giants, who also crouch and jump. 1,000 people take about 0.4 ms a frame, or 0.6 ms in a browser.','Ground built on threads','Ground built in small steps'],
  ['Fly and swim','flying','All','','Part of RaySynapse::navigation. Name the rooms of air or water. Short ways over roofs and through windows, and flocks that fly around each other. 500 birds take about 0.3 ms a frame, or 0.4 ms in a browser. Everybody can hover.','Air built on threads','Air built in small steps'],
  ['Save games and settings','saving','All','','Link RaySynapse::save and name what belongs to a type. Slots, autosaves, pictures and older versions. Under 2 ms a frame while it saves. A browser may delete what a site stores.','Files, on a thread','Browser storage, in small steps'],
  ['Bodies that fall and collide','physics','All','','Link RaySynapse::physics. 1,000 bodies in one restless pile take about 2 ms a step on one core. 200 kB in the browser. The same run gives the same result on both.','Threads','One thread'],
  ['A character that walks','walking','All','','Part of RaySynapse::physics. Stairs, slopes, lifts, crouching, ladders and shoving. Under 0.01 ms a step.'],
  ['A character that falls','ragdolls','All','','Part of RaySynapse::physics. Flinches, falls and gets up. 15 limbs, limits from your clips. Fifty falling take about 1.2 ms a step.'],
  ['Cars, bikes and tanks','vehicles','All','','Part of RaySynapse::physics. Engine, gears, brakes, grip by material, trailers. About 0.01 ms a step each.'],
  ['Things that break','breaking','All','','Part of RaySynapse::physics. You cut the pieces. One body and one object while it is whole. Breaking 24 of 1,000 pieces off takes 0.1 ms, all of them 0.4 ms. No dents and no bending.'],
  ['Things that float','floating','All','','Part of RaySynapse::physics. You draw the water and give its waves. Currents, splashes, boats and swimmers. 1,000 things that float take 0.1 ms a step, 0.2 ms with waves. A ship makes no waves.'],
  ['Save the physics and go back','physics-saves','All','','Part of RaySynapse::physics. The world goes on exactly as it did. 1,000 moving bodies take 0.3 ms to save and 0.2 ms to load, and 560 kB in a file that works on both.'],
  ['Play sounds','sound','All','','Link RaySynapse::sound and supply the files. Mixes beside the game. A second of stereo takes 192 kB. Browsers wait for the first click or key.','WASAPI','AudioWorklet'],
  ['Place sounds in the world','sound-space','All','','Pass a place and the camera. Distance, direction, air, cones and Doppler. 64 moving sounds take 0.15 ms of every 21 ms with headphones. Browsers do not tell headphones from speakers.','Headphones, stereo, 5.1 or 7.1','Headphones, stereo or 5.1'],
  ['Mix music, speech and effects','sound-mix','All','','duck() turns music down under speech. Saved mixes blend. hold() keeps a crowd of sounds from pressing the rest down. level() brings files to one loudness. A limiter and a loudness meter take 0.01 ms of every 21 ms.'],
  ['Play many sounds at once','sound-voices','All','','512 at once by default, of which the 64 most important are mixed. The rest go on in silence and come back in time. Priorities, and limits for a sound or a group.'],
  ['Echo and walls','sound-rooms','All','','Name boxes that echo. Zones blend as the listener moves. The game answers what stands between a sound and the player. 0.04 ms of every 21 ms and 0.6 MB.'],
  ['Music that follows the game','music','All','','music() changes to another piece on the beat, the bar or the end. Layers stay in step. Files over 20 seconds are read while they play, 16 of them at once by default.'],
  ['Sounds that feel alive','sound-feel','All','','play("step") takes step1, step2 or step3 and never the same twice in a row. vary() changes pitch and volume a little. drive() lets loops follow a value such as the revs of an engine.'],
  ['See and fix sounds','sound-tools','All','','why("alarm") says in one line why a sound is silent. voices() lists all that plays with level and distance. A file saved in sounds/ is heard in the running game.'],
  ['Draw text','text','All','','Pack your fonts and provide glyph coverage. Glyph atlases cost texture memory.'],
  ['Write in any script','text#write-in-any-script','All','','Link RaySynapse::shaping and supply a font for each script. Arabic, Hebrew, the scripts of India, Thai, Khmer and more. 103 kB in the browser. No colour emoji and no vertical text.'],
  ['Draw a HUD that turns, sweeps and glows','display#turn-sweep-and-light-up-the-hud','All','','Give a rectangle, sprite or view a HudStyle. 96 bytes for each quad on screen. Supply the smaller levels of a picture that is drawn small.'],
  ['Show a live view in the HUD','display#show-a-live-view-in-the-hud','All','','A character in an inventory, a portrait or a mirror over a window that draws as before. One more view of its scene. Opaque background. Uses the bounce light of the window, or none.'],
  ['Leave large textures in the pack','loading#leave-large-textures-in-the-pack','Direct Pipeline','','Set ReadOptions::deferTextureBytes for a fixed scene. Save CPU memory and reread the pack at each upload.','Yes','Keeps owned bytes'],
  ['Stream a level','streaming','Opt-in','','Set a resident budget. Include in-flight and replacement uploads.'],
  ['Drive a game with an agent','agents','Developer tools','','Use ./dev check --all --json in C++ and npx raysynapse shot in TypeScript. Both take pictures and say what looks wrong. Rebuilds cost time. GPU-free Linux play is unavailable.'],
  ['Draw shapes and words in the world','debug-draw','Opt-in','Q.debugDraw E.debugDraw','Lines, solid shapes and names for whoever makes the game, dimmed behind walls. One draw for all of them, 48 bytes for each line or triangle. Up to 65,536 a view. Nothing without shapes.'],
  ['See the layers of a picture','picture-layers','Developer tools','','Show colour, roughness, light, shadow maps, texture levels, overdraw or broken numbers alone, by name or with a key. Nothing while off. Ray tracing has the layers of the light only.'],
  ['Find what makes a frame slow','profiler','Opt-in','','Times of the game and of every pass, what holds the frame back, and why it stuttered. On the screen, in code and as a file for a timeline viewer. Browsers round to 0.1 ms.'],
  ['Change the game while it runs','console','Opt-in','','A console with your settings and commands over the picture, and a log. The same lines work from a script. No keyboard on a touchscreen.'],
  ['Know why the graphics card failed','graphics-failures','Developer tools','','The reason in words and the steps that were running. Browsers do not tell the step, so there the last frame is named. Mistakes go to the log.'],
  ['Look back at what just happened','look-back','Developer tools','','Pause and go back frame by frame through the debug shapes, values and notes of the last twenty seconds.'],
  ['Draw your own tools over the picture','own-panels','Developer tools','E.lastPass','An object of yours draws last in each frame, for example the panels of Dear ImGui.'],
  ['Record a frame for RenderDoc or PIX','frame-capture','Developer tools','','One call or console command records a frame on Windows. The steps have the names of the profiler.'],
  ['Pause the game and look at one thing','pause-and-inspect','Developer tools','','Pause, single steps and slow motion. Point at an object to read its model, part, triangles, material and images.'],
  ['Check if a change made it slower','measure','Developer tools','','`./dev measure` plays two builds in turns and names the part of the frame that grew. Chromium in the browser.'],
  ['See what fills the memory','memory','Developer tools','','Live graphics allocations by name. Windows also reports process, heap, transfer and adapter counters where available. Browser sizes are estimates.'],
  ['Count what each camera draws','frame-stats','Opt-in','','Draws, triangles and target memory on the processor. A cap for the frame rate.'],
  ['Run particles','fx','Opt-in','','Use an explicit particle budget. Simulation and draw costs scale with live count.'],
];

const prefix = { Q: 'Quality', E: 'Effects', P: 'Pipeline' };
const expand = key => prefix[key[0]] + '::' + key.slice(2);
export function featureMatrix(source = rules, header = pipeline, starter = tiers) {
  const options = table(source, header).split('\n').slice(2).map(row => row.split('`')[1]);
  const owned = rows.flatMap(r => r[3] ? r[3].split(' ').map(expand) : []);
  for (const key of options) if (!owned.includes(key)) throw Error('Missing feature row for ' + key);
  for (const key of owned) if (!options.includes(key) || owned.indexOf(key) !== owned.lastIndexOf(key))
    throw Error('Unknown or repeated feature control ' + key);
  const levels = starter.match(/inline constexpr Level levels\[\]\{([^;]+)\};/)?.[1].replace(/\s/g,'');
  if (levels !== '{512,0,false,0,128,0,0,0,false,{},History::output},{1024,.06f,true,3,1024,40,0,.01f,false,{},History::output,true,320},' +
    '{2048,.06f,true,4,1024,80,0,.01f,true,{},History::automatic,true,320,true}' ||
      !starter.includes('switchQuality = false'))
    throw Error('Starter tiers changed. Check the matrix and activation examples.');
  const result = ['| Task | D3D12 | WebGPU | Starter / status | Fields or calls | Cost and limit |','|---|---|---|---|---|---|'];
  for (const [name, guide, state, keys, notes, win='Yes', web='Yes'] of rows) {
    const controls = keys ? keys.split(' ').map(k => code(expand(k))).join(', ') : 'See guide';
    result.push('| ['+name+']('+guide.replace(/(#|$)/,'.md$1')+') | '+win+' | '+web+' | '+state+' | '+controls+' | '+notes+' |');
  }
  result.push('', '## Pair restrictions', '',
    'The renderer checks both construction and draw state. This list uses the same direct exclusions and requirements. A dash means no direct exclusion in that rule. A combination can still require staging, particular scene data or a supported device. See [the full contract](game-api.md#which-features-work-together).','',table(source,header));
  return result.join('\n');
}

export function update() {
  const path = file('docs/features.md');
  const current = readFileSync(path, 'utf8').replaceAll('\r\n','\n');
  const marker = '<!-- generated features -->';
  if (!current.includes(marker)) throw Error('Missing matrix marker');
  const expected = current.split(marker)[0] + marker + '\n\n' + featureMatrix() + '\n';
  return { path, current, expected };
}
if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const { path, current, expected } = update();
  if (process.argv[2] === '--write') writeFileSync(path, expected);
  else if (current !== expected) throw Error('Run node tools/features.mjs --write');
}
