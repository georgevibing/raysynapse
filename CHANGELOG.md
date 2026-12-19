# Changelog

Notable changes to the RaySynapse developer preview are recorded here.

## [Unreleased](https://github.com/georgevibing/raysynapse/compare/v0.1.0-alpha.3...HEAD)

### Added

- [Glass, cloth and brushed metal](docs/meshes.md#glass-cloth-and-brushed-metal). `render::Material::lobes` adds transmission with volume and absorption, index of refraction, sheen, specular strength and colour, and glTF anisotropy. A photometric raster Pipeline draws them with `Quality::lobes` and `engine_stage_lobes`, on D3D12 and WebGPU from the same shaders. Glass refracts a blurred copy of the opaque scene, drawn after opaque and before blended surfaces, and casts no shadow. The glTF importers, scene packs, sidecars, JSON libraries and the editor carry the factors. The model viewer draws them at Cinematic and the starter at Medium and High when a model uses them. Defaults and `Quality::lobes = false` draw the same pixels as before. Combinations that were not run on hardware, including GPU skinning, the atmosphere and ray tracing, throw naming `Quality::lobes`.
- An optional [animation graph](docs/animation-graph.md) in `engine::animation`: parameters, states, 1D and 2D blend spaces that keep clips in step, transitions with exit times, easing and interruption, masked override and additive layers, clip markers, root motion, two-bone IK and look-at. Triggers clear themselves after `Parameter::lasts` seconds (0.25 s by default) or with `Animator::reset`. `Player::drive` shows its pose, so Stage skins it on the CPU or GPU, and player edits on it expire at the next advance as they do for clips. The starter robot now blends Idle into Walk by speed, turns on the spot with a new Turn clip and looks at the camera, described in its own `moves.hpp`. `stage.rig(model)` gives the rig to build a graph from.
- Photometric pipelines can [meter and adapt exposure on the GPU](docs/exposure.md) with `Effects::exposure` and send highlights to an [HDR display](docs/hdr-display.md) with `setOutput`: FP16 scRGB on Windows, an extended `rgba16float` canvas in the browser. Both need `Quality::outputPass` and `engine_stage_output`. Off draws the same pixels as before. The starter adapts on Medium and High and asks for HDR where available; keys 5 and 6 switch them, and `playtest.exe --hdr-probe N` reports the output state on a real display. District adapts to a passing cloud. Ray tracing with `outputPass` is refused by name.
- [Sun shadows over a whole level](docs/sun-shadows.md). `shadows::Options::sunDistance` fits 1 to 4 sun cascades to each view's camera, out to a distance in metres, on D3D12 and WebGPU. Edges hold still as the camera turns and walks, cascades blend and the shadow fades out at the distance. District uses three cascades over its streets, and the starter's Medium and High presets use three and four. `Pipeline::setSunCascades(cascades, metres)` turns them on in one call. Each view keeps its own cascades, a skinned or dynamic caster redraws only the cascades it reaches, and a pool too small for the cascades and lights is rejected when it is set, naming `Quality::shadowPages`. Pages can now be 1024 texels on a side. A pipeline made with both `Quality::alternateRaster` and `Quality::shadowPages` was already refused. The error now names both settings.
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
- [Surface shaders](docs/shaders.md) in the photometric Pipeline. One Slang file changes the surface and its shadows. Select it with `Material::shader` and animate it with `Material::parameters`.
- [Text with your own fonts](docs/text.md) through `engine::text`. Unicode, fallback fonts, kerning, wrapping and alignment in both renderers.
- Selected spot and point lights can [cast shadows in every render target](docs/display.md#cast-spotlight-shadows-in-every-view). Choose soft, compact or hard edges with `Quality::pageFilter`. Try `--pipeline --local-shadows` in Night Shift.
- [Particle Lab](examples/particle-lab/README.md) now saves connected nodes. The CPU sweep accepts [moving and skinned receivers](docs/fx-events.md#move-a-collision-mesh). Subdivide a CPU step with [intermediate poses](docs/fx-events.md#catch-a-rotating-tip). The optional [GPU interaction pass](docs/particle-batch.md) accepts static or moving meshes and up to eight generations of child emission. Rebuild the shader and adapter together. [Lifetime curves](docs/particle-batch.md#change-size-and-colour-over-life) give CPU and GPU draws matching size and colour. [Volume helpers](docs/medium.md) integrate diffuse indirect light and curved rays. [The Last Coal](examples/last-coal/README.md) demonstrates both with grain-driven burning, reflected fire and an [18-second film](examples/last-coal/README.md#record-the-film).

### Changed

- The import reports now list `KHR_materials_transmission`, `_volume`, `_ior`, `_sheen`, `_specular` and `_anisotropy` as drawn, as "Material lobe (…)", and list their textures as approximated (`material.lobe_texture`). Clearcoat, iridescence and unlit are still approximated. `foresee` in the starter and `engine/animation/model-report.mjs` no longer leave those extensions out.
- A scene pack whose model uses a lobe gets a trailing `LOBES001` section after the textures. Packs without lobes are byte for byte the same, and older readers refuse a pack with the section as "Trailing data in asset pack". Rebuild the player with this engine before shipping such a pack.
- Material libraries and sidecars that use a lobe field are written as `engine.materials.v2` and `engine.material-snapshot.v2`. Files without lobe fields stay version 1, and readers take both. Older readers refuse version 2 by name.
- The library's brushed finish (`Surface::anisotropy`, `rotation`) is now stored in `Material::lobes.anisotropy` and `anisotropyRotation`, the same place as glTF anisotropy. It draws the same, with or without `Quality::lobes`. Code that read `Material::lobes` as always neutral after `commit` should read the brush there.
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
- Added the [site and generated documentation](website/README.md), search, a captured reel and the hosted alpha model viewer. The original release files are unchanged.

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
