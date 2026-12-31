# Changelog

Notable changes to the RaySynapse developer preview are recorded here.

## [Unreleased](https://github.com/georgevibing/raysynapse/compare/v0.1.0-alpha.14...HEAD)

### Changed

- Most effects are one source for Direct3D 12, Vulkan and WebGPU now. The public calls stay. Headers inside `device/d3d12`, `device/vulkan` and `device/webgpu` that only the renderer used are no longer installed. A host that included `webgpu/field-copies.hpp` sets `FieldFrame::copy` and calls [`Pipeline::pollField`](docs/fields.md) instead.
- On Direct3D 12 [`ParticleBatch`](docs/particle-batch.md) is part of `engine::device`. Link that library if you used the header alone. An unresolved symbol of the class means that it is missing. New collision rules and moving poses go to the graphics card with the next `run`.
- On Vulkan [virtual geometry](docs/virtual-geometry.md), [rain and snow](docs/rain-and-snow.md) and [debug shapes](docs/debug-draw.md) no longer make a view wait for all other views. A [pixel shader of your own](docs/fields.md) no longer does either, and it takes 16-bit images with several levels.
- On Vulkan a crowd that can grow keeps room for more [skinned characters](docs/skinning.md), as on Direct3D 12 and WebGPU. A new one joins without a wait for earlier frames. This takes up to twice the memory of the skinning buffers.
- `setOutput`, `setTargets`, `setMaterialMaps`, `setTerrainLayers`, `paintTerrainLayers` and `paint` throw at once on every graphics API when the [pipeline can draw no more](docs/graphics-failures.md#go-on-after-a-failure). Some of them passed on Direct3D 12 or in a browser, and the next draw failed. Vulkan and the browser say `Enable a field program before polling a field copy` when a game polls a copy without a field program, and Vulkan names the three settings that a scene edit needs.
- Pictures that Vulkan saves are PNG files of about a tenth of the size. Those of Direct3D 12 are about four times larger than before. The pixels are the same. A [recording](docs/frame-capture.md) that you ask for while RenderDoc records is refused on Direct3D 12 too.
- On Vulkan [virtual geometry](docs/virtual-geometry.md) names the same reason as in a browser when a device has too few resources for it.
- On Vulkan a still view builds nothing for [ray-traced shadows](docs/ray-traced-shadows.md), and a scene edit drops only the ray trees that it touches. Every frame updated all visible bodies before.
- The memory report of Direct3D 12 names the images of a view as a browser does, for example `Camera light` and `Picture history`.
- When the graphics card or the budget has no room for FSR, the `detail` of the [upscaling](docs/upscaling.md) state has the same wording on Direct3D 12, on Vulkan and in a browser. The reason codes and the name of the active technique did not change.
- The [profiler](docs/profiler.md) gives nearly every pass the same name on Direct3D 12, on Vulkan and in a browser. If a script of yours looks for the old names, change these:

  | API | Before | Now |
  |---|---|---|
  | Vulkan | `Sky light` | `Open sky`, `Clouds and their light`, `Light of the open sky` |
  | Vulkan | `Deformation` | `Skinning` or `Bend` |
  | Vulkan | `Weather` | `Weather`, `Shelter`, `Heights of shelter`, `Shade of lightning` |
  | Vulkan | `Fog` | `Fog`, `Far air` |
  | Vulkan | `Visibility depth` | `Depth` |
  | Vulkan | `Recover clusters` | `Depth pyramid`, `Pick clusters again` |
  | Vulkan | `Occlusion culling` | `Depth pyramid`, `Look for hidden objects` |
  | Vulkan | `Ray shadows` | `Shadow rays` |
  | Vulkan | `Subsurface scattering` | `Scattering surfaces`, `Scattered light` |
  | Vulkan | `FSR 3.1` | `Upscale compose`, and a name for each step of FSR that starts with `fsr31` |
  | Vulkan | `Upscale finish`, `Spatial upscale` | `Upscale spatial finish` |
  | Vulkan | `Resolve`, `Resolve and output` | `Temporal resolve`, `Exposure`, `Bloom pyramid`, `Output` |
  | Vulkan, Direct3D 12 | `Thin foreground` | `Thin foreground`, `Depth-tested foreground` |
  | Vulkan | No name of their own | `Upscale masks`, `Focus blur`, `Move drops`, `Drops` |
  | Direct3D 12 | `Transmissive` | `Transmission` |
  | Browser | `Transmissive and transparent` | `Transmission`, `Transparent` |

- `ParticleInput` and `ParticleFlow` of the native [particle batches](docs/particle-batch.md) are names of types that Direct3D 12 and Vulkan share now. Code that uses them stays as it is. If you declared one of them ahead as a `struct`, include `d3d12/particles.hpp` or `vulkan/particles.hpp` instead, because that declaration no longer compiles.

### Fixed

- Direct3D 12 and Vulkan give back the upload memory of a large load after 300 submissions, and a part above 16 MB as soon as the graphics card has read it. They kept it until the program ended.
- On Direct3D 12 a resolve of your own that you turn off with `Effects::resolve.enabled` gives way to the stock one, as on Vulkan and in a browser.
- On Direct3D 12, sparks outside of the box of their [fire](docs/volumes.md) were too dark.
- In a browser with [upscaling](docs/upscaling.md), a new set of [render targets](docs/display.md) no longer restarts the history of the window, which could show as a short flicker when a monitor or a portrait opened.
- Too little memory for the layer of smoke stopped the frame on Direct3D 12 and broke it in a browser. The fire now has fewer cells or is left out, and `VolumeState::reason` says so.
- In a browser without memory for a larger window, the window stayed empty. It [goes on with the scene of the earlier size](docs/graphics-failures.md#resize-without-memory-in-a-browser) now, scaled, and `OutputState::imagesReason` says why.
- In a browser with [upscaling](docs/upscaling.md) on, a window that a player dragged was empty at almost every size. It [shows the scene of the earlier size](docs/graphics-failures.md#resize-without-memory-in-a-browser) now, scaled, until the upscaler is ready for the new one.
- A floor, wall or card without thickness sent no [bounce light](docs/indirect-light.md) to what is near it with `DiffuseLight::shared`, `automatic` or `low`. It does now, so rooms built from flat surfaces become brighter and take on more colour with these settings.
- On Vulkan the [picture layer](docs/picture-layers.md) `clusters` showed every mesh in grey. It has a colour for each cluster now, as on the other two.
- On Vulkan the [picture layer](docs/picture-layers.md) `overdraw` counted blended surfaces twice in a scene with smoke.
- On Direct3D 12 with [upscaling](docs/upscaling.md), the solid rest of objects with [thin parts](docs/meshes.md#keep-a-wire-visible) drew without the sharper textures that other surfaces get.
- On Vulkan with [upscaling](docs/upscaling.md), a moving surface behind a [small far lamp](engine/device/README.md#filter-a-distant-luminous-sphere) lost its motion around that lamp.
- On Direct3D 12 and in a browser a [small far lamp](engine/device/README.md#filter-a-distant-luminous-sphere) with a [shader of your own](docs/shaders.md) blended like glass. It draws as a lamp without one does now.
- Direct3D 12 [keeps the window drawing](docs/graphics-failures.md#go-on-after-a-frame-without-memory) at its old size when the graphics card has no memory for the new one. While the size changes, both sets of images exist: about 79 MiB more at 1920 x 1080, about 200 with four samples, plus reflections. The window of a forward `Device` does the same.
- A game can start with an empty scene and add its [first mesh](docs/meshes.md) with `Pipeline::edit`. Direct3D 12 stopped with `Invalid material bindings` and a browser with `Invalid instance buffer extent` when the pipeline was made. Vulkan already drew it. `Tracing::required` still needs geometry at the start and says so.
- A forward `Device` with [`Config::gpuCulling`](docs/culling.md#cull-forward-draws-on-the-gpu) starts with an empty scene, or with more draws than the graphics card tests, on Direct3D 12 and in a browser too: the processor culls, as on Vulkan, and the new `Device::cullingReason()` says why.
- In a browser and on Vulkan one compressed image for both [sheen or specular maps](docs/surfaces.md#limits) of a material no longer costs the coats of the scene their maps.
- On Direct3D 12 a HUD that finds no memory no longer costs the forward `Device`. The recorded views stay, and the next `present()` shows them.
- On Direct3D 12 the software adapter could crash when a game destroyed its pipeline after a [lost device](docs/graphics-failures.md#go-on-after-a-failure).
- In a browser, water and other surfaces whose [shader looks behind them](docs/shaders.md) stayed without [traced reflections](docs/reflections.md) when a player turned those on during play.
- In a browser with [upscaling](docs/upscaling.md) and glass in view, [traced reflections](docs/reflections.md) could show wrong colours for one frame after the browser prepared a new material.
- On Vulkan a scene edit with two kinds of [baked light](docs/baked-light.md) at once is refused before it uploads a picture. The last scene stayed before too, but the pictures were uploaded for nothing.
- `--debug` on Vulkan stopped at the first frame on a computer where another product had left a broken layer entry. That is a warning now.

## [0.1.0-alpha.14](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.14) · 2026-12-30

### Added

- RaySynapse supports [native Vulkan](examples/vulkan/README.md) for C++ games on Windows, Linux and Android. Use `-DENGINE_VULKAN=ON` in a separate build. The earlier `ENGINE_EXPERIMENTAL_VULKAN` name still works. Windows defaults to Direct3D 12 and browsers use only WebGPU. [Device coverage](docs/devices.md#where-it-runs) includes Windows hardware and Linux software rendering. Physical Linux GPUs, Android and HDR displays still need testing.
- Native games can [stream texture levels](engine/assets/README.md#stream-pack-mip-levels-in-stage) from existing packs. Set `ReadOptions::streamTextureBytes` to load coarse levels first and let Stage request finer detail.
- [GPU skinning](docs/skinning.md) can share compact weight rows and write poses directly to scene storage. `Pipeline::directSkinning()` reports the active path. `Scene::compactBaked()` packs repeated baked lighting without loss. Call `expandBaked()` before appending geometry or accessing `scene.baked` directly.
- Optional experimental Windows [DLSS and AMD runtime upscaling](docs/upscaling.md#package-a-finished-windows-game) behind `ENGINE_ENABLE_STREAMLINE` and `ENGINE_ENABLE_FSR_SIGNED`, using game-supplied signed files in `Config::vendorUpscaling` with automatic fallback to built-in FSR and earlier reconstruction. `./dev package --windows --upscale-runtime` checks complete NVIDIA and AMD sets, records their signed versions and hashes automatically, and keeps the previous package if any check fails. DLSS met the [image quality check](docs/engineering/upscaling.md#windows-dlss) in 2 of 12 sequences on a GeForce RTX 4090. It remains off by default. The integrated AMD runtime still needs hardware testing.

### Changed

- Rebuild C++ clients when upgrading from alpha 13. In positional `gpu::Finish` initializers, insert `false` immediately before `bloomFilter` for the new optional `luminanceShoulder` field, or use a named initializer. The new `trimSunCasters` and `groupSunTexels` settings in `render::shadows::Options` default to off.
- Restage shaders from a clean directory. Use `engine_stage_skinning` for all three weight layouts. Stage `engine_stage_diffuse_grid` with `engine_stage_ambient_occlusion` for probe and contact shaders and reset the probe field after replacement. [Linear atmosphere output](docs/display.md) needs both `engine_stage_output` and `engine_stage_atmosphere` on the same target.
- Direct3D 12 shares identical owned 2D textures until edited. Probe lighting reacts to blocker changes and limits light leaking from the sky.
- [Animated models](docs/virtual-geometry.md#animated-models) draw from virtual geometry in a browser too, where that is faster than their simpler versions. Import a model with `--no-virtual-geometry` to keep a web game's download small.

### Fixed

- Cached [sun shadows](docs/sun-shadows.md) track streamed geometry while the tiles warm up. A caster outside the camera view can now update its shadow as finer geometry arrives.
- [Cloud shadows](docs/progress.md#vulkan-depth-reuse-and-cloud-shadows) now round consistently in the Direct3D 12 and Vulkan sky passes. Vulkan avoids redundant depth writes after a complete camera depth pass.
- Traced contact at light points contributes on the first frame and after camera cuts.
- A browser without memory for [virtual geometry](docs/virtual-geometry.md#when-it-fails) or [occlusion culling](docs/culling.md#when-it-fails) draws the picture without them, and `reason` says so. The frame used to be lost, and nothing said why.

## [0.1.0-alpha.13](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.13) · 2026-12-29

### Added

- High on Windows can [reuse sun shadows](docs/sun-shadows.md#reuse-shadows-while-the-camera-moves) for a still sun while the camera moves. With 192 MiB available, Direct3D 12 keeps the shadows in tiles. Fitted cascades draw for a moving sun, on smaller budgets, on Medium and Low, and in the browser. `Quality::sunCache = false` forces cascades and `Pipeline::shadowStats()` reports which path drew and why.
- Experimental [upscaling](docs/upscaling.md) with FSR 3.1.6 built in, on Windows and in the browser. The renderer draws a smaller scene and rebuilds it at the screen's size, with a mode and a technique to offer in a menu, in C++ and TypeScript. It is off by default, and a combination that FSR cannot draw keeps the earlier reconstruction and says why.
- `PictureLayer::clusters` shows each cluster of [virtual geometry](docs/virtual-geometry.md) in its own colour and draws from triangles or detail levels in grey, on Windows and in the browser. See [picture layers](docs/picture-layers.md).
- Experimental [hardware ray tracing for bounce-light probes](docs/indirect-light.md#try-hardware-tracing-for-probes) (`Effects::probeTracing = ProbeTracing::preferHardware`) on Windows with DXR 1.1. Software probes stay the default and draw everywhere else, and `Pipeline::diffuseLight()` reports `hardwareProbes` or `probes`.
- Experimental [texture colour for indirect light](docs/indirect-light.md#limits) (`Quality::diffuseTextureMips`), off by default, so secondary probe hits use the average albedo and metallic map of each draw instead of its material factors alone.
- Experimental [separate visibility for one rectangular light](docs/ambient-occlusion.md#try-one-rectangular-light) under `-DRAYSYNAPSE_EXPERIMENTAL_PANEL_GI=ON`, off by default.
- [Leave large textures in the pack](docs/loading.md#leave-large-textures-in-the-pack) (`ReadOptions::deferTextureBytes`) on fixed scenes to keep CPU memory smaller between uploads, and let fixed [GPU skinning](docs/skinning.md#share-the-scenes-rest-pose) setups borrow the scene's rest vertices with `Skinning::Rest::scene`.

### Changed

- [Bounce light](docs/indirect-light.md#cost) grows its grid and triangle storage on demand instead of reserving the full allowance up front, and [traced contact shadows](docs/ambient-occlusion.md#cost) size their scratch buffer for the active ray path. On Direct3D 12, neighbouring light points share decoded surfaces within each group.
- After an abrupt change in sun direction, [probe bounce light](docs/indirect-light.md#turn-it-on) refreshes two levels per draw for 16 draws so shaded interiors catch up sooner. Rapid long camera cuts refill nearby probes first.
- **Restage diffuse grid shaders when upgrading.** Probe bounce light now uses `diffuse-snapshot` (and `diffuse-field-trace` on Windows for optional hardware probe rays). `engine_stage_diffuse_grid` builds and copies both; games that stage grid shaders by hand must include them.
- `animation::Player::bindPose` skips CPU skinning buffers for palette-only playback, and Direct3D 12 bounds large scene and initial skinning staging uploads instead of staging a whole buffer at once.
- `./dev package` streams desktop and web game archives in bounded blocks and writes [ZIP64](examples/starter/README.md#share-it) when a game exceeds classic ZIP limits, instead of holding the whole archive in memory.

### Fixed

- On Windows a game goes on when the [graphics card has no memory](docs/graphics-failures.md#go-on-after-a-frame-without-memory) for one frame. That frame still throws, and the error now names what was missing. Before, a refusal for a new body, a painted picture, a fire, fog, clouds or rain meant that no later frame could draw.
- In a browser, [contact shadows](docs/contact-shadows.md) with `Quality::reversedDepth` darkened every lit surface against the sun and dropped lamp contact shadows. The browser pass now plans its view after reversing depth, as Direct3D 12 already did.
- [Probe bounce light](docs/indirect-light.md#light-a-level-with-probes) no longer lets sky light leak into closed rooms, no longer carries light across long camera cuts into a dark room, repeats identically from run to run on Windows and in the browser by freezing the previous light field during updates, and no longer flickers stationary probes across ray phases.
- Turning [probe bounce light](docs/ambient-occlusion.md#contact-shadows-for-probes) off in a view with traced contact shadows now falls back to high screen-space contact instead of leaving tracing stuck.
- On Windows the clouds of an [open sky](docs/open-sky.md) could look slightly different from one start of a game to the next. Now they look the same at every start.
- With [virtual geometry](docs/virtual-geometry.md) at very fine detail, `stage.detail(0.1)` or less, models of a large crowd could be missing for a moment or turn into large shards. Now each of them is always there, at first with less detail.
- On Windows with `--software` and four scene samples, temporal resolve no longer hangs or draws broken pixels.

## [0.1.0-alpha.12](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.12) · 2026-12-27

### Added

- [Faces that live](docs/faces.md). `face->set("happy", .7f)` shows an expression on top of whatever the body plays. Characters blink, look at what you name with eyes and head, and their eyes never stand quite still. Shape keys with the names of ARKit and VRM avatars work at once.
- [Speech](docs/speech.md). The mouth follows a recorded voice. The shapes come from the sound alone, so any language will do and there is nothing to prepare.
- [Hair and straps that swing](docs/swinging-parts.md). Name the joint where a ponytail, an ear, a tail or a strap starts. It follows the body, takes wind and stays out of the body.
- `.vrm` avatars keep their expressions, gaze and swinging parts. A model with a skin and shape keys keeps its joints without a clip, and `--animated` keeps any skeleton.
- All of it is in TypeScript too: `hero.face`, `hero.swing` and `sounds.mouth(voice)`.
- [First Words](examples/first-words/README.md), a small scene with all of the above. A woman walks up a boardwalk at sunset, looks at you, smiles and speaks. [Play it](https://raysynapse.com/first-words/).
- [A sky with clouds, storms and night](docs/open-sky.md). Say where the sun stands, how much cloud there is and what time it is. The sky is drawn from that and lights your level: reflections, fog, light that bounces and the shade of the clouds on the ground. With sunsets, moon, stars and the Milky Way, in the browser and on Windows. Air, clouds, light and colours can all be set, and the starter has seventeen skies to begin with.
- Thunderstorms. A storm has a place, a size and an age, and its lightning lights the land, the walls and the wet street. `render::thunder` says where and when to play each clap. With `flashes = 0` it has none.
- [Rain, snow and wet ground](docs/rain-and-snow.md). Give the weather in millimetres of rain an hour. Drops, splashes, puddles, wet streets that mirror the sky, and snow that stays. Under a roof it is dry.
- Sky and weather are in [TypeScript](docs/typescript.md#set-the-sky-and-the-weather) too. Their shaders load only when a game asks for them.

### Changed

- [Ray-traced shadows](docs/ray-traced-shadows.md#cost) of a crowd cost less. A character far enough away casts from one of its simpler versions, chosen so that its shadow stays within a pixel wherever it falls. A frame with thirty detailed characters takes 3.8 ms on an RTX 4090 instead of 5.9, and 5.9 instead of 7.4 with the nearest one 4 m away. Characters close to the camera cast from every triangle, as before.
- The first build of a new game may take 20 minutes instead of 5 before `./dev` stops it, for slow computers. If that is not enough, it says how far it got and goes on from there the next time. A game that hangs is still stopped after 90 seconds.
- [GPU skinning](docs/skinning.md) sends only the vertices of a moving face, with `animation::morphRuns` and the new `runs` of `Skinning::reshape`. It used to send the whole body.
- Shadows of [animated models from virtual geometry](docs/virtual-geometry.md#animated-models) now come from its pieces too, on Windows without ray-traced shadows. The small dark dashes on their cloth are gone. A town with 24 characters near the camera draws a frame in 1.6 ms on an RTX 4090 instead of 2.1, and one character costs what it did.
- [Virtual geometry](docs/virtual-geometry.md) draws in a game with [baked light](docs/baked-light.md). It was off for the whole game before. Characters and copies that take one baked value for the draw come from its pieces, and so does every model without baked light of its own. A model with values for its vertices keeps its detail levels, and `virtualGeometry().reason` counts them.
- On Windows a game without [ray-traced shadows](docs/ray-traced-shadows.md#cost) no longer pays for them. In alpha 11 its scene pass takes 2 to 5% longer than it has to. A game that reserves them and copies its shader files by itself now also needs those that start with `rays-` and `bare-rays-`, which `engine_stage_ray_shadows` builds. Without them the pipeline refuses and names the missing file.
- [Virtual geometry](docs/virtual-geometry.md) takes up to 0.13 ms less of the graphics card in a browser, most where little stands behind something else. The picture stays the same.

### Fixed

- With `--software`, which draws on Windows without a graphics card, a game with skin, glass, cloth, hair or car paint could hang or draw them broken. They now [draw as plain surfaces](docs/surfaces.md#limits) there, and the log and `Pipeline::plainLobes()` say so. Graphics cards were never affected.
- With [ray-traced shadows](docs/ray-traced-shadows.md#limits) large areas of ground could turn dark and flicker kilometres from the origin of the world, and characters could have dark patches. The starter turns these shadows on at High. The ground is now right in all our tests, up to 32 km at eye height and up to 8 km from high up.
- With `--software`, ray-traced shadows could now and then end a game on Windows. The processor reads behind the end of small buffers, and there is now room for that. Graphics cards were never affected.
- A game in the browser could stop with a memory error when the browser refused one of its shaders. It now goes on. This goes for C++ games and for the TypeScript package.
- When the graphics driver refuses a shader in a browser, the game now [says which one](docs/graphics-failures.md#when-it-fails) and goes on, with a fuller shader or without its surfaces. `Pipeline::programState()` and `renderer.stats.programs` tell your game.
- **Browser games with a build of their own** should link with [`-sSTACK_SIZE=1048576`](engine/device/webgpu/README.md#browser-startup-and-lifetime), as the starter does. The settings of a frame have grown, and Emscripten's 64 KB of stack can be too small for them. The viewer and all examples now have it too.
- The Conan recipe leaves out the test files of HarfBuzz. Their long names stopped the build on Windows in a folder with a long path.
- With four samples, sun shadows left dark specks at the edges of triangles on hills and other curved ground. Nearly all of them are gone.
- A build on Windows failed with "The system cannot execute the specified program" when a game had several hundred shader programs, as one with many materials under a sky has. They are now copied a hundred at a time.
- With very fine detail, `stage.detail(0.02)` in our tests and not 0.25, a part of a shadow from [virtual geometry](docs/virtual-geometry.md) could be missing for a few frames. The shadow is now coarser for that time. If a part is missing all the same, `virtualGeometry().full` stays true until that shadow is whole or gone.
- In a browser the shadows of dense models from [virtual geometry](docs/virtual-geometry.md) were too coarse in the first frame that drew them. They now begin with the detail of every other frame.
- Shape keys now count as motion for [bodies posed on the graphics card](docs/stage.md#pose-crowds-on-the-gpu). The renderer used to see only the joints move. In our test scene the picture that is smoothed over frames comes a little closer to the one without smoothing.
- [Sun shadows](docs/sun-shadows.md) begin at the foot of a thing again on one very wide model without virtual geometry and detail levels, and with no triangle longer than 6 km. On land 400 km wide the shadow of a post began 70 cm behind it, and sun came through the roof of a closed room. Any other wide land needs models up to 6 km wide, which also helps on older versions. Tens of kilometres from the origin, bare ground no longer gets stripes in the light of the sun or of a lamp. In return shadows start later there, by up to 10 cm at 100 km.

## [0.1.0-alpha.11](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.11) · 2026-12-26

### Added

- [Commands for you and your AI agent](docs/agents.md) in the npm package. `npx raysynapse new` makes a small game that already looks good. `shot` plays a page without a window, takes pictures and names errors, things that float and pictures without contrast. `docs` searches the guides and every setting offline. `model` measures a model file, and `init` tells the agents of a project about all this.
- [TypeScript recipes](docs/typescript-recipes.md), each one played by a test: glowing signs, soft beams of light, wet streets, shapes, textures and sounds made in code, a first-person camera, picking and menus.
- [Make it look good](docs/look.md), ten steps and eight looks from golden hour to fog. The starter of the npm package has them in `src/look.ts`.
- `./dev check` and `./dev shot` say what a picture is like: `light` has its brightness in numbers and `hints` what looks wrong. See [command output](docs/agent-json.md).
- [Ray-traced shadows](docs/ray-traced-shadows.md) for the sun and up to four lamps, on Windows with a card that can trace rays. They have the exact shape of what throws them, down to the holes in a leaf, and edges that grow softer with distance. `Quality::rayShadows` reserves them and `Effects::rayShadows` draws them. Everywhere else the same request draws the shadow maps, and `Pipeline::rayShadows()` says why.
- [Fly and swim](docs/flying.md). Birds, drones and fish find a short way through the air or the water of your level, around roofs, through windows and past each other, by the hundred. The same calls as for people on the ground, in C++ and in [TypeScript](docs/typescript.md#find-the-way).
- [Jump down, across and up](docs/navigation.md#jump-down-across-and-up). Say how far your characters can jump, and the map finds every ledge, gap and crate where that leads somewhere.
- [Hold a loud group of sounds](docs/sound-mix.md#hold-a-loud-group-in-its-place). With `sounds.hold` a crowd of shots no longer presses music and speech down. A duck with `from` [takes only the high tones](docs/sound-mix.md#turn-down-only-the-high-tones).
- [Physics that keeps its time on a busy computer](docs/physics.md#cost). With `physics::Settings::urgent` a step on Windows goes before other programs, so a compiler or an encoder in the background no longer holds a frame up.
- [Simpler versions of animated models](docs/lod.md#animated-models-on-a-stage). A stage draws distant copies with fewer triangles, as it does for static ones. The importer measures each version with bent joints. Import a model again to get them.
- [Animated models from virtual geometry](docs/virtual-geometry.md#animated-models). On Windows it is on by default and draws where it is usually faster than simpler versions. Each part of a body gets the detail that the camera needs. In a browser the simpler versions draw for now. Without a stage, `DrawStyle::joints` hands over the pose. `virtualGeometry().reason` also says how many draws kept their triangles, and why. Shadows use the simpler versions. [What it saves](docs/engineering/virtual-characters.md#clusters-or-simpler-versions).
- [Surfaces that see what is behind them](docs/shaders.md#look-behind-the-surface). Your own surface shaders read the colour and the distance of the scene behind, straight on or along a bent ray, for clear water, foam, heat haze and soft edges. Behind an object in the water the ground goes on from what shows beside it, though thin lines or dark patches can stay where one thing stands close behind another. With `LOBES` such a material also [keeps its glass, coat, cloth and other lobes](docs/shaders.md#keep-glass-cloth-and-lacquer). The [lake recipe](docs/recipes/clear-water.md) is ready to copy.
- [Surface shaders of your own in TypeScript](docs/shaders.md#use-it-in-typescript). Write a `.slang` file, run `npx raysynapse shaders` and name it on a material. It can cut holes, move vertices, look behind itself, keep glass and cloth, and read pictures that you change with `renderer.paint`. Mistakes are named with their line. The [recipes](docs/typescript-recipes.md#water-that-shows-its-ground) have a lake and a dissolve.
- Numbers for the surface shader of one copy alone: [`Stage::parameters`](docs/stage.md) in C++ and `parameters` of an object in TypeScript. One enemy dissolves and the others stay.
- `--no-detail-levels` for the importer keeps the file of a model small. It leaves out the [simpler versions](docs/lod.md#cost) and the pieces of virtual geometry.

### Changed

- Games with many compressed textures start sooner on Windows. The [UASTC textures](docs/loading.md) are prepared on several cores: 42 ms for 24 megapixels where it took 294, on a processor with 24 threads.
- A [view](docs/display.md) without shadows, such as a map in the corner, costs the processor less, and leaves the shadows of the other views alone. A changed [cutaway](docs/cutaways.md) no longer draws the shadows of an object with its own shader again.
- Models that get the same image with [`Stage::retexture`](docs/stage.md#change-a-texture-while-the-game-runs), or `setTexture` in TypeScript, share it in memory. Forty walls of one stone used to fill the 512 MB that a stage has for textures.
- **TypeScript games look different.** The exposure adapts to bright and dark places, and from `medium` up light bounces off walls and floors, as in the C++ starter. To keep the old picture give `createRenderer` `pipeline: { diffuseGrid: false }` and `effects: { exposure: { mode: 'manual' } }`. A game that sets `lighting.exposure` keeps its fixed exposure.
- The notes for agents in a new C++ game are half as long. The formats of answers and state files have [a page of their own](docs/agent-json.md).
- Errors of the TypeScript package name what there is: the material names of a model, the options of a setting, and the vertex and the number that a mesh cannot have.
- Small changes to a scene are cheap enough for every frame. On Windows [`Pipeline::edit`](engine/device/README.md#edit-a-scene-under-its-pipeline) takes less than 0.1 ms on the processor for a material, 100 vertices or one object more, where it took 0.2 to 0.6 ms and now and then 9. With [probe light](docs/indirect-light.md) the frame after a change no longer stalls for 10 to 15 ms, in a browser neither.
- **Bake walkable maps again.** [`map.load`](docs/navigation.md#save-it-or-build-it-before-the-game-ships) refuses baked ground from alpha 10 and says so, because maps now hold the places to jump. A crowd in a saved game from alpha 10 is not restored either: `crowd.restore` returns `false` and changes nothing. Saved doors and physics still load.
- Animated models cost less to pose. A frame poses the vertices that its view and its shadows draw, and a body that nothing draws costs only its joints. [Import a model again](docs/lod.md#cost) to get all of it. The picture stays the same.
- `virtualGeometry().waiting` no longer says 0 while pieces are still on their way: not before the first answer of a view, not in a frame of a browser without an answer, and not when a second view has all it needs.
- `stage.images().waiting` counts a new image until a view has looked at it. It said 0 for up to eight frames after a model came, so a loading screen that waited for it opened too early.
- On Direct3D 12 a graphics card without free memory for [virtual geometry](docs/virtual-geometry.md#when-it-fails) or [occlusion culling](docs/culling.md#when-it-fails) draws the picture without them. `reason` says so, and they come back once there is room. A pipeline used to stop for good.

### Fixed

- **Fast computers no longer start at `low` in Brave.** The browser reports random memory and processor cores, against tracking, and automatic quality believed them. This goes for C++ games in the browser and for TypeScript.
- Bounce light in the TypeScript package. `pipeline: { diffuseGrid: true }` stopped with `own is not a function`.
- Automatic exposure in the TypeScript package never moved, because nothing told it how much time had passed.
- The guides had wrong browser times for [virtual geometry](docs/virtual-geometry.md#cost) and [hidden objects](docs/culling.md#cost), because our clock counted waits of the browser. Virtual geometry takes longer on the graphics card than detail levels in some views there, and hidden objects save more than we said. [The new times](docs/progress.md#time-a-browser-without-its-waits).
- A renderer that closes in a browser gives its graphics memory back at once. A game that starts its renderer again for every level could fill the graphics card before the browser cleaned up. The same goes for what a larger window or a scene that grows replaces.
- A monitor or a rear mirror no longer changes the detail in the main picture. Each [render target](docs/display.md) now remembers for itself which [simpler versions](docs/lod.md) it drew last.
- What shows through [rough glass](docs/surfaces.md#glass-cloth-and-brushed-metal) stays in its place. At many picture sizes it sat a little too low and too far right.

## [0.1.0-alpha.10](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.10) · 2026-12-26

### Added

- [Physics](docs/physics.md) as an optional module. Bodies fall, stack and collide, and none goes through a wall, however fast it is. Shapes come from models and whole levels, with custom properties of Blender for what differs. Joints with motors that can break, triggers, contacts with place, force and material, and questions that any thread can ask. The same run gives the same result on Windows and in the browser. A game that does not link `engine::physics` pays nothing.
- [A character that walks](docs/walking.md) up stairs, along slopes and on lifts, crouches, jumps, climbs and shoves crates.
- [A character that falls](docs/ragdolls.md). It flinches from a blow, lets go, lies still and gets up where it lies. How far its joints bend comes from the clips of the model.
- [Cars, bikes and tanks](docs/vehicles.md), with an engine, gears, brakes, tyres that slide, and trailers. The defaults fit the weight, and `roads` says what the wheels can stand on.
- [Things that break](docs/breaking.md): walls, windows and vases fall to pieces where they are hit, and what loses its hold comes down. You cut the pieces, and custom properties in Blender say how strong it is.
- [Things that float](docs/floating.md): lakes, rivers and waves carry what is lighter than water, with splashes, boats and swimmers.
- [Travel far](docs/physics.md#travel-far): `world.shift` moves everything in the physics at once, so a very large world stays exact near the player.
- [Save the physics and go back](docs/physics-saves.md), for checkpoints, rewinds and saved games. The world goes on from there exactly as it did, and one file works on Windows and in the browser.
- [Physics Yard](examples/physics-yard/README.md), an example that uses all of it. A crash test dummy climbs, swims, drives through a wall, falls over and winds time back.
- [Picture layers](docs/picture-layers.md). `Finish::layer` shows one part of the picture alone: colour, roughness, metal, light on grey, shadow maps, triangles, texture levels, overdraw or broken numbers. Pick one by name or go through them with a key. The pipeline turns off what would falsify a layer, so a game needs no other setting. The numbers of `Finish::debug` still work.
- [A report when the graphics card stops](docs/graphics-failures.md). The call that fails throws `DeviceLost` with the reason in words and, on Windows, the steps that were running. Messages of the Direct3D 12 debug layer and of WebGPU go to the log, each one once. `Pipeline::loseDevice()` tries it without harm, and `Config::softwareAdapter` draws on a Windows computer without a graphics card.
- [Look back at what just happened](docs/look-back.md). `render::DebugHistory` keeps the debug shapes, values and notes of the last twenty seconds and shows them again while the game is paused.
- [Draw your own tools over the picture](docs/own-panels.md). `Effects::lastPass` hands the open pass over the finished picture to an object of yours, with the code for Dear ImGui on Windows and in the browser.
- [See joints, lamps and sounds](docs/debug-draw.md#see-joints-lamps-and-sounds) of the running game with one call each.
- [Record a frame for RenderDoc or PIX](docs/frame-capture.md) on Windows with `gpu::captureFrames`, `capture` in the console, or `--gpu-capture` for a run without a window.
- [Pause, step and inspect](docs/pause-and-inspect.md). `render::TimeControl` stops a game, moves it frame by frame or slows it down while the camera still flies. `stage::describe` says what a picked object is, and `Stage::info` and `Stage::part` give it as data.
- [`./dev measure`](docs/measure.md) tells whether a change made your game slower. It plays an earlier build and the new one in turns, says slower, faster, same or cannot tell, and names the part of the frame that grew. `--budget` holds a time for a frame.
- [A list of what fills the memory](docs/memory.md). `Pipeline::memory()` names every buffer and image of the renderer with its size and its peak, and the budget that Windows gives the game. `addCommands` puts this, the graphics card, the layers and the profiler into a console with one line.
- [A console and a log](docs/console.md). Open a line over the picture with F1, change the settings that your game names and run its commands, with completion and help. `game.console(...)` does the same from the browser's console or a script. `Devices::typed()` gives any game what the player writes, as their own keyboard makes it.
- [A profiler](docs/profiler.md) in the running game. It times your work on every thread and every pass of the graphics card, says what holds the frame back and names the cause of a stutter. Read it on the screen, in code, as JSON, or as a file for Perfetto. The steps of a frame have the same names in PIX and RenderDoc. On Windows and in the browser.
- [The physics shows itself](docs/physics.md#see-it): colliders by what they do, joints with their limits, contacts, the rays that the game asks and one chosen body in words. Characters, vehicles, water and walls that break draw what they know.
- [Shapes and words in the world](docs/debug-draw.md), for whoever makes the game. About twenty shapes as lines or solid, names that face the camera, groups to switch, and walls that dim what is behind them. Shapes from physics neither blink nor double. `Quality::debugDraw` reserves them on Windows and in the browser.
- [Input](docs/input.md) as an optional module. Name what the player can do and list the keys, buttons and fingers for it, and the same code hears keyboard, mouse, gamepads and touch on Windows and in the browser. Presses are counted, so a slow frame loses none. Sets for menus, chords, long presses and double taps, presses that come a little too early, dead zones, rumble, and hints that show the button of the device in use. New games have it in `actions.hpp`, and so gamepads work in the starter. No real gamepad has been tried yet.
- DualShock 4, DualSense and Switch Pro gamepads on Windows without Steam, by cable and Bluetooth, with rumble and the names of their own buttons. `Window::directPads` turns this off. Written from the published layouts, and not tried with a real one yet.
- [Let players choose their controls](docs/own-controls.md). `player.listen` waits for the next key, button or stick, `bind` swaps it with an action that has it already, and `save` and `load` keep the choices as text. `host::settings()` stores them on Windows and in the browser. [A recipe](docs/recipes/choose-controls.md) has the menu.
- [Find the way](docs/navigation.md) as an optional module. Give it your level, and people walk the shortest way over stairs, slopes, bridges and ladders, by the hundred, without running into each other. Put something in their way, shut a door or add a new piece of level, and they go around it. Mud and roads have a price. Blender marks doors, links and kinds of ground. The same run gives the same result on Windows and in the browser, and it can be saved.
- [Pathfinding in TypeScript](docs/typescript.md#find-the-way), from `raysynapse/navigation`, without the renderer if you like.
- [Physics in TypeScript](docs/typescript.md#let-things-fall-collide-and-break), from `raysynapse/physics`: bodies, joints, characters that walk and fall, vehicles, water, things that break and saves, under the same names as in C++. It downloads only for pages that use it, and it needs no renderer.
- [Levels, ground and fire in TypeScript](docs/typescript.md#load-a-level-and-make-ground). `renderer.loadLevel` reads a Blender level with its places, lamps, cameras, film shots and custom properties, and `LevelBodies` makes it solid. `renderer.createTerrain` draws hills with painted layers that you can dig, and `renderer.addFire` burns.
- [An animation graph in TypeScript](docs/typescript.md#blend-clips-and-reach-for-things), from `raysynapse/animation`, with blends by speed, layers, footsteps, and hands and heads that reach. Objects have `joint` and `pose`.
- [Particles in TypeScript](docs/typescript.md#add-fire-rain-and-sparks), from `raysynapse/particles`: rain, snow, smoke, sparks that bounce, trails, bullet holes and posters.
- [Debug shapes, the profiler and the memory list in TypeScript](docs/typescript.md#see-what-happens-while-you-work), as `renderer.debug`, `renderer.profiler` and `renderer.memory()`. The physics, the walkable ground and a crowd draw themselves there. `object.pickable = false` lets clicks and rays through.
- The new modules in [vcpkg and Conan](docs/distribution.md#choose-components), as `input`, `save`, `navigation`, `physics` and `shaping`. The package brings Jolt Physics, HarfBuzz and SheenBidi with their licences.
- `collider` in a Blender level can be `cylinder`, for posts and barrels. The lamp posts of the starter's own level say so already, and the physics refused them.
- [Toy Town](examples/toy-town/README.md), an example with two hundred wooden people on errands and a bridge that you can lift.
- [Save games and settings](docs/saving.md) as an optional module. Say once what belongs to a type, and it saves and loads on Windows and in the browser. Slots with a list and pictures, autosaves in turn, a save when the player leaves, and saves of older versions that still load. The game never stops for it, and a save is there completely or not at all. Recipes [save and continue](docs/recipes/save-and-continue.md) and [keep settings](docs/recipes/settings-that-stay.md). In TypeScript it comes [from `raysynapse/save`](docs/typescript.md#save-and-keep-settings).
- [Record and replay input](docs/input-recordings.md), to repeat a mistake, test a level or run a demo.
- [Input in TypeScript](docs/typescript.md#hear-keys-gamepads-and-fingers), from `raysynapse/input`: all of the above under the same names, as a part that downloads only for pages that use it. Your editor knows your actions.
- [Contact shadows](docs/contact-shadows.md). The sun and up to four lamps now throw the fine shadows that a shadow map is too coarse for: feet on the ground, the joints of a wall, a strap. `Quality::contactShadows` reserves them and `Effects::contactShadows` draws them, on Windows and in the browser. New games have them at Medium and High. A lamp needs a shadow map for it, and `ContactShadows::lamps` says how many get them.
- [Sun shadows into the distance](docs/sun-shadows.md#shade-the-distance). Streets and hills beyond the last cascade now lie in the shade of what stands around them. `Quality::sunReach` says how far, on Windows and in the browser. New games have it at Medium and High, out to 320 m. It takes two more pages, 8 MiB at 1024 texels.
- [Text in every script](docs/text.md#write-in-any-script), as an optional module. `fonts.shape(text::shaper())` joins Arabic, stacks the letters of India, Thai and Khmer, writes Hebrew from right to left and draws ligatures and accents. Lines wrap between words of Thai too. `Align::start` puts each paragraph on its own side. [A recipe](docs/recipes/write-in-any-script.md) adds Arabic to a new game.
- [Paint pictures that surfaces read](docs/painted-pictures.md). `Quality::hostPictures` reserves up to two pictures, `Pipeline::paint` writes any part of them while the game runs, and your surface shaders read them as `hostPicture0` and `hostPicture1`. For footprints, soot, wet spots or a fog of war: thousands of marks cost the same as one. [A recipe](docs/recipes/leave-marks.md) leaves a trail behind the player.
- [Bounce light over larger places](docs/indirect-light.md#light-a-place-full-of-detailed-models). `Quality::diffuseDraws` sets how many draws live light sees at once, up to 2048. Use it for halls full of props and for cameras high above a level. `style.bounces = false` in the draw policy leaves out what is small and many. It still receives the light.

### Changed

- [Hills](examples/hills/README.md) is no longer dark at Low.
- The npm package downloads about 0.7 MB on a first visit instead of 0.6, for all that is new in the renderer.
- The shadow of a chin, an arm or a belt on a character's own body has a soft edge. It used to end in teeth that crawled as the body turned. Everything with a skeleton gets it, whatever its material.
- A face that has turned away from the sun no longer lets some of it through beside a close caster.
- The starter's `host/` hears all input through `engine::input`. `host::Input` has `stick`, and `move()` walks slowly when a stick is pushed a little. The start button of a gamepad asks `Game::escape()`. A page also asks it for Escape.
- [Bounce light](docs/indirect-light.md#light-a-place-full-of-detailed-models) looks at a simpler version of each detailed model. Before, a room of scans did not fit, and a lamp shone through its walls. A version strays at most 9 cm. Models need the detail levels that the importer makes. Mirrored copies of a model in a Stage now reflect light like the original.
- Bounce light sees what is large and near the camera first. Before, it took the 128 nearest draws, and a crowd or small props pushed walls out. A lamp whose walls do not fit gives no bounce light, where it used to shine through.
- [Salt Flats](https://raysynapse.com/?world=flats) lies under water that mirrors the car and the evening, with haze before the mountains. The driver has new eyes, with lids that curve over them and single lashes. Its [film](https://raysynapse.com/?world=flats&variant=film) has six shots, with a dolly zoom, headlights that come on before the lens, a focus pull and a crane. [How it is cut](examples/worlds/flats.md#watch-the-film).

## [0.1.0-alpha.9](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.9) · 2026-12-25

### Added

- [Sound](docs/sound.md) as an optional module. `sounds.play("jump")` plays a `.wav`, `.ogg` or `.mp3` from a folder, on Windows and in the browser. Loops have no gap, volumes and pitch glide, groups turn down music or effects, and the mix never clips. New games have it. A game that does not link `engine::sound` pays nothing.
- [Sounds in the world](docs/sound-space.md). Give a sound a place and the camera to `listen`, and it comes from there, fades and dulls with distance and changes pitch as it passes. Headphones play in front, behind and above. Speakers play stereo, 5.1 or 7.1.
- [Mixing](docs/sound-mix.md). `sounds.duck` turns music down under speech, saved mixes blend in and out, `sounds.level` brings files to one loudness, `treble` muffles a sound or a group, and the state has a loudness meter.
- [Many sounds](docs/sound-voices.md). 512 can play at once. The 64 most important are mixed, and the others go on in silence and come back at the right sample. `Play::priority` and `sounds.limit` decide who is heard.
- [Echo and walls](docs/sound-rooms.md). `sounds.rooms` gives parts of a level an echo that blends as the player walks. `sounds.walls` asks the game what stands between a sound and the player and muffles it, or lets it come through a door.
- [Music](docs/music.md). `sounds.music("calm")` plays a piece and changes to another one on the beat, the bar or the end, to the sample. Layers rise and fall with the game and stay in step. Files longer than 20 seconds stay compressed and are read while they play.
- [Sounds that feel alive](docs/sound-feel.md). `sounds.play("step")` plays `step1`, `step2` or `step3` and never the same twice in a row. `sounds.vary` changes pitch and volume a little each time, and `sounds.drive` lets the loops of an engine follow its revs.
- [Tools for sounds](docs/sound-tools.md). `sounds.why("alarm")` says why a sound is silent, `sounds.voices()` lists all that plays, and the JSON state has both. `./dev` puts a saved sound file into the running game without a restart.
- [Sound in TypeScript](docs/typescript.md#play-sound), from `raysynapse/sound`: all of the above under the same names, as a part that downloads only for pages that use it.
- [Game cameras](docs/game-cameras.md). `camera::Orbit` follows and turns around the player, `camera::Fly` flies and `camera::Director` picks the camera with the highest priority, blends or cuts to it and keeps it out of walls. Offer your own camera beside them. New games have it in `views.hpp`: drag or move the right stick to look around. The state that tools read says why a camera has the picture, as `camera.why`.
- [Film shots](docs/film-shots.md). `camera::Film` plays shots made of a few keys, with cuts, lenses, focus and a hand-held look, and glides back to the player. `camera::Rail` slides a camera along a path. [A recipe](docs/recipes/cutscene.md) has a whole cutscene.
- [Cameras that move in Blender](docs/film-shots.md#animate-the-camera-in-blender) are film shots of the level. `level.film()` plays them with their movement, lens, focus and cuts. [A recipe](docs/recipes/film-from-blender.md) starts them with Enter.
- `./dev shot` [records a video](docs/film-shots.md#record-it-as-a-video) with a `record` step: every frame as a picture, at an exact 24, 30 or 60 a second, however long each takes to draw.
- A follow camera [keeps several in the picture](docs/game-cameras.md#keep-several-in-the-picture), so a fight shows the player and the enemies. It can wait before it follows small steps, and turn behind a player who walks.
- [The same cameras in TypeScript](docs/typescript.md#follow-blend-and-film), as `renderer.cameras`: follow, blend, cut, stay out of walls, shake, lenses and film shots.
- A game camera has a [real lens](docs/game-optics.md). `Lens::stop` and `Lens::shutter` give focus and motion blur that look alike at every resolution and frame rate, through `Finish::blur`. `Finish::shutter` now goes up to 8 frames.
- [A film in Salt Flats](https://raysynapse.com/?world=flats&variant=film), with five shots, a focus pull and cuts, drawn live. [How it is cut](examples/worlds/flats.md#watch-the-film).
- [Focus blur in layers](docs/game-optics.md#reserve-the-layers-in-your-own-pipeline). `Quality::focusBlur` gives a wide, clean blur with sharp edges on what is in focus, in less time than the filter before it. New games reserve it. `Finish::defocus` and `Finish::maxBlurPixels` go up to 128 pixels, and `Pipeline::focusBlur()` says which filter drew.
- `Director::shake` [shakes the picture](docs/game-cameras.md#shake-the-picture-and-let-players-turn-it-off) without moving the aim, and `Director::comfort` lets players turn shaking and blur down.
- `ViewInput::shot` numbers the shots of a game. A new number is a [cut](docs/cameras.md#history-and-jitter), and while it stays the same the renderer guesses none.
- `stage.pick(ray, among)` tests only the copies that `among(object)` accepts.
- [Virtual geometry](docs/virtual-geometry.md) for scanned models and dense foliage, on by default. The graphics card picks the detail of each small piece of a model and skips what is hidden, for the camera and the shadows. Leaves that a shader moves in the wind take part. The importer makes the pieces for static models with 10,000 triangles or more, so import your models again to use it. It draws on D3D12 and WebGPU. Elsewhere the detail levels of the same file draw, and `Pipeline::virtualGeometry()` says why. `Quality::virtualGeometry = 0` turns it off.
- [Detail that loads while you play](docs/virtual-geometry.md#read-the-detail-while-you-play). A model keeps its small pieces and the large versions of its images in a file on the disk or the server, and the renderer reads what the camera needs. Images stay within `Budget::textureBytes`, and `stage.images()` tells how many wait. `GAME_STREAM_MODELS` turns it on in a game, and `--stream` in the importers.
- [Hidden objects](docs/culling.md#turn-it-on) no longer cost their triangles. The graphics card tests the box of each object against what stands in front of it, on D3D12 and WebGPU, at Medium and High in the starter. The picture is the same in every pixel. Boxes come from the `Draw` bounds, so a body that you move outside its box may vanish. `Pipeline::occlusionCulling()` says what was left out, and `Quality::occlusionCulling = false` turns it off.
- [See under roofs](docs/cutaways.md). A soft hole opens in marked roofs and walls where they hide a character, and moves with them. `Effects::cutaways` takes up to four places and `stage.cutaway(roof, true)` marks what may open. Shadows stay whole.
- [Outlines around objects](docs/outlines.md). A line and a tint around chosen objects, also through what stands in front of them. `stage.outline(object, 1)` picks one of seven looks in `Effects::outlines`, and `Quality::outlineSamples` reserves the feature.
- [Light layers](docs/many-lights.md#light-only-chosen-objects). `layers` on a lamp, the sun or an object says which lights reach which objects, in 16 layers. A lamp can give a character an edge without touching the floor.
- [Live fire and smoke](docs/volumes.md) in the stock pipeline. `Pipeline::setVolumes` takes boxes with sources, solids, movers and wind, up to 16 at once. The fire burns around logs, leans, tears when something runs through it, lights its own smoke, drives lamps, bends the air above it and throws sparks. It draws on D3D12 and WebGPU with everything a stock game uses. A weaker device draws fewer cells, and `volumeState()` says so. Off by default. Set `Quality::volumes` and call `engine_stage_volumes`. [Fires](examples/fires/README.md) shows logs, barrels and tyres. [Times](docs/progress.md#live-fire-and-smoke-on-the-stock-pipeline).
- HUD rectangles, sprites and views can [turn, sweep, have round corners and add light](docs/display.md#turn-sweep-and-light-up-the-hud). Give them a `HudStyle` for cooldowns, gauges, glows and minimaps. Their edges are smooth.
- [Hair and fur](docs/hair.md). `MaterialLobes::hair` gives hair cards and closed shapes a white and a coloured highlight across the strands, and lets light through to their edges.
- `Quality::movingShadows` keeps the [shadows of a place](docs/sun-shadows.md#let-bodies-move-without-drawing-the-place-again) while bodies move in it. A page of the sun or of a lamp then takes only the triangles of what moves. Skinned characters count by themselves and `style.moves = true` marks the rest. Off by default. It needs as much memory again as the shadow pages. [Times](docs/progress.md#keep-the-shadows-of-a-place-while-bodies-move).
- A ram stands beside the path in [Hills](examples/hills/README.md), with wool, skin, eyes and horn. Start it with `HILLS=ram` or `?hills=ram`.
- [Salt Flats](https://raysynapse.com/?world=flats), a face and a car in changing light. Skin, hair, eyes, cloth, paint, glass and brushed metal draw together in it, all with stock materials. [How it is made](examples/worlds/flats.md).

### Changed

- [The Last Coal](examples/last-coal/audio/README.md) plays through the [sound module](docs/sound.md) on Windows and in the browser, with 3 MB of tracks in memory. It no longer needs Media Foundation.
- New games [bounce light](docs/indirect-light.md) at Medium and High, from probes around the camera. `bounceLight` in `raster.hpp` turns it off. Games made earlier stay as they are. The state that tools read says which technique drew, as `rendering.bounceLight`.
- Probe light is right on walls and ground under an open sky, and a gap too narrow for the probes is dark instead of black.
- A HUD sprite drawn smaller than its picture reads the [smaller levels](docs/display.md#hud-coordinates-and-colour) of its texture, so fine lines no longer break up. A picture with one level looks as before.
- [Detailed models](docs/lod.md) cost less in shadows. Every shadow page picks its own simpler version by the size of its texels. Before, all pages drew what the camera drew. `Stage::detail` now allows one pixel by default, before half a pixel. Set `stage.detail(.5f)` for the old camera picture. [Times](docs/engineering/dense-scenes.md).
- A browser game can hold a scene of up to 1 GB where the graphics card allows it. Before, every browser stopped at 256 MB. `Pipeline::limits()` reports what the device gives, and a scene that is too large names both sizes. A project made before this needs the new [support.js](examples/starter/template/host/web/support.js). [Limits](docs/stage.md#limits).
- [Screen reflections](docs/reflections.md) cost less in a large scene. Only what can reflect is drawn a second time, with a short program, and the rest leaves its depth alone. The picture is the same. `style.reflects = false` in the draw policy leaves out a surface that [never mirrors](docs/reflections.md#leave-out-what-never-mirrors), and `reflectionState()` counts what was drawn as `draws` and `triangles`. [Times](docs/progress.md#draw-only-what-reflects-a-second-time).
- The [TypeScript package](docs/typescript.md#cost) downloads 29% less on a first visit, and a third less with a first model. Nothing was taken out. Sizes of the [first](docs/progress.md#make-the-typescript-package-lighter) and the [second step](docs/progress.md#load-only-the-shaders-that-a-page-draws-with).
- The [starter](examples/starter/README.md) spreads light under [skin](docs/skin.md) on Medium and High as soon as a scene has skin. Low softens the edge of the shadow instead. The state that tools read says which one draws, as `rendering.scatterMode`.
- [Moving detail](docs/lighting-motion.md) is sharper at every scale, and the outline of a body that turns no longer leaves a trail. [Measured beside Unreal](docs/progress.md#a-face-in-motion-beside-unreal). High pays up to 0.16 ms for it at 1080p on an RTX 4090 and Medium nothing.
- With `Effects::continuousLighting` a sun that turns fast keeps less history, so its shadows no longer lag behind.
- The option `ENGINE_WEB_EXCEPTIONS` builds a C++ game for the browser with the [smaller kind of exceptions](docs/build.md#build-a-smaller-browser-module).
- [Ambient occlusion](docs/ambient-occlusion.md) darkens skin, hair, eyes, car paint, cloth and brushed metal. They left creases bright before. A view that shows them keeps its [light points](docs/ambient-occlusion.md#cost), so probe light and shade cost less there.
- On Windows a graphics card that refuses to start is named on the error output before the renderer looks for another one.

### Fixed

- A camera that is fast, rolls or zooms keeps a [clean picture](docs/cameras.md#history-and-jitter). Edges and soft shade started again in every frame above 15 m/s at 60 frames a second, and above half of that at 30. [Pictures and numbers](docs/progress.md#keep-a-clean-picture-at-any-speed).
- `dev new` works right under a drive letter on Windows, for example `D:\my-game`. It ended there without a message.
- Thin hair, wires and rails no longer leave dark specks beside them for a moment when the camera [sets off](docs/progress.md#a-face-and-a-car-on-a-macbook-air).
- Outlines no longer flicker at Low and wherever [temporal scaling](docs/lighting-motion.md) is off. The edge of every object jumped by about a pixel in every frame, even at rest. Lines thinner than a pixel still flicker. [Cost and check](docs/progress.md#smooth-the-outlines-at-low).
- The [TypeScript package](docs/typescript.md) starts at every quality level with `pipeline: { temporalScale: 'off' }`. Only Low did before. `setQuality` can also change the level of such a renderer.
- A frame that keeps failing in the [TypeScript package](docs/typescript.md) now gives the same error every time. After some seconds the message turned to garbage and the renderer stopped, for example with a model whose textures the package cannot read.
- Blended surfaces take their [probe light](docs/indirect-light.md#light-a-level-with-probes) at every pixel on Direct3D 12 again. Some took it from the points of the surfaces behind them and came out too bright or too dark beside other objects.
- The shadow of a strap or a collar on [skin](docs/skin.md) and on [cloth with sheen](docs/surfaces.md) has a soft edge. It ended in teeth.
- [Cloth with sheen](docs/surfaces.md) no longer sparkles. Single pixels turned white where it faced the camera squarely. [Cause and check](docs/progress.md#take-the-sparkle-off-cloth).

## [0.1.0-alpha.8](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.8) · 2026-12-23

### Added

- [Use the renderer from TypeScript](docs/typescript.md). The new `raysynapse` package for npm draws in the browser from TypeScript or JavaScript. It loads models while the page runs, animated ones too, and has every option of the renderer with its type. It is made from the C++ headers at every release. `make npm` builds it from a checkout and `./dev typescript` plays the example.
- [FBX, OBJ, USD, STL, PLY and VRM models](docs/import-support.md), beside glTF, in the starter, the import commands and the TypeScript package. FBX and USD keep their skins and clips. Pictures can also be AVIF, TGA and BMP. A project made before this keeps taking `.glb` only until you copy the lines around `MODEL_KINDS` from the new [CMakeLists.txt](examples/starter/template/CMakeLists.txt).
- OpenEXR [skies](docs/sky.md). TypeScript loads them. For a C++ game run `node engine/assets/exr.mjs dusk.exr dusk.hdr`.
- `Stage::pick(ray)` finds the [copy under the pointer](docs/stage.md#change-a-copy), in the pose it shows.
- [Car paint and lacquer](docs/surfaces.md#car-paint-and-lacquer). `MaterialLobes::coatRoughness` gives a clear coat a smooth surface of its own over a rough or bumpy base, with maps for its strength, roughness and normal. Models bring it as `KHR_materials_clearcoat`: import them again. A coat needs `Quality::lobes` for this and looks as before without it.
- [Skin, wax and marble](docs/skin.md). `MaterialLobes::scatter` lets light spread under a surface, so shadow edges on a face turn soft and red. `Stage::bakeThickness` works out where a face is thin, and its ears glow with a lamp behind them. `Quality::scatterBlur` spreads the light in the picture and a softer shadow edge draws without it.
- [Eyes](docs/eyes.md). `MaterialLobes::iris` puts the iris of a painted eye behind a clear cornea that bends the view and the light. `Stage::fitCornea` reads the bulge from the model, and `pupil` widens the pupil.
- `Stage::retexture` takes `Map::scatter`.

### Changed

- [Shade under characters](docs/body-shade.md) follows glowing surfaces in probe light. A ceiling panel now throws a soft shadow away from itself instead of an even dark patch. [Pictures and cost](docs/progress.md#give-characters-a-shadow-from-glowing-surfaces).
- Browser shaders are a fifth shorter before compression. [Sizes](docs/progress.md#drop-the-indents-from-browser-shaders).

### Fixed

- A second pipeline with `Quality::lobes`, made while the first one draws a `Stage`, no longer makes the first refuse the next edit with "List every appended texture in the edit".
- A model with a mesh of nothing but flat triangles imports. It stopped with "unreachable".
- Large objects that move in [probe light](docs/indirect-light.md#light-a-level-with-probes) no longer show dark specks and stripes. [Cause and check](docs/progress.md#take-the-specks-off-moving-objects-in-probe-light).

## [0.1.0-alpha.7](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.7) · 2026-12-23

This is a developer prerelease. See the [changes since alpha 6](https://github.com/georgevibing/raysynapse/compare/v0.1.0-alpha.6...v0.1.0-alpha.7).

### Upgrade notes

Rebuild the player and its shaders together. Compiled models and levels from alpha 6 still load.

- **Shaded creases and probe light look slightly different.** Both now use a few points of the picture where they can. Set `Effects::lightPoints` to `LightPoints::everyPixel` for the earlier picture.

### Added

- `Pipeline::temporalState().historyFrames` counts the frames since the image history last restarted. The starter's state holds it as `rendering.historyFrames`. A 0 in every frame [means that something restarts it each time](docs/lighting-motion.md#when-it-fails).
- `Quality::fixedMaterials` lets a browser game whose materials keep their shaders [start later visits sooner](docs/shaders.md#cost). [Measurements](docs/progress.md#start-a-later-visit-sooner).
- `gpu::compressionSupport(config)` tells the texture format before there is a Pipeline. A game that prepares its textures once [changes its quality level without a pause](docs/loading.md#compressed-textures-at-upload). [Measurements](docs/progress.md#change-the-quality-level-without-a-pause).

### Changed

- [Probe light](docs/indirect-light.md#light-a-level-with-probes) costs about half as much on an Apple GPU. The renderer reads the probes at a few points of the picture and spreads the result over every pixel. `Effects::lightPoints` switches back to compare and `Pipeline::lightPoints()` tells what a view used. [Measurements](docs/progress.md#read-probe-light-at-a-few-points-of-the-picture).
- [Shaded creases](docs/ambient-occlusion.md) belong to the frame on screen, so a moving object leaves no trail and a cut shows them at once. On an Apple GPU they cost about a third as much, and a frame of the starter on an RTX 4090 takes a third less time. A view with a surface that cuts its own holes stays as it was. [Measurements](docs/progress.md#shade-corners-at-a-few-points-without-a-trail).
- Browser games that rebuild fine detail draw faster on Apple GPUs, with the same picture. [Measurements](docs/progress.md#rebuild-fine-detail-with-less-work-in-the-browser).
- Browser games with [their own surface shaders](docs/shaders.md#cost) start sooner and skip hidden surfaces. They wait only for the shaders that the scene shows at the start. [Measurements](docs/progress.md#start-sooner-and-shade-only-the-front-of-your-own-surfaces-in-the-browser).
- The browser's camera pass takes 8 to 15% less time on an Apple GPU in games without clear coat, fog or shaded creases, with the same picture. [Measurements](docs/progress.md#leave-more-out-of-the-browsers-camera-program).
- The browser's temporal resolve takes 12 to 20% less time on an Apple GPU in views without [rebuilt detail](docs/lighting-motion.md). [Measurements](docs/progress.md#share-the-neighbours-of-the-plain-resolve-in-the-browser).
- [Shaded creases](docs/ambient-occlusion.md) cost 4 to 10% less, with the same picture. [Measurements](docs/progress.md#shade-creases-with-fewer-reads).
- [The Drowned Choir, Blue Meridian and Heliopause](examples/worlds/README.md), [Meridian](examples/meridian/README.md), [Night Shift](docs/night-shift.md) and [Tidal Relay](examples/orbit/README.md) are rebuilt. The three worlds show how far they have loaded, open again sooner and pick a quality level that the device can keep up with.

### Fixed

- The image history survives a changing `Effects::environmentScale` when `Effects::continuousLighting` is on. [Day and night](docs/recipes/day-and-night.md) restarted it on every frame.
- A game starts when none of its quality rows uses sun cascades.
- The sun no longer shines through a closed roof onto surfaces that lie almost along its rays. It showed as bright slivers on walls, pillars and wheels. [Measurements](docs/progress.md#keep-the-sun-out-under-a-closed-roof).

## [0.1.0-alpha.6](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.6) · 2026-12-22

This is a developer prerelease. See the [changes since alpha 5](https://github.com/georgevibing/raysynapse/compare/v0.1.0-alpha.5...v0.1.0-alpha.6).

### Upgrade notes

Rebuild the player, its shaders and its compiled models together. These defaults changed:

- **The starter rebuilds fine detail at Medium and High.** Each level names its scale and history in `raster.hpp`. Write `Scale::off` in a row to keep the earlier picture. The engine default stays off.
- **The starter reflects at High** when a material is glossy enough. Write `false` after `.01f` in the last row to turn it off.
- **Medium has larger shadow pages**, 1024² in place of 512².
- **Distant models on a Stage draw simpler versions** once you import them again. The error stays within half a pixel. Call `stage.detail(0)` to draw every triangle.
- **Soft shadows on fitted sun cascades have a wider edge.** Choose `PageFilter::compact` or `PageFilter::hard` for the earlier one.
- **Auto quality aims at 60 frames a second** and keeps watching during play. It used to accept a steady 40.
- **Import levels again and ship them with the new player.** An older player refuses the new files. If your code loads a level's models itself, call `file.scene(i)` in place of `Stage::load(model.pack)`.
- **`DiffuseLight` and `DiffuseTechnique` have a new last value, `probes`.** Add it to any `switch` over them.

### Added

- [Rebuild fine detail over time](docs/lighting-motion.md) at native size, 67% or 50% per axis on both players. Thin lines hold steady while the camera moves. Read the active filter, scene size and history size after each draw. Choose the smaller history to save memory.
- [Reflect floors and glass](docs/reflections.md). A mirrored floor draws the scene a second time through `Quality::reflectionPlanes`, also through thin smoke. Glass, metal and your own shaders share one reflection pass.
- [Light a level from probes](docs/indirect-light.md) with `DiffuseLight::probes`. Coloured bounce light reaches the whole level, not only the nearest objects.
- [Put a picture behind the scene](docs/sky.md). One panorama draws the sky, lights the level and shows in floors and glass. Reads Radiance `.hdr` files.
- [Bake bounce light, sky shade and lamp shadows](docs/baked-light.md) into static meshes, and switch the baked light off together with its lamp.
- [Keep characters on the ground in shade](docs/body-shade.md) with soft shade from capsules around their bodies.
- [Traced contact shadows](docs/ambient-occlusion.md) under small things in probe light.
- [Sharpen the finished picture](docs/finish.md#sharpen-the-picture) with `Finish::sharpen`.
- [Compressed textures in levels](docs/levels.md) with `--textures compressed`. The starter's package uses them.
- [Simpler versions of distant models](docs/lod.md#models-on-a-stage), made at import and picked for each object by the Stage.
- [Share one library of clips](docs/playback.md#one-library-of-clips-for-many-characters) between characters with the same skeleton.
- [Shade pixels and update fields](docs/fields.md) with your own Slang programs. Experimental.
- [raysynapse.com](https://raysynapse.com/) has a new landing page and restyled guides. The guides open on a [map](https://raysynapse.com/docs/) with five groups, the [API reference](docs/api/index.md) and every [recipe](docs/recipes/index.md) are pages you can read and search, and test logs moved to an [engineering record](docs/records.md) outside the sidebar. Every link now uses `https://raysynapse.com/`. The old address redirects.
- The site is black and white and follows the system's light or dark setting. The tinted ground and the background gradients are gone.
- Every feature guide has the same four sections after one opening paragraph: Turn it on, Cost, Limits and When it fails. How each technique works moved to one engineering page.
- The landing page moves: a new world sweeps in, the Direct3D 12 and WebGPU frames part on a leaning line you can drag, the agent's command types itself and the three start commands copy with one press. Motion stops on request and the page works without its script.
- Search engines and assistants get a canonical address, a description and structured data on every page, plus `sitemap.xml`, `robots.txt` and a Markdown copy of every guide beside `llms.txt`.
- A [privacy page](https://raysynapse.com/docs/privacy/): no cookies, no analytics and nothing loaded from another server. The site test checks every built page.
- [Compare the AMD FSR 2.2.1 reference](examples/kit-check/README.md#amd-fsr-221-reference-on-windows) in an optional D3D12 test build.
- [Replay a moving surface](examples/kit-check/README.md) against earlier CPU poses, or compare scaled images with a native pan, a still view and a moving light over a dark wall.

### Changed

- **Direct3D 12 draws the front surface only.** Hidden parts of a surface are skipped before their light is worked out. This includes [your own surface shaders](docs/shaders.md#cost) when they cut holes with `s.alpha` and not with `discard`.
- **The browser draws the front surface only** on Apple and NVIDIA GPUs, reads fitted sun shadows with less work and runs shader loops without a hidden countdown. [Measurements](docs/progress.md).
- A level file holds each image once, and a Stage gives equal images one texture. Import is faster and takes less disk space and GPU memory.
- Programs leave out light and shadow code that a frame does not use. Sun cascades leave out casters nobody can see. The GPU poses only the characters on screen.
- The chosen quality level alone keeps its images and history in memory. A quality choice made inside the game is kept on Windows.

### Fixed

- Layered terrain at 4x samples no longer has thin see-through lines along some triangle edges.
- Volumetric fog covers the background on Direct3D 12 with a reversed depth buffer, as it did in the browser.
- A mirrored floor keeps its reflection behind an object that stands through it.
- What stands behind glass is smoothed like the rest of the picture.
- Baked light on a moving object comes from one side in place of all sides.
- No dark pixel remains beside a soft shadow, and no stain under a loose sleeve.
- The *C++ package downloads* workflow runs when a release reaches `main`. vcpkg reads the list of versions from `main`, so the run started by publishing the release page could not find the new version.

## [0.1.0-alpha.5](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.5) · 2026-12-20

This is a developer prerelease. See the [changes since alpha 4](https://github.com/georgevibing/raysynapse/compare/v0.1.0-alpha.4...v0.1.0-alpha.5).

### Added

- Try [scene-derived diffuse lighting](docs/indirect-light.md) in the [Blender light room](examples/light-room/README.md). Use shared triangle visibility on both players. Compare experimental DXR on Windows with the explicit `enhanced` setting. It stays off by default. Photometric automatic local ray shadows now fall back to raster pages and report the selection.
- The [C++ SDK](docs/distribution.md) ships in the release, with a project vcpkg registry, Conan 2 recipe and relocatable CMake packages. Link `RaySynapse::render` or opt into the device and [stage the stock shaders](examples/installed/README.md). Existing source integrations keep their `engine::` targets.

### Changed

- [Indirect light](docs/indirect-light.md) now accepts levels beyond 64 draws. Check `Pipeline::diffuseLimited()` for reduced coverage or detail. The shared solver uses scene triangles for visibility, including holes in a single mesh. `automatic` now selects shared on both players. Restage the grid shaders when updating.
- [One version, one release](docs/releases.md#maintain-a-release). The C++ SDK, its vcpkg port and its Conan recipe carry the release version and ship on the release page as `raysynapse-<version>-sdk.tar.gz` and `raysynapse-<version>-vcpkg.zip`. One `SHA256SUMS.txt` lists every file.
- [Alpha, beta and stable channels](docs/releases.md#channels) on the one version line, with what each promises and how to follow one.
- `node packaging/release.mjs version <version>` writes the next version in every file that names the current release. CI installs the C++ SDK archive of every commit with vcpkg and Conan, and `node packaging/candidate.mjs` runs the same test on Windows with the device module.
- `node packaging/release.mjs` makes every release file from one commit. The SDK scripts write to `out/release` in place of `out/sdk`.

### Removed

- The separate SDK prerelease `0.1.0-cpp.1` and its tag `sdk-0.1.0-cpp.1` were withdrawn on the day they were published. Its version sorted above every alpha and beta. If you pinned it, set the vcpkg registry `baseline` to the [commit of this release](docs/distribution.md#start-with-vcpkg) and require `raysynapse/0.1.0-alpha.5` in Conan.

### Fixed

- The C++ SDK archive has the same bytes on Windows and Linux. Its gzip header no longer records the operating system, so the hash in the vcpkg port holds wherever the archive is made.
- `make site` on Windows unpacks the viewer archive with the system `tar`. Under `make` another `tar` came first and stopped the build.
- The hosted [starter](https://georgevibing.github.io/raysynapse/starter/) and [District](https://georgevibing.github.io/raysynapse/district/) pages carry a `licenses/` folder like a [packaged game](examples/starter/README.md). The notices writer also finds a library that CMake was pointed at with `FETCHCONTENT_SOURCE_DIR`.

## [0.1.0-alpha.4](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.4) · 2026-12-20

This is a developer prerelease. See the [changes since alpha 3](https://github.com/georgevibing/raysynapse/compare/v0.1.0-alpha.3...v0.1.0-alpha.4).

- Check [starter settings and feature compatibility](docs/features.md), copy the [opt-in edits](docs/choose.md) and [compare the renderer with other tools](docs/fit.md). The engineering studies retain their existing site addresses.
- Play [Meridian](examples/meridian/README.md), a Blender observatory with a lamp to light, three animated characters and separate stock lighting options on Windows and WebGPU.

### Changed

- [Build once, run everywhere, scale up](AGENTS.md#build-once-run-everywhere-scale-up): a game keeps one build and a baseline that runs on Direct3D 12 and WebGPU, and capable hardware may get richer techniques with an automatic fallback. The [roadmap](docs/roadmap.md#one-build-a-shared-baseline-more-on-capable-hardware) lists the gaps to photorealistic rendering and [qualification](docs/qualification.md#the-shared-release-gate) says how to test a tiered technique.
- The [README](README.md) is now a front page with a fixed outline: what you get, a quick start, features, a gallery and a map of the guides. [Contributor guidance](AGENTS.md#the-readme-is-the-front-page) and a test keep new material in the guides.
- Restore the single-profile starter helper used by Hills. The GPU option check now compares every feature pair with each effect switched off separately.
- Raster setup, frame effects and pipeline calls check the same [option requirements](docs/game-api.md#raster-option-reference) and name the missing setting before changing state.
- WebGPU [packs compatible sheen and specular maps](docs/surfaces.md#glass-cloth-and-brushed-metal) without changing source files or mip levels. Rebuild and restage `engine_stage_lobes` to pick up the new layouts.
- The starter can load a Blender level and switch a lobed model to Low without rebuilding. `Pipeline::hasLobes()` reports the reservation and `Effects::disableLobes` selects plain surfaces for a view.
- The [starter recipe tests](docs/recipes/index.md) exercise all 26 examples in hardware Chromium, including the quality switch. The layered terrain limit check includes bindings for page tables, occlusion and reflections.
- The browser reports unused shadow pages as a console warning so the loading or gameplay loop can continue.
- [Replay a scripted tier change](examples/starter/README.md#replay-tier-changes) in a review build of the starter or District. The game API guide includes logical image costs and indicative GPU timings.
- The starter selects quality tiers without restarting the renderer. `Pipeline::rasterStorage()` reports logical image bytes. Disconnected material checks report the missing JSON dependency even with a stale cache.
- Choose sun cascades at setup with `Quality::sunCascades` and `sunDistance`. Prepared raster profiles now share shadow pages. Stage motion and normal filtering can supply their own defaults. The [compatibility table](docs/game-api.md#raster-option-reference) and `kit-check --options` cover invalid combinations. Offscreen D3D12 HDR now honours the configured clear hint.

- The fog and occlusion checks report parked errors per backend. Starter state snapshots require `rendering.fog` even when disabled.
- WebGPU rejects fog grids that exceed device storage limits at setup, resize or target replacement. D3D12 forgets the old medium on a disabled frame. Both players recheck available HDR on target and HUD-only presents.

- **Compiled asset reader options and custom magics (`v0.1.0-alpha.3` → `v0.1.0-alpha.4`).** `engine::assets::ReadOptions::magic` and `engine::animation::ReadOptions::{signature, meshSignature}` now default to `{}` so standard readers transparently accept both v1 (`SCENE001`/`SKIN0001`) and v2 (`SCENE002`/`SKIN0002`) packs while diagnosing newer versions (`SCENE003+`/`SKIN0003+`) by name. Callers that previously passed `.magic = "SCENE001"` (or `.signature = "SKIN0001"`) to load standard packs should leave the field empty (`{}`) so v2 packs are accepted; callers wrapping a legacy v1 payload under a custom 8-byte signature must set `ReadOptions::formatVersion = 1` (custom signatures default to v2 in both readers and `writePack`/`writeRig`). Path-based loads (`loadScene(path)`, `appendActor(scene, path)`, `Stage::load(..., name)`, and `decodeEnvironment`/`parseLibrary`/`restoreSnapshot` when `sourceName` is supplied) now prefix damaged-file error messages with `<sourceName>: `.

### Added

- Photometric raster can [bounce coloured light](docs/indirect-light.md) from caller-supplied walls and emitters on Windows and WebGPU. The feature is off by default. Try the lamp under District’s screen. Add `wet` to the District options to see the diffuse bounce and screen-space reflections together. Active draws now reject more than 256 potential cell–rectangle pairs. Lower `Effects::indirectGrid` or reduce the list. The [compatibility table](docs/game-api.md#which-features-work-together) lists the newly refused raster and fog combinations.

- [Glass, cloth and brushed metal](docs/surfaces.md#glass-cloth-and-brushed-metal). `render::Material::lobes` adds transmission with volume and absorption, index of refraction, sheen, specular strength and colour, and glTF anisotropy. A photometric raster Pipeline draws them with `Quality::lobes` and `engine_stage_lobes`, on D3D12 and WebGPU from the same shaders. Glass refracts a blurred copy of the opaque scene, drawn after opaque and before blended surfaces, at most an eighth of the view away, and keeps the unrefracted pixel where the lookup leaves the view or lands on a nearer surface. Glass casts no shadow when `1 − transmission × (1 − metallic)` is below 0.5 and a full one otherwise, with no colour. Sheen softens its terminator. Transmission, sheen, specular and anisotropy maps (`MaterialLobes::transmissionMap` and the others) are drawn, six more textures per material with `Quality::lobes`. The forward Device refuses transmission, `ior`, sheen, specular and lobe maps naming the material and the field. The glTF importers, scene packs, sidecars, JSON libraries and the editor carry the factors, and the scene compiler, the rig compiler and the model viewer the maps; a Stage and `render::append` move them with the model's textures. Glass shows the scene behind it at the displayed exposure with automatic exposure, HDR output and the bloom pyramid. The model viewer draws them at Cinematic and the starter at Medium and High when a model uses them. Defaults and `Quality::lobes = false` draw the same pixels as before. Combinations that were not run on hardware, including the atmosphere and ray tracing, throw naming `Quality::lobes`. GPU skinning works: a character posed on the GPU by a Stage can wear glass and sheen, and kit-check compares it with a static copy posed on the CPU. Lobed meshes and glass draw on [textured terrain](docs/terrain.md#layers) in the same pass, in either draw order: the Pipeline binds the scene copy again after each layered run, and a terrain layer with lobes is refused naming the layer and `Material::lobes`. In [volumetric fog](docs/fog.md) glass takes the fog in front of it out of the scene copy, so clear glass shows the fogged scene behind it unchanged instead of adding that fog twice. `Lighting::fogDensity` is taken out the same way. With [ambient occlusion](docs/ambient-occlusion.md) lobed surfaces draw unoccluded beside occluded stock surfaces. `Quality::lobes` with `Quality::screenReflections` throws naming both.
- [Screen-space reflections](docs/reflections.md) in photometric raster pipelines on D3D12 and WebGPU. Set `Quality::screenReflections`, stage `engine_stage_reflections`, and use `Effects::reflections` (0 to 1) with `Effects::screenReflections`: `maxRoughness`, `maxDistance` in metres, `thickness` in metres, `edgeFade` and a `ReflectionQuality` tier. Glossy opaque pixels trace the previous frame's history and blend the hit with the environment or room-probe reflection by confidence, so where nothing is found the old reflection stays; rough surfaces spread four rays over the lobe and read a half-size prefiltered pyramid. Strength 0 draws the same bytes as a pipeline without the pass. Values out of range throw naming the setting, and the atmosphere, a second raster profile, sample cutouts, joint filtering, differential motion or a refined or hard page filter throw naming both. District takes `wet`. With the pass reserved a strength change keeps the temporal history. `Quality::screenReflections` with `Quality::ambientOcclusion` throws naming both until a combined program exists. The starter's levels have a `reflections` switch, off: objects thinner than `thickness` draw a little wider and the far tip of a mirror reflection can jag by a few pixels ([limits](docs/reflections.md#limits)). `kit-check --reflections` measures it on both backends.
- [Build a level in Blender](docs/levels.md) and play it. `node engine/animation/level.mjs level.glb out.level` compiles a glTF scene into a frozen `LEVEL001` file ([format stability](docs/releases.md#compiled-asset-format-stability-0x), golden `tests/fixtures/golden/v1-level.level`): one `SCENE002` model for each mesh, every node that places it (transforms with parents, scale that differs per axis and mirrors), `KHR_lights_punctual` lights kept in lux and candela, cameras with their names, lenses and clip planes, and custom properties as typed flags, numbers, text and number lists. Skinned meshes, invalid spot cones, missing meshes, lights or cameras, more than 4096 point and spot lights and unknown required extensions are refused by name; animated nodes stand still and are named. `engine/stage/level.hpp` reads it onto a Stage (`readLevel`, `Level::build` a few models at a time with rollback on `stage::Full`, `Level::clear`, `lights()` for `Pipeline::setLights`, `sun()`, `camera(i, aspect)`, `find`, `having`). The import support matrix gains a derived **In a level** column. The starter ships `levels/yard.glb` (written by `examples/starter/yard.mjs`) and `"level"` in `game.json`: the player starts at the node with `spawn` = `player`, the level's sun replaces `game.json`'s, its lamps light the yard, **C** cycles its cameras, state JSON reports `level`, and a level save updates the running game on both players while a broken save keeps the last level (`RS-LEVEL-INVALID`, `RS-LEVEL-MISSING`). Recipe [load-a-level](docs/recipes/load-a-level.md). `Stage::spawn` and `move` now draw a copy with a mirroring transform facing the right way, sharing one reversed index set per model, and every mesh instance with a mirroring world transform turns its bitangent, so normal maps on mirrored copies match their twins on D3D12 and WebGPU (unmirrored instances draw the same bytes as before). The guide shows how Blender 5 users set a light's colour and a sun's strength on its Emission node so they export; `examples/starter/review/blender-level.py` exports such a level headless and `blender-level.mjs` checks it.
- **Self-identifying v2 compiled asset formats, backward compatibility and glTF import support matrix** ([Versions and stability](docs/releases.md#compiled-asset-format-stability-0x), [Import support matrix](docs/import-support.md)). Scene packs (`SCENE002`), rig packs (`SKIN0002`), material libraries (`engine.materials.v2`), material snapshots (`engine.material-snapshot.v2`) and baked environment atlases (`RSE2`) now carry a magic signature, format version, required feature bits/names, tool revision and optional additive TLV/`extensions` support. Readers keep loading the previous v1 formats (`SCENE001` including T1 UASTC `Format` 0–10, `SKIN0001`, `engine.materials.v1`, `engine.material-snapshot.v1`, `RSE1`), tested against immutable golden fixtures from `v0.1.0-alpha.3` and `stock-baseline` in `make portable` and CI. Newer versions or unknown required features/extensions fail by name with the file, format version, reader version (`v1..v2`) and rebuild command; truncated and bit-flipped files are fuzzed under Release and Debug runtimes without crashes. Added `tools/import-matrix.test.mjs` and the drift-checked [glTF 2.0 import support matrix](docs/import-support.md) covering 23 synthetic fixtures across emissive textures, `KHR_texture_transform`, KTX2 (ETC1S and UASTC), Meshopt, Draco, WebP, multiple UV sets, sparse accessors, morph targets, skins with 6 and >8 influences, cameras, `KHR_lights_punctual`, `KHR_materials_emissive_strength`, `KHR_materials_clearcoat`, transmission/sheen/anisotropy and unknown required/optional extensions, with viewer (`foreseeLines`) and game (`importModel`) reports in full agreement and nothing dropped silently.
- [Ambient occlusion](docs/ambient-occlusion.md) in photometric pipelines, on D3D12 and WebGPU. `Quality::ambientOcclusion` reserves it and `Effects::ambientOcclusion` sets a radius in metres, a strength and a low, medium or high tier per view. It darkens ambient, environment, probe and bounce light where nearby geometry hides the sky, never the sun, local lights or emission, and corrects bright surfaces for multiple bounces. It is ground-truth ambient occlusion (Jimenez et al. 2016), checked against a double-precision reference on a crease, an open plane and a thin post, and filtered in space and time. Stage `engine_stage_ambient_occlusion`, and add `OCCLUSION` to `engine_stage_material` for surface shaders. Off draws the same pixels as before. The starter and District leave it off, because with temporal history a moving occluder leaves a trail; their guides show the lines that turn it on. Combinations it does not support throw naming both settings. Occlusion is one frame late. A frame on which the renderer restarts motion reuses the last field by world position without blending; a cut draws one frame without it. Environment reflections are darkened with the diffuse light. Bends and surface shaders that move vertices are occluded where they are drawn.
- On the web, `engine_stage_shaders` now copies a host's programs into one folder and preloads it once. A preload per file outgrew the Windows command line.
- Closed the starter agent kit: added the [`pickup`](docs/recipes/pickup.md) recipe (25 compiled recipes total, all 25 running live on Windows hardware and `loading-state` running live while really loading at frame 0 on both Windows and Chromium WebGPU in `examples/starter/recipes.test.mjs`, skipping by name when `./dev doctor` reports a player not ready or failing when `RAYSYNAPSE_REQUIRE_GPU=1`), echoed each capture's `game` block in `./dev shot --json` (`shots[*].game`, bounded under 16 KB), documented UTF-8 state JSON shape (recursively verified against real state including `rendering.fog`), fixed 60 Hz step, default `shot` player and code-linked `walkSpeed` / `arenaLimit` / `Overlay::safeTop..safeBottom` (up to 32 px, deriving `errorY`/`problemY` used by `Overlay::append`) constants in `AGENTS.md`, fixed CommonMark code-span and GFM table-cell handling in site Markdown link rewriting/validation, improved `engine/device/hud.hpp` `checkHud` to name unsynced texture indices and `Stage::sync before setHud`, kept contract-carrying second sentences in `docs/api/`, reported the configured timeout limit in `RS-RUN-TIMEOUT`, and fixed `tools/launcher/launcher.test.mjs` timeout cleanup with bounded `--test-force-exit` Node test runs (`tools/run-tests.mjs`).
- [Volumetric fog and light shafts](docs/fog.md) in photometric pipelines on D3D12 and WebGPU. Set `Quality::fogTile` (pixels per froxel) and fill `Effects::fog` with a medium in metres: global extinction and albedo, a height layer and up to 8 box or sphere volumes. The sun lights it through the sun map, shadow pages or cascades, so a gap in a roof shows a beam; local lights, the ambient and the environment light it too. Surfaces, the sky and transparent surfaces are fogged at their depth before the temporal resolve, bloom and exposure. Stage `engine_stage_fog`. An empty medium draws the same bytes as before. The fog keeps its own history while a game moves `Effects::center` and drops it only on a host cut, a resize, a camera jump, a change of `Fog` or an exposure step (`detail::fogCut`); the frame after a cut takes 8 samples per froxel so its mean is right, and a view holds history buffers only from its second frame without a cut. `Fog::ambientScale` lowers the ambient the fog scatters indoors. The starter has fog in its level table, off by default while beam edges soften in a pan; its state JSON reports `rendering.fog`. District takes `dusk,fog`. `fogTile` with the atmosphere, a second raster profile, sample cutouts, joint filtering or differential motion, and `Effects::fog` with `Lighting::fogDensity` or without `fogTile`, throw naming both settings.
- [Heightfield terrain](docs/terrain.md) in `engine::render`: `render::Terrain` takes a grid of heights in metres or 16-bit codes and an optional RGBA8 weight map, draws it in a quadtree of chunks chosen by a pixel error limit (2 px by default) with skirts between levels, from a fixed pool of chunk slots (26.6 MiB of geometry and at most 256 draws for 1 km at 1 m). `height`, `normal` and `raycast` answer on the drawn triangles; `edit` and `paint` change heights and weights during play and rewrite only the chunks they touch. `TerrainScene` puts it in a Scene and `stage::TerrainModel` on a Stage. The weights reach a surface shader through the vertex colour. Play [Hills](examples/hills/README.md) with `./dev hills`.
- [Textured terrain layers](docs/terrain.md#layers): `Pipeline::setTerrainLayers(material, layers, terrain)` blends up to four ordinary materials (base colour, normal and ORM maps, factors and a tiling in metres) per pixel by the terrain's weight map, which the engine's `terrain_layers` program samples as a texture. Stage it with `engine_stage_terrain_layers`; the stock material shader is unchanged and a pipeline without it draws the same pixels as before. `Pipeline::paintTerrainLayers` sends painted weights. Maps of one kind that differ in size, mip count or format, and material settings the program does not draw, are refused naming the layer. Hills draws grass, rock, path and dry earth from images it generates.
- `Stage::reshape(model, first, vertices)` rewrites a static model's vertices in place and `Stage::show(object, part, visible)` hides one part of a copy.
- Generated [API digest](docs/api/index.md) (`tools/digest.mjs`, 10 modules + index, <= 2,500 lines total) and 24 compiled [starter recipes](docs/recipes/index.md) (each <= 60 lines, compiled on Windows MSVC and Emscripten in `examples/starter/recipes.test.mjs`), shipped offline in `.raysynapse/api/` and `.raysynapse/recipes/` by `./dev new`, `create-raysynapse` and `./dev upgrade` with offline `./dev docs [topic] [--json]` lookup and an updated managed index in `AGENTS.md`. Site builds (`make site`) now also publish `llms.txt`, `llms-full.txt` and plain Markdown (`index.md`) copies with rewritten links alongside every HTML guide. Linux no-GPU software WebGPU (SwiftShader) is parked after losing the device in 3–7 frames (`RS-RUN-SOFTWARE-ADAPTER`, manual `workflow_dispatch` CI job; see `docs/roadmap.md#parked-issues`).
- [Agent-first game tooling](docs/agents.md) in every generated starter project: `./dev check [--windows|--web|--all] [--json]`, `./dev shot --input <script> [--json]` (deterministic JSON input scripts over `host::Key` with named PNG + state JSON captures), `./dev compare <a.png> <b.png> [--out diff.png] [--json]`, upgraded `./dev doctor [--json]` (Node, git, Visual Studio C++, CMake, Ninja, Emscripten, Slang, Playwright/Chromium and GPU), `--json` output across all commands (`new`, `build`, `package`, `serve`, `upgrade`, `list`, default run), `game.schema.json` generated from the importer's validation table, stable `RS-*` problem codes in [docs/errors.md](docs/errors.md), and managed `AGENTS.md` + `CLAUDE.md` instructions updated safely by `./dev upgrade`. `host::Game::state(host::StateWriter&)` lets games expose custom fields in state snapshots at zero cost during ordinary play; `window.game.snapshot()` returns the same state object in the browser.
- Read-only object inspection on `engine::stage::Stage`: `objects()`, `visible()`, `modelOf()`, `modelName()`, `clipName()` and `Stage::ObjectInfo` for generic caller-owned state readback.
- An optional [animation graph](docs/animation-graph.md) in `engine::animation`: parameters, states, 1D and 2D blend spaces that keep clips in step, transitions with exit times, easing and interruption, masked override and additive layers, clip markers, root motion, two-bone IK and look-at. Triggers clear themselves after `Parameter::lasts` seconds (0.25 s by default) or with `Animator::reset`. `Player::drive` shows its pose, so Stage skins it on the CPU or GPU, and player edits on it expire at the next advance as they do for clips. The starter robot now blends Idle into Walk by speed, turns on the spot with a new Turn clip and looks at the camera, described in its own `moves.hpp`. `stage.rig(model)` gives the rig to build a graph from.
- Photometric pipelines can [meter and adapt exposure on the GPU](docs/exposure.md) with `Effects::exposure` and send highlights to an [HDR display](docs/hdr-display.md) with `setOutput`: FP16 scRGB on Windows, an extended `rgba16float` canvas in the browser. Both need `Quality::outputPass` and `engine_stage_output`. Off draws the same pixels as before. The starter adapts on Medium and High and asks for HDR where available; keys 5 and 6 switch them, and `playtest.exe --hdr-probe N` reports the output state on a real display. District adapts to a passing cloud. Ray tracing with `outputPass` is refused by name.
- [Sun shadows over a whole level](docs/sun-shadows.md). `shadows::Options::sunDistance` fits 1 to 4 sun cascades to each view's camera, out to a distance in metres, on D3D12 and WebGPU. Edges hold still as the camera turns and walks, cascades blend and the shadow fades out at the distance. District uses three cascades over its streets, and the starter's Medium and High presets use three and four. `Pipeline::setSunCascades(cascades, metres)` turns them on in one call. Each view keeps its own cascades, a skinned or dynamic caster redraws only the cascades it reaches, and a pool too small for the cascades and lights is rejected when it is set, naming `Quality::shadowPages`. Pages can now be 1024 texels on a side. A pipeline made with both `Quality::alternateRaster` and `Quality::shadowPages` was already refused. The error now names both settings.
- Fewer shadow specks on curved ground under a low sun. Every shadow page filter now compares each sample with the receiver's own depth wherever the receiver's plane falls away from the light. With sun cascades and nested sun pages, a lit slope beside a concave crease no longer shadows its neighbour. Over kit check's 88 views of curved ground, specks fell from 10,567 to 11 with cascades at 1× and from 818,150 to 19,225 with nested pages. Contact shadows stay attached. The penumbra of a caster less than about a texel above the ground narrows by under a texel. The cost is one `abs` and one multiply-add per filter sample. A few specks remain ([limits](docs/sun-shadows.md#limits)). Frames without shadow pages are unchanged. On terrain, kit check's `--terrain` step went from 63 dark deep-lit pixels to 1, and [Hills](examples/hills/README.md) uses the starter's cascades on Medium and High again. Kit check's default run now includes the [`--receiver` step](examples/kit-check/README.md#shadows-on-curved-ground): it fails on contact, leaks, thin casters or a return of the old specks, and reports the 0-speck limit as not met.
- [Compressed textures for every WebGPU device](engine/assets/README.md#compressed-textures-for-every-webgpu-device) and out-of-the-box KTX2 (`KHR_texture_basisu` ETC1S and UASTC) import across the scene compiler, rig compiler, starter model importer and browser model viewer, using pinned Basis Universal `v1_50_0_2` (Apache-2.0, optional `ENGINE_BASIS_TRANSCODER`, default `OFF`). Use `--textures fast` (default during `./dev` live editing) or `--textures compressed` (default in `./dev package`) to store universal UASTC 4×4 blocks that transcode at upload to ASTC 4×4, BC7, ETC2 RGBA8 or RGBA8 (~25% of uncompressed GPU bytes). Inspect the active format and GPU bytes via `Device::textureStats()`, `Pipeline::textureStats()` and `window.game.textures`; force uncompressed fallback with `--uncompressed-textures`, `?textures=uncompressed` or `gpu::Config::forceUncompressedTextures`. Import reports now list per-texture source format, stored format(s), stored bytes and GPU bytes on BC, ASTC and uncompressed devices with totals.
- Play [Signal Crossing](examples/stage-check/README.md#signal-crossing) with `./dev crossing`. Match the rings while the district, suit, rear camera and resolution change together.
- New games offer [automatic resolution and browser touch controls](docs/reach.md). Key 4 compares two [experimental motion filters](docs/lighting-motion.md).
- [Stage reports rejected poses and limits bulk edit bytes](docs/stage-recovery.md). Live model and HUD saves reuse unchanged packs.
- [Load, spawn and remove models while the game runs](docs/stage.md) with `engine::stage::Stage`. Handles move, tint, animate and remove each copy, nothing is sized ahead and a full budget throws an error that names it. Copies of one model draw in one call. 5,000 separately moving copies cost 0.8 ms of main-thread time a frame in Chromium on the test computer.
- [`Pipeline::edit`](engine/device/README.md#edit-a-scene-under-its-pipeline) lets a scene grow under its pipeline on D3D12 and WebGPU. Appended or rewritten vertices, indices, textures, materials and draws are sent without a new pipeline. Shadow pages, temporal history, render targets and the second raster profile are kept. It needs raster rendering with compute bends and live material map overrides disabled.
- [Pose crowds on the GPU](docs/stage.md#pose-crowds-on-the-gpu) with `stage::Stage({}, stage::Skin::gpu)` and `Quality::skinning = stage.skinning()`. Copies still arrive and leave at any time, and shape keys still play.
- [GPU skinning](docs/skinning.md#add-and-remove-actors-while-the-game-runs) now works together with `Pipeline::edit`, with render targets and with a second raster profile. A `render::Skinning` built from the scene alone takes actors with `add` and gives them up with `remove` while a pipeline draws.
- [District](examples/district/README.md), a level that streams city blocks, poses a crowd of 127 robots on the GPU, changes their clothes, shows a live screen in the world and switches quality, on Windows and in the browser. Run `./dev district`. Its scripted walk is a test for both players.
- The starter's web page [picks a quality for the device](docs/devices.md#what-the-page-does-on-any-device). It starts from what the browser reports, goes one step lower when the first seconds are slow and never back up by itself. A box at the top right lets the player choose low, medium or high, and `?quality=` in the address sets it. The Windows program takes `--quality`.
- Touch in the starter. A finger on the left half of the screen moves the character and a tap presses Space. Tried with emulated touch on a desktop only.
- [`Pipeline::compiling()` and `Device::compiling()`](engine/device/webgpu/README.md#browser-startup-and-lifetime) count the render pipelines a browser has not finished compiling. Always zero on Windows.
- [Devices and browsers](docs/devices.md) lists what was run and gives one page of steps to check another device. [District](https://georgevibing.github.io/raysynapse/district/) is hosted with the site, a compressed download of about 0.7 MB.
- [`stage.retexture`](docs/stage.md#change-a-texture-while-the-game-runs) gives a material of a loaded model another image while its copies play.
- [`stage.reserve`](docs/stage.md#keep-room-for-what-comes-later) keeps room for models that load later, so they never move a crowd that is already there.
- A starter game can [play itself for a test](examples/starter/template/README.md#play-it-the-same-way-every-time): override `Game::script`, and run it with `--smoke`, the new `--tour` or `?smoke=` in the browser.
- The starter keeps its models on a stage. Space leaves a copy of the player behind, and a saved model is loaded into the running game without rebuilding the renderer.
- [Saving a file changes the running game](examples/starter/README.md#change-it-while-it-runs). With `./dev` or `./dev --web` running, a saved `game.json`, model or surface shader reaches the screen without a restart, and a C++ edit rebuilds and restarts the game where it was. A save that cannot be used keeps the game as it was and shows the reason in the window.
- `game.json` now also [describes the scene](examples/starter/README.md#change-it-while-it-runs). It holds the sky, the sun, where scenery stands, material values by name and the lines of text on screen. A misspelt setting stops the build and names what belongs there.
- [`game.json`](examples/starter/README.md#use-your-own-model) names the player's model and the clip each action plays. Other models are scenery, so adding one never changes the player. A clip that is missing after a rename stops the build, which lists the clips the file has and keeps the last working game.
- Games and the viewer [import models the same way](engine/animation/README.md#import-a-model-for-play) through `engine/animation/model.mjs` and print the same report. It now reads Draco geometry and WebP images, keeps a texture offset, rotation and scale shared by a material's maps, and keeps the pattern of a glow texture. Material extras that are not drawn are listed. The browser viewer's import report starts with what a game will do with the dropped file.
- A project made with `./dev new` now [stands alone](examples/starter/README.md#the-renderer-is-pinned). `raysynapse.json` pins one renderer commit, `./dev` restores it into the project and `./dev upgrade` moves it. `./dev package` writes `dist/windows/<Name>.exe` with its files, a static `dist/web` folder and an archive of each. `./dev serve` tests the web folder from a subfolder. The Windows program no longer needs the Visual C++ runtime installed and opens without a console window.
- The browser player [checks WebGPU before the large download](examples/starter/README.md#share-it) and tells the player what to do in their browser. It shows download progress and can link to a Windows build.
- [create-raysynapse](packages/create-raysynapse/README.md) creates the same project without a checkout. It is assembled and tested from its packed archive in CI and is not published to npm yet.
- [The unchanged starter](https://georgevibing.github.io/raysynapse/starter/) is hosted with the site. CI builds a new game outside the checkout from the source archive on Windows and for the browser.
- [`make start`](docs/dev.md) opens a menu that builds and plays every example and your own projects. It finds Visual Studio, Emscripten and Slang from any terminal. `make` now lists only everyday commands and `make help-all` shows the rest.
- [Start your own game](examples/starter/README.md) with `./dev new ../my-game`. It creates a project outside the checkout, finds the compilers and runs your `.glb` on Windows or in the browser. Animated models play their clips and blend between walking and resting.
- [Surface shaders can move vertices](docs/shaders.md#move-the-surface) with an optional `materialVertex` function, staged with `engine_stage_material(... VERTEX)`. The camera, sun map, shadow pages and motion vectors all use the moved shape, after skinning. Declare the reach in the new `Material::displacement`, in mesh units like the function, so culling, the sun map and the shadow pages grow by it times the draw's largest scale. While a surface moves, only the shadow pages its padded bounds touch redraw. The starter's key 3 switches from the dissolve to a wobble, set in the new `looks.hpp`. Shaders without the function compile and draw exactly as before.
- [Surface shaders](docs/shaders.md) in the photometric Pipeline. One Slang file changes the surface and its shadows. Select it with `Material::shader` and animate it with `Material::parameters`.
- [Text with your own fonts](docs/text.md) through `engine::text`. Unicode, fallback fonts, kerning, wrapping and alignment in both renderers.
- Selected spot and point lights can [cast shadows in every render target](docs/display.md#cast-spotlight-shadows-in-every-view). Choose soft, compact or hard edges with `Quality::pageFilter`. Try `--pipeline --local-shadows` in Night Shift.
- [Particle Lab](examples/particle-lab/README.md) now saves connected nodes. The CPU sweep accepts [moving and skinned receivers](docs/fx-events.md#move-a-collision-mesh). Subdivide a CPU step with [intermediate poses](docs/fx-events.md#catch-a-rotating-tip). The optional [GPU interaction pass](docs/particle-batch.md) accepts static or moving meshes and up to eight generations of child emission. Rebuild the shader and adapter together. [Lifetime curves](docs/particle-batch.md#change-size-and-colour-over-life) give CPU and GPU draws matching size and colour. [Volume helpers](docs/medium.md) integrate diffuse indirect light and curved rays. [The Last Coal](examples/last-coal/README.md) demonstrates both with grain-driven burning, reflected fire and an [18-second film](examples/last-coal/README.md#record-the-film).
- A [bloom pyramid](docs/finish.md#bloom-pyramid) for moving lights: `Finish::bloomFilter = BloomFilter::pyramid` with `Quality::bloomPyramid`, `Quality::outputPass` and `engine_stage_bloom`. Linear and energy-conserving after Jimenez 2014, it keeps the halo of a light a pixel or more across steady while it moves, scales with exposure and leaves metering and history alone, on D3D12 and WebGPU. `BloomFilter::local` stays the default. The starter uses the pyramid on Medium and High and District uses it for its street. Scripted starter runs can save every frame with `--frames DIR` or `&step`. The starter and District mix it at `bloom = 0.06`, where near-black pixels rise by under 2 codes across the frame.

### Changed

- The import reports now list `KHR_materials_transmission`, `_volume`, `_ior`, `_sheen`, `_specular` and `_anisotropy` as drawn, as "Material lobe (…)", and list as approximated (`material.lobe_texture`) the thickness texture, lobe textures on another UV set or transform than the base colour, and every lobe texture in an animated model. Clearcoat, iridescence and unlit are still approximated. `foresee` in the starter and `engine/animation/model-report.mjs` no longer leave those extensions out.
- A scene pack or rig whose model uses a lobe carries an optional `LOBE` chunk (version 1) in its `SCENE002` extension table ([layout](engine/assets/README.md#material-lobes-the-lobe-chunk)). Packs without lobes are byte for byte the same. A reader without lobes skips the chunk, counts it in `PackInfo::skippedOptionalExtensions` and draws the base material. Version 1 packs never carry lobes. Golden fixtures `v2-lobed.pack` and `v2-lobed.rig` freeze the bytes.
- Material libraries and sidecars carry lobe fields in `engine.materials.v2` and `engine.material-snapshot.v2`; a version 1 document that names one is refused by name.
- The library's brushed finish (`Surface::anisotropy`, `rotation`) stays the stock brush in `Instance.detail.xy` and leaves `Material::lobes` inactive, so it draws the same pixels with and without `Quality::lobes`. glTF `KHR_materials_anisotropy` in a scene pack is a lobe in `Material::lobes`. `Policy::read` no longer reports it as the brush, an apply with the brush at 0 keeps it and a brush above 0 replaces it.
- `Pipeline::present` with no `renderTo` in the batch shows the clear colour and the HUD, for a loading screen, instead of throwing "Render at least one view before present". The [loading-state recipe](docs/recipes/loading-state.md) crashed a game whose pack was still loading on its first frame. It needs the same photometric raster pipeline as render targets.
- A photometric `Pipeline` keeps colour history when only the sun map's footprint moves (`Effects::center` and `extent`). The starter and District moved it with the player every frame, so `Effects::sharesHistory` was false and history restarted on every walking frame (99% of pixels). Other `Effects` changes still restart history. A window frame drawn with `Pipeline::draw` still restarts every render target's history, now stated in [display targets](docs/display.md#draw-several-hdr-views).
- A pipeline or forward Device created without the skinning setup of a scene that is posed on the GPU now throws `std::invalid_argument`. It used to draw the characters standing still. Pass `stage.skinning()` in `Quality::skinning`. A scene you pose with your own `render::Skinning` is checked once you set `scene.poser`.
- In the browser, render pipelines now compile in the background and several at a time. They used to compile one after another while the whole page stood still. In Chromium on the test computer the starter's page stood still for 1.56 s at the start and now for 56 ms at most, and its cover lifts after 0.5 s in place of 1.6 s. Tidal Relay's start pause went from 0.65 s to 0.33 s without a change to its page. A host that waits for `compiling()` to reach zero before drawing gets the full gain, as the starter's page does.
- The starter's web page also stops before the download when the graphics device does not start, not only when WebGPU or the adapter is missing.
- A starter game reads the quality from `host::preset` and overrides `Game::choose` to follow the box in the page. `raster::quality(sky)` uses the preset's shadow map size. Projects created earlier keep their own host files and still build and play at one quality. To adopt the presets, create a new project and move your game rules into its `main.cpp`.
- A new starter project builds `out/windows/player/playtest.exe` in place of `game.exe`. Windows starts its Game Bar for a program called `game.exe`, and on the test computer the window then [stopped for about 12 s](docs/progress.md#start-without-a-twelve-second-pause) in most starts. Projects created earlier keep `game.exe` and the tools still find it. To adopt the new name, add `set_target_properties(game PROPERTIES OUTPUT_NAME playtest)` after `add_executable` in the project's `CMakeLists.txt`.
- Night Shift builds `out/game/player/night-shift.exe` in place of `game.exe` for the same reason. Change the name in your own scripts. Its measurement tool still reads an older player folder that holds `game.exe`. Delete a leftover `game.exe` from the folder after you rebuild.
- A starter project's `host/world.hpp` is built on the stage, and `Game::reload` receives `host::Saved` in place of a `bool`. Projects created earlier keep their own files and still build and play. To adopt it, create a new project and move your game rules into its `main.cpp`. Use `world->play(model, "walk")` in place of `model.play("walk")`, `world->place(model, at, turn)` to position a model and `world->stage.player(model.object)` in place of `model.motion->player`.
- A starter project reads its sun, sky and key list from `game.json`, and scenery stands still where `game.json` puts it. Projects created earlier keep their own files and still build and play. They do not follow saves. To adopt live editing, create a new project and copy your `models/`, `shaders/`, `fonts/` and the game rules from your `main.cpp` into it.
- The alpha of a material's ORM map now [scales its emission](docs/meshes.md#paint-and-texture). Maps with an alpha of 255, and materials without an ORM map, look as before. Set the alpha to 255 in any ORM map of your own that left it at another value on a glowing material.
- A starter project needs `game.json`. Projects created earlier keep choosing the first model by name with their own files. To adopt it, copy `game.json`, `CMakeLists.txt`, `host/world.hpp` and the `play` lines of `main.cpp` from a new project.
- New projects start with `./dev` in place of `node run.mjs`, and `host/web/host.mjs` became `host.js` so that every web host serves it. Projects created earlier keep working with the checkout named in their `"root"`. To adopt the pin, create a new project and copy your `main.cpp`, `models/`, `shaders/` and `fonts/` into it.

## [0.1.0-alpha.3](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.3) · 2026-12-18

Generated with AI from the [changes since alpha 2](https://github.com/georgevibing/raysynapse/compare/v0.1.0-alpha.2...v0.1.0-alpha.3). This is a developer prerelease.

### Build a scene in C++

- [Pocket Cosmos](https://georgevibing.github.io/raysynapse/viewer/?orrery) runs directly from geometry and materials on Windows and WebGPU. Try `make example`, then follow [Draw a planet](docs/drawing.md).
- [MeshBuilder](docs/meshes.md) takes indexed or unindexed triangles, vertex colours, UVs, textures, material sections, parent transforms and reusable geometry. Generate surface frames, pick triangles with a ray and opt into unlit shading or indexed instancing.
- [Primitive shapes](docs/primitives.md) and [paths](docs/paths.md) cover solids, polygon holes, extrusion, sweeps, surfaces, outlines and world-space strokes.

### Explore the viewer and effects

- [Studio](docs/controls.md) adds live presets, display controls, bloom, debug views and camera takes. [Night Line](examples/night-line/README.md) exercises the Blender workflow, lighting, animation and a bending ticket. The viewer can frame animated models, seek and blend actions. Deformed surfaces rebuild normals and tangents.
- Three [offline tools](docs/progress.md#c25-capture-and-import-checks) check Blender export batches, compare lens samples and identify timing spikes.
- [The Last Coal](examples/last-coal/README.md) combines fire, smoke, wind and optional sound. [Particle Lab](examples/particle-lab/README.md) exposes contacts, child events, curves, ribbons and GPU batches. [Lifetime curves](docs/particle-batch.md#change-size-and-colour-over-life) give CPU and GPU draws matching size and colour. [Volume helpers](docs/medium.md) cover scattering and refraction. The world flights have animated previews and a new reel.

### Upgrade and known limits

- Rebuild applications, shaders and bindings together. The C++ scene and material structures changed. Existing packs keep their layout. Instancing defaults to off. Geometry sharing is independent of batching.
- For experiments built against intermediate commits, migrate custom emitters to [runtime v2](docs/fx-runtime.md), [GPU particle configuration](docs/gpu-particles.md) and [grid transport](docs/flow.md). The fire recipe lives in the example.
- The [repository](https://github.com/georgevibing/raysynapse) moved. Update older HTTPS clones with `git remote set-url origin https://github.com/georgevibing/raysynapse.git`.
- [Drawing coverage](docs/drawing.md#coming-from-threejs) lists remaining differences. Studio, effects and batching are experimental. See [the test log](docs/progress.md) for image quality and timing holds. Desktop hardware checks target the RTX 4090. Reference quality is offline only.

## [0.1.0-alpha.2](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.2) · 2026-12-17

### Added

- [Many-light selection (L03)](docs/many-lights.md) for moving spotlights and layered transparency. Opt into separate coverage, tighter spotlight bounds and a second grid for lights near the camera plane.
- [CPU example](examples/light-selection/README.md) with a forced overflow check. Run `make lights`.

- Added three [WebGPU flights](examples/worlds/README.md) with a C++ camera, custom world shaders, guided routes and free flight.
- Added the [site and generated documentation](https://github.com/georgevibing/raysynapse.com), search, a captured reel and the hosted alpha model viewer. The original release files are unchanged.

### Changed

- Rebuild the C++ light producer, shaders and applications together. The packed light data changed. The new options default to off.
- Full tiles check all sources in order. The 512-light fallback still exceeds 16.67 ms on both tested GPU paths. Very dim contributions can round to zero.

[Compare with alpha 1](https://github.com/georgevibing/raysynapse/compare/v0.1.0-alpha.1...v0.1.0-alpha.2)

## [0.1.0-alpha.1](https://github.com/georgevibing/raysynapse/releases/tag/v0.1.0-alpha.1) · 2026-12-17

### Added

- Portable C++23 render core (`engine::render`) covering scene assembly, perspective camera, frustum culling, draw queueing, indexed pass encoding, temporal jitter and history, photometry, light lists, shadow page scheduling, atmosphere and volume helpers and world coordinates and residency (`engine/world/`).
- Default-off modular engine libraries (`engine::assets`, `engine::device` for Windows Direct3D 12 and Emscripten WebGPU with Slang shaders, `engine::animation`, `engine::materials`, `engine::editor` and Windows-only `engine::upscale` with an SDK-free default and no bundled proprietary DLLs).
- Minimal CPU-only example in `examples/first-frame` printing `Opaque draws: 1` without a GPU.
- Standalone native D3D12 and Emscripten WebGPU model viewer in `examples/model-viewer` with a generated MIT hero scene (`example.pack`), local browser `.glb` packing up to 32 MiB, `low`/`standard`/`high` quality profiles, loopback server (`serve.mjs`) and Node tests.
- Developer preview root [`README.md`](README.md), [`Makefile`](Makefile), [`NOTICES.md`](NOTICES.md), [`CONTRIBUTING.md`](CONTRIBUTING.md), [`SECURITY.md`](SECURITY.md) and portable no-GPU CI ([`.github/workflows/ci.yml`](.github/workflows/ci.yml)) guarded to public repositories only.

### Known limitations

- Hardware runs are confirmed only on NVIDIA GeForce RTX 4090 (Windows Direct3D 12 and desktop Chromium WebGPU). Other GPUs, Linux and macOS GPU backends and mobile browsers are unqualified.
- Inline DXR 1.1 ray tracing is Windows-only and hardware-dependent. WebGPU runs the raster path only.
- Experimental lighting, filtering, live material map replacement, GPU visibility culling and Streamline options default to off and may change during alpha.
- No production readiness, cross-GPU stability or cross-backend visual parity is claimed.
