# Start your own game

Create a small project with your own animated model moving on screen. It includes a sun with shadows, text in several scripts and two custom surface shaders. The same code builds a Windows program and a web page, and one command packages both to share.

[Play the unchanged starter in your browser](https://raysynapse.com/starter/) with desktop Chrome or Edge. It picks a quality for your device and takes touch. See [which devices and browsers were run](../../docs/devices.md).

![A robot on a tiled floor under a blue sky, with a greeting and the key list in the corner. Captured from the Windows player.](starter.png)

Use the [setup instructions](#what-you-need) if this is your first build. Then [choose your features](../../docs/choose.md), [build Meridian](../../docs/meridian.md) or [explore the other examples](../../docs/examples.md). See the [API and pair restrictions](../../docs/game-api.md) for a loop of your own.

## Create and run

From a RaySynapse checkout:

```sh
./dev new ../my-game
cd ../my-game
./dev             # Windows
./dev --web       # Browser, http://127.0.0.1:8080
./dev check --all --json  # Headless verification on both players (AI agent workflow)
./dev package     # dist/windows/MyGame.exe and dist/web/ to share
```

Every generated game also includes `AGENTS.md`, `CLAUDE.md`, `game.schema.json` and structured `--json` commands (`check`, `shot`, `compare`, `doctor`). See [Build a game with an AI agent](../../docs/agents.md) and [Error codes](../../docs/errors.md).

In PowerShell use `./dev.cmd`. The first run downloads a pinned [Slang](https://github.com/shader-slang/slang) compiler and installs the model importer with pnpm. Later runs rebuild only what changed.

New Ninja projects validate every edit to `game.json` and reuse model packs when only scene settings change. The importer records the player model and its ordered actions in `imports/player-key.sha256`. Changing either field rebuilds the model packs so their clip bindings stay current. Existing projects can adopt the `model_game_dep` block and the matching model dependency from [the template](template/CMakeLists.txt). Keep the direct `game.json` dependency on the publish step. Older importers retain the original rebuild behavior.

A robot drives with WASD, or the left stick of a gamepad. Its [animation graph](template/moves.hpp) blends Idle into Walk by speed, plays Turn when it spins on the spot and turns its head toward the camera. See [Drive a character with an animation graph](../../docs/animation-graph.md). Press Space to leave a blue copy of it behind. Press 1, 2 or 3 for the standard, toon and dissolve looks, and 3 again for a wobble that moves the vertices in a [vertex function](../../docs/shaders.md#move-the-surface). Drag, or move the right stick, to [look around](../../docs/game-cameras.md). Press backtick to fly and again to return. Medium and High use the [bloom pyramid](../../docs/finish.md#bloom-pyramid). Press 4 to try the local filter with [coverage bloom and the history guard](../../docs/lighting-motion.md), then 4 again for the pyramid. Press 5 to switch [HDR output](../../docs/hdr-display.md) where the display has it, and 6 to switch [automatic exposure](../../docs/exposure.md), which Medium and High use. [Ambient occlusion](../../docs/ambient-occlusion.md#turn-it-on) is off at every level, because with temporal history a moving occluder leaves a trail. To try it, set `occlusion` at the end of a level in [raster.hpp](template/raster.hpp) and stage its programs as the guide shows. Low keeps `Lighting::exposure`. [Volumetric fog](../../docs/fog.md) is off at every level, because the edges of light shafts still widen while the camera pans. To try a light haze over the distance and the sky, set `fogTile` to 16 for Medium or 8 for High in `raster.hpp`. On Windows `playtest.exe --hdr-probe 300` plays the tour, presses 5 twice and prints what the display accepted.

A new player chooses its initial quality. On Windows, **F5–F8** select Auto, Low, Medium and High. In the browser use the list in the upper right. On a touchscreen steer with the stick and tap Space with your other thumb. See [resolution and touch](../../docs/reach.md) for the exact limits and tests.

For [upscaling](../../docs/upscaling.md), change `GAME_UPSCALING` from `OFF` to `ON` in [CMakeLists.txt](template/CMakeLists.txt) and rebuild with `./dev --web --clean` or, on Windows, `./dev --clean`.
The mode starts at Off and the technique at Automatic; the menus show what actually draws when you change them.
Try Quality, Temporal reconstruction and Off while walking; backtick still enters and leaves free flight.

The robot hums as it drives, pops when it leaves a copy and ticks when its look changes. `sounds.play("copy")` in [main.cpp](template/main.cpp) plays the file of that name from [sounds](template/sounds). [Generate them again](sounds.mjs) or put in your own. A browser is silent until the first click, tap or key press, and the game says so. See [Play sounds](../../docs/sound.md).

Leave `./dev` running while you work. [Saving a file changes the running game](#change-it-while-it-runs).

Without a checkout, the [create-raysynapse](../../packages/create-raysynapse/README.md) package makes the same project. It is not on the npm registry yet. [Build it from a checkout](#check-the-package) to try it.

Change one row in [raster.hpp](template/raster.hpp) to tune a tier. [host/resolution.hpp](template/host/resolution.hpp) has the size of the scene for each tier. The programs of every level are ready at startup, and only the chosen level's history, reflection images and shadow pages are in memory. Medium uses three 1024² pages, High uses four and Low uses the 512² sun map. The quality box and F5–F8 reuse that pipeline. The last picture stays until the new level draws, and a level the device cannot hold leaves the old one in use. With fog requested on any tier, the starter reserves the finest requested grid. Medium and High have [bounce light](../../docs/indirect-light.md), which `bounceLight` in the same file turns off. High also [reflects](../../docs/reflections.md) the scene in glossy surfaces such as the robot’s visor. Disable the optional Enter switch with fog or contact shade. It also turns reflections off. Contact shade and reflections can share a level. Every tier [rebuilds fine detail](../../docs/lighting-motion.md) from earlier frames. `Scale::off` in all rows of a tier in `host/resolution.hpp` turns that off, and `false` after `.01f` in `raster.hpp` turns reflections off.

### Check the combined effects

From the renderer root, make a scratch game with `./dev new ../my-game` and run the tier replay. Use `./dev.cmd` on Windows.

```sh
node examples/starter/review/tier.mjs ../my-game --compose
node examples/starter/review/tier.mjs ../my-game --compose --native --four --screen
```

The first replay temporarily changes High to 67% with contact shade, [reflections](../../docs/reflections.md), fog, glossy paving and glass crates. The second keeps those effects at native resolution with four scene samples and forces the shared reflection path. Each flag can also be used alone after `--compose`. Both runs stage the effects, add `OCCLUSION` to each host material and run `./dev check --all --json` with the normal comparison limits. The replay checks the state of both players and restores the source files.

Open each player’s `state` and `screenshot` paths in the report. Check `rendering.movingMirror` for moving solids and `rendering.glassFallback` for local or sky reflections on glass. Expect `rendering.reflectionTechnique` to name the active technique (`planar` for the mirrored floor and `screen` on fallback or when forced), `reflectionPlane` to be `0` for that floor or `null` otherwise, `reflectionProbe` to be false in this yard and `temporal` to be `shared` or `supersampled`. Here `roughFallback` is true with the mirrored plane. The moving robot keeps `temporalCoverage` at `none`. Check `splitCoverage` for thin strips, `solidFallback` for rods kept in the opaque pass and `recovering` for sampling after a cut. With `TemporalHistory::surface`, a stationary, rigid scene can report `estimated` at one scene sample and `samples` at four when the larger history fits. A missing shader usually means a staging call was skipped. Check `CMakeLists.txt` and rebuild.

When a scene uses [material lobes](../../docs/surfaces.md#glass-cloth-and-brushed-metal), the starter also keeps a copy of the scene for the glass. Every tier draws these materials. For [skin](../../docs/skin.md), Medium and High spread the light in the picture and Low softens the edge of its shadow. Read `rendering.scatterMode` to see which one drew. The optional Enter switch always draws plain materials. A first live import of such a model can still rebuild the renderer.

`./dev check --all --json` compares players with an inclusive allowance of two 8-bit codes per channel and up to 0.5% of pixels outside it. Read `comparison.threshold` and `comparison.differingPixels` in the report. Chromium High has varied by one code even across launches of the same build. Keep raw hashes for repeatability checks. Investigate larger changes before accepting an image.

### Replay tier changes

For a review build of a generated scratch game or District, configure each existing build tree with `-DCMAKE_PROJECT_INCLUDE=<absolute-path-to-examples/starter/review/tiers.cmake>`, then rebuild. Use forward slashes in the absolute path. This replaces the scripted input in smoke runs only. Run these commands from the renderer, adjusting the player paths. District's Windows executable is `district.exe`.

```sh
out/windows/player/playtest.exe --smoke 394 --size 1672x941 --debug
out/windows/player/playtest.exe --smoke 394 --size 1920x1080
node examples/starter/review/tiers.mjs out/web/player
node examples/starter/review/tiers.mjs out/web/player --pixels
```

Run each size without the debug layer for timing. In Chromium set `PLAYWRIGHT_PATH` to Playwright and use a hardware adapter with timestamp queries. Run the separate `--pixels` pass for canvas readback. The Windows `--frames <folder>` switch records the corresponding PNGs. The Windows negative control uses `RS_REBUILD_ON_SWITCH=1` in the starter to force shader reload on each switch. Unset it after testing.

Allow for first use even with the profiles ready. At tick 120 in District the first switch took 16.9 and 19.2 ms on D3D12 and 11.5 and 12.8 ms in Chromium at the two sizes above on a shared RTX 4090. Later switches usually took 3–4 ms and 7–9 ms respectively. Measure the first change separately on your own content.

Each `tier` line gives frame, level (0 Low, 1 Medium, 2 High), change flag, width, height, elapsed and GPU milliseconds, then logical bytes for window, histories, sun, pages and targets. Browser lines append the interval between consecutive scripted frames. Frames 0–359 run Low, High and Medium for 120 frames each. Frames 360–390 repeat the three choices through a camera turn. Frame 391 must report a retained profile and continue drawing. Check all transition frames against 33 ms on Windows and 50 ms in Chromium. The [cost table](../../docs/game-api.md#prepared-tier-costs) describes the scope of the measurements. Remove the test hook with `-U CMAKE_PROJECT_INCLUDE` and rebuild before ordinary play or capture.

## Change it while it runs

With `./dev` or `./dev --web` running, edit the project and save. Nothing else is needed.

1. Open `game.json` and change `"light": [3.4, 3.1, 2.7]` under `scene.sun` to `[4.5, 2.2, 1.2]`. Save. The sun turns orange in the running game.
2. Add `"materials": { "robot.glb": { "Shell": { "colour": [0.1, 0.6, 0.9] } } }`. Save. The robot's shell turns blue.
3. Export a changed model over `models/robot.glb`. Its mesh, textures and clips are replaced while the robot stays where you drove it.
4. Edit `shaders/toon.slang`, save and press 2 to see it.
5. Change a line of `main.cpp`. The game builds and restarts at the same position.

`./dev` prints one line for each save, for example `Updated game.json. On screen 0.4 s after the save.`

| Saved file | What happens | Windows | Chromium |
|---|---|---|---|
| `game.json` | Apply the new values in place | 0.1–0.3 s | 0.1–0.3 s |
| A model | Import a changed model or add and remove a small prop | 0.1 s | 0.1 s |
| `.slang` | Recompile a surface shader and reload it | 1.5–4.5 s | 0.9–2.7 s |
| A sound | Play the new version from its next start | not timed | 0.1 s |
| C++ or a font | Rebuild, restart and restore the saved game state | 6.3–8.3 s | 9.2–11.0 s |

These are save-to-screen observations on an RTX 4090, rounded to tenths of a second, and indicative: the GPU and CPU were shared. The `.slang` row is from `review/live.mjs`, two runs on Windows and one in Chromium ([test log](../../docs/progress.md#draw-glass-cloth-and-brushed-metal)); the sound row is from [one run on an Apple M5](../../docs/progress.md#see-and-fix-sounds); the others are from [one 23-save check](../../docs/progress.md#game-developer-interface-review) per player. Larger scenes take longer. The first live model or JSON edit warms an import cache. Later HUD saves check file metadata and reuse unchanged packs. A model save hashes that file again, even if its length and timestamp match. Changed packs and the scene list are installed together. Packaging still uses the normal build. The packaged game has no editor.

**When a save is wrong** the game keeps running with what it had and shows the reason in yellow. Try it. Rename the Walk action in Blender, or put a typing mistake into `game.json`. The message names the file and what to change. Save a good version and it clears.

**What stays.** Position, heading, the chosen look and the clock survive every kind of save, including the restart. The fly camera returns to the player after a restart. Press Space, then save a shader or add a different model. The blue copy stays in place and the player keeps animating. Replacing the player's own model with changed pack contents restarts its animation and removes its copies. The [reload regression](review/README.md) checks these transitions without a graphics device.

**How it works.** `./dev` watches the project folder. On model and JSON saves, new projects run the same importer and action checks that the build uses, without reconfiguring CMake. Shader edits and earlier projects use the build targets. It then writes a short command file that the running game reads, described in [host/live.hpp](template/host/live.hpp). The game answers once the frame with the change is on screen, which is where the printed time ends. In the browser the page fetches the changed files into the running program. A page that opens or reloads later first fetches every file that changed since the game was last built as a whole, so it shows the same game as the tab beside it. A model you removed since then is not among them. `Game::reload` in [main.cpp](template/main.cpp) decides what a reload does in your game. It is told whether values, models or shaders were saved. The same idea drives [reloading a scene in the viewer](../../docs/playback.md#reload-a-running-scene).

A packaged game has no watcher and no command file. Start the program yourself and it never looks for one.

To repeat the live check, run this from the checkout, then again with `--web`. It creates a project, performs 23 saves including deliberate mistakes and fails when a save ends another way or takes more than 2 s to reach the screen. The browser run needs Playwright. Set `STARTER_PLAYWRIGHT` to its folder if it is installed elsewhere.

```sh
node examples/starter/review/live.mjs ../live-check
```

## Share it

Keep your own files outside `dist/windows`, `dist/web` and the generated ZIPs. Packaging replaces those outputs. If the command reports a previous backup, recover or move it first. Keep browser runtime files next to `index.html`. The starter packages top-level files and checks literal script and asset references. Test any dynamic URLs yourself from a subdirectory.

`./dev package` builds both players and writes four things into `dist/`.

| Output | Use |
| --- | --- |
| `dist/windows/` | `MyGame.exe` with its `shaders/` and `content/` folders |
| `dist/MyGame-windows.zip` | The same folder in one file. Players unpack it and start the program |
| `dist/web/` | A static web page. Upload the contents to a web host |
| `dist/MyGame-web.zip` | The same files with `index.html` at the top |

For a large build, run `./dev package --windows` and extract the ZIP into an empty folder. Compare its contents with `dist/windows/` under the game's name. Both targets build the archive in 1 MiB blocks and retain one directory record per file. Use a ZIP64 reader for members, offsets or directory counts beyond classic ZIP limits. Allow disk space for the staged folder and archive alongside the previous pair. A failed write leaves the previous pair in place.

The Windows program carries the C++ runtime and opens without a console window. A computer with Windows 10 or 11 and a Direct3D 12 graphics card needs nothing installed. Packaging stops if the program would need a DLL that Windows does not include.

The project keeps the starter code and asset credits in `RAYSYNAPSE.md`. Every package holds a `licenses/` folder. `NOTICES.txt` in it lists what is built into the game. Beside it are the licence texts of the RaySynapse renderer, GLM, stb_truetype, stb_vorbis and dr_mp3, of Emscripten and its WebGPU port in the web package, and any licence file from your `fonts/` folder. The texts come from the renderer and the local build, including SDK versions that keep Dawn and its bindings in separate directories. When one is not found, `./dev package` names it after the list of outputs, and `NOTICES.txt` gives its address instead. Add your own notices for models, fonts and code you bring.

A package is written only when it is complete. The web package needs every file its page loads, which is `host.js`, `support.js`, `game.js`, `game.wasm` and `game.data` for the template. If one is missing, the command names it and the file that loads it, and `dist/` keeps the last package, folder and zip together. To recover, build the player again and package once more.

For optional signed runtime files in a finished Windows game, follow [the packaging instructions](../../docs/upscaling.md#package-a-finished-windows-game); `./dev package --windows --upscale-runtime DIR` copies verified files into `vendor/<provider>/` and creates their lock automatically. The starter template does not wire vendor runtimes by default: enable `RAYSYNAPSE_ENABLE_STREAMLINE` or `RAYSYNAPSE_ENABLE_FSR_SIGNED` in a source build's `CMakeLists.txt` and pass those folders in `Config::vendorUpscaling` (for example in `host/windows.cpp`).

### Compressed textures

You do nothing by default:

- **During development (`./dev` and `./dev --web`)**, the importer uses `--textures fast` (uncompressed RGBA8/sRGB8) so model and texture saves stay under 2 s and default builds run offline.
- **When packaging (`./dev package`)**, the starter builds with `--textures compressed`, storing universal UASTC 4×4 textures (about 25% of uncompressed GPU bytes for 4×4-aligned maps). Every device transcodes once to its native format: BC7 on Windows D3D12 and desktop WebGPU, ASTC 4×4 on Apple Silicon and mobile WebGPU, or RGBA8 fallback on ETC2-only devices (because 4 bpp ETC2 misses mip-1+ quality gates) and adapters without block compression.
- **Inspect or override.** In the browser, read `window.game.textures` (`uploaded`, `preferred`, `fallbackReason`, `gpuBytes`, `sourceBytes`, `compressedCount`, `transcodedCount`, `forcedUncompressed` — check `compressedCount > 0` and `gpuBytes` to verify compression). On Windows, `--smoke` prints the same summary line (`textures uploaded=... preferred=... gpuBytes=... compressed=...`). To force uncompressed RGBA8 for comparison or troubleshooting, pass `--uncompressed-textures` on Windows or append `?textures=uncompressed` to the browser URL.
- **KTX2 models.** GLBs that use or require `KHR_texture_basisu` (Basis ETC1S or UASTC) import out of the box with no extra flags, and both the build and the browser viewer print matching per-texture source format, stored format and BC/ASTC/uncompressed GPU byte totals. See [Compressed textures for every WebGPU device](../../raysynapse/assets/README.md#compressed-textures-for-every-webgpu-device) for quality guarantees and limits.

```sh
./dev build --web          # Add --clean if the file stays missing
./dev package --web
```

Try the web folder with `./dev serve`. It serves `dist/web` from a subfolder with only basic file types, like a plain web host. Then upload it. The rules for a host are short.

| Rule | Why |
| --- | --- |
| HTTPS | Browsers turn WebGPU off on plain `http://` pages. The page then says it needs a secure address |
| Any folder | Every file loads by relative address |
| Usual types for `.html` and `.js` | With `.wasm` as `application/wasm` the program starts sooner. With any other type it still starts |
| No extra headers | The game uses one thread and needs no cross-origin isolation |
| Parts of files, with `GAME_STREAM_MODELS` | [Detailed models and large images](../../docs/virtual-geometry.md#read-the-detail-while-you-play) then load in pieces from `content/models/`. A host that only sends whole files works too, with one long download |
| Compression if offered | 9.8 MB becomes 2.3 MB with gzip for the unchanged starter |

This was checked in Chromium from a subfolder of a plain local server, with `.wasm` sent as `application/octet-stream`, and on GitHub Pages, where [the starter above](https://raysynapse.com/starter/) is hosted. Other hosts and game portals follow the same rules but were not tried.

A browser without WebGPU gets an explanation before anything large downloads. It names what to do in that browser. Add `"download": "https://…"` to `raysynapse.json` to show a link to your Windows build there.

The page [starts with a quality that fits the device](../../docs/devices.md#what-the-page-does-on-any-device), draws a smaller scene or a lower preset when frames keep coming late and lets the player choose in a box at the top right. On a touch screen a finger on the left half moves the character and a tap presses Space. It ran in Chromium, Edge and Firefox on one Windows computer, and touch was emulated. [Devices and browsers](../../docs/devices.md) has the list and the steps to check another device.

## The renderer is pinned

`raysynapse.json` in the game names one exact RaySynapse commit.

```json
{
  "title": "My game",
  "renderer": {
    "repository": "https://github.com/georgevibing/raysynapse.git",
    "revision": "0123456789abcdef0123456789abcdef01234567"
  }
}
```

Commit this file with the game. Someone who clones only the game runs `./dev`. It fetches that commit into `.raysynapse/` inside the game folder and builds with it, whatever has happened to RaySynapse since. git checks the download against the commit name. Without git the commit is downloaded from GitHub as an archive.

```sh
./dev upgrade            # Move the pin to the newest RaySynapse
./dev upgrade <name>     # Or to a tag, branch or commit
./dev doctor             # Show the renderer and tools in use
```

An upgrade is the only thing that changes the pin. It fetches the new renderer first, then rewrites `raysynapse.json`, lists the template files that changed and prints the command that goes back. Your own files are never edited. Build and play before you commit the new pin. Earlier renderers stay in `.raysynapse/` so that going back is quick. The folder holds about 270 MB after the first build. Delete it whenever you like. `./dev` restores what the pin needs.

`./dev new` also writes `raysynapse.local.json`, which points the game at the checkout that created it. That file is not committed and applies to your computer only. Builds then use your checkout, including uncommitted changes. Before you share a build, run `./dev package --pinned` to build with the committed pin, as a teammate would. A pin must be a commit that exists in the repository it names, so push the renderer commit first if you work on RaySynapse itself.

Projects created before the pin stored a path as `"root"` and start with `node run.mjs`. They keep working with the checkout they name. To move one over, create a new project and copy your `main.cpp`, `models/`, `shaders/` and `fonts/` into it.

## Use your own model

Put your model in `models/` and name it in `game.json`. It can be a `.glb`, `.gltf`, `.vrm`, `.fbx`, `.obj`, `.stl`, `.ply` or `.usdz` file, with its pictures beside it or in `models/textures/`. [What each format keeps](../../docs/import-support.md). A source such as `hero.fbx` beside `hero.glb` is ignored. That file says which model you play and which clip each action uses.

```json
{
  "player": {
    "model": "hero.glb",
    "actions": { "idle": "Breathe", "walk": "Stride" }
  }
}
```

Run `./dev` again. The build prints what it did.

```text
models/hero.glb imported, 9 draws, plays Breathe, Stride, Wave
models/hero.glb: The player. idle plays Breathe, walk plays Stride
```

- Every other model in `models/` is scenery. Adding `barrel.glb` never changes the player, whatever its name.
- Clip names are the action names from Blender, matched exactly. To add an action, add a line such as `"jump": "Hop"`, ask for it in [main.cpp](template/main.cpp) and add `jump` to `GAME_ACTIONS` in [CMakeLists.txt](template/CMakeLists.txt).
- Glass, velvet and brushed metal exported from Blender (`KHR_materials_transmission`, `_volume`, `_ior`, `_sheen`, `_specular`, `_anisotropy`) draw at Medium and High when a model uses them. Saving the first such model while the game runs restarts the renderer once, like a shader save: 0.4 and 2.9 s in two Windows runs and 0.1 s in Chromium on an RTX 4090 (indicative), against the 2 s live-edit budget. After that, every shader save also builds the glass programs again. Shader saves take the time in the table above, with or without them ([test log](../../docs/progress.md#draw-glass-cloth-and-brushed-metal)). Low draws plain surfaces. Their maps on the first UV set draw; a map on another UV set, with a texture transform, or a thickness map is listed by the build and not drawn. See [glass, cloth and brushed metal](../../docs/surfaces.md#glass-cloth-and-brushed-metal).
- A player with no animation needs `"actions": {}`. It hops instead of walking, whatever `GAME_ACTIONS` lists.
- `turn` is optional. The sample lists `"turn": "Turn"`, so a model without a turning clip stops the build. Remove that line and the player turns on the spot with its idle clip. A model without the robot's `Torso` and `HeadJoint` joints skips the head turn. Change the joint names in [moves.hpp](template/moves.hpp).

The player's clips are chosen by the graph in [moves.hpp](template/moves.hpp). Add a state there, for example a one-shot `{"jump", clip("jump"), {}, "", "", false}` with a transition on a trigger, and call `trigger("jump")` from the game. Without a graph, play actions directly:

```cpp
world->play(model, jumping ? "jump" : speed > 0 ? "walk" : "idle"); // Blends for 0.2 s when the action changes.
```

`world->stage.player(model.object)` is an [raysynapse::animation::Player](../../raysynapse/animation/README.md). Use it to layer clips, aim a bone, reach for a target or play a clip once.

## Use your own level

The project ships `levels/yard.glb`, which [yard.mjs](yard.mjs) wrote, and `"level": "yard.glb"` in `game.json`. Lay out your own in Blender with linked duplicates (Alt+D), lights and cameras, give an empty the custom property `spawn` = `player`, and export it into `levels/` with **Custom Properties**, **Cameras** and **Punctual Lights** ticked and Lighting Mode **Unitless**. In Blender 5 set each light's colour, and the sun's strength, on its Emission node in the Shader Editor, or it exports white. The build prints what the level holds:

```text
levels/yard.glb imported as a level: 5 models, 21 placements, 6 lights, 2 cameras
levels/yard.glb: Crate: 8 placements, 1 draw each
```

The player starts at the spawn point. Saving the level while `./dev` runs updates the game and keeps the player where it is. A save that cannot be used keeps the last level and shows the reason (`RS-LEVEL-INVALID`). The level's sun replaces the sun in `game.json`. Press C to look through its cameras. [Build a level in Blender](../../docs/levels.md) has the full export settings, light units and limits. Without `"level"` the game shows the tiled ground.

## Add and remove models during play

The sample keeps its models on a [stage](../../docs/stage.md), which loads, copies, moves, recolours and removes models while the game runs. Nothing is sized ahead. Space in the sample is these lines of [main.cpp](template/main.cpp).

```cpp
const auto& player = world->models.front();
const auto copy = world->stage.spawn(player.model, world->placed(player, behind, heading)); // Another robot.
(void)world->stage.tint(copy, vec3(.5f, .75f, 1)); // Blue. {1, 1, 1} is the model as made.
// Later:
(void)world->stage.remove(copy);
```

`world->stage.load(bytes)` takes a model file your game reads at any time, for example for the next level. A handle to something already removed is refused and nothing breaks. See [the stage guide](../../docs/stage.md) for every call, the budgets and what it costs.

### When a clip is renamed

If the next export renames `Stride` to `Pace`, the build stops and names both sides.

```text
models/hero.glb was not imported. models/hero.glb has no clip named "Stride" for the action "walk".
Its clips are "Breathe", "Pace", "Wave".
Fix the action name in Blender and export again, or change "player.actions" in game.json.
```

The game you built last still runs with the old model. Fix either side and run `./dev` again. The same happens when `game.json` names a file that is not in `models/`. The message lists the files that are.

### When an action is mistyped

`GAME_ACTIONS` in `CMakeLists.txt` lists the actions `main.cpp` plays on the player. The template plays `idle` and `walk`.

```cmake
set(GAME_ACTIONS idle walk)
```

An animated player needs each of them under `player.actions`. With `"walkk": "Walk"` in `game.json` the clip exists, so the import passes. The build then stops before it installs anything.

```text
game.json cannot be used. The game plays "walk" on robot.glb, but "player.actions" in game.json has only "idle", "walkk".
"walkk" looks like a typing mistake. Rename it to "walk".
The actions the game needs are listed as GAME_ACTIONS in CMakeLists.txt. Change that list together with main.cpp.
The last working player was kept.
```

Correct the name and run `./dev build`, or save `game.json` while `./dev` runs. The running game shows the same message in yellow and keeps what it had. `game.json` can hold more actions than the list. An action `main.cpp` plays that is in neither place is not checked by the build and still stops the game with a message that names it, so keep the list in step with the code. A project created before this list has none in its `CMakeLists.txt` and is not checked. Add the `set(GAME_ACTIONS …)` and `list(JOIN …)` lines and the `--actions` argument from the [template](template/CMakeLists.txt) to get the check.

### What an export can contain

The importer reads ordinary Blender exports as they are.

| In the file | In the game |
| --- | --- |
| Skeletons, shape keys and moving objects with actions | Played. The build prints the clip names |
| A character without actions | Stands in its rest pose |
| A Mapping node, or a texture offset, rotation or scale, shared by the textures of a material | Kept. It is moved into the UVs |
| Different mappings on the colour, normal and roughness textures of one material | The build stops and asks for one Mapping node |
| A glow (emission) texture | Its pattern is kept and glows in one colour. With several colours the build says they were averaged |
| A glow or occlusion texture on another UV map than the rest | Skipped with a note |
| Occlusion in its own image | Packed with roughness and metalness |
| Draco or Meshopt compression | Read |
| PNG, JPEG and WebP textures | Read |
| KTX2 textures | Read out of the box (`KHR_texture_basisu` ETC1S and UASTC) |
| Clear coat, iridescence and similar material extras, lights, cameras | Not shown. The build lists them. Glass, sheen, specular and anisotropy draw at Medium and High, see above |
| More than eight bones on one vertex, or another animation the game cannot play | The model stands still and the build says why |
| Mirrored transforms, points and lines, damaged files | The build stops. The message names the file and the fix |

The [model viewer](../model-viewer/README.md#check-a-model-for-a-game) uses the same importer and prints the same lines, so a model can be checked before it goes into a game.

## Resize and recover

[The starter HUD](template/host/hud.hpp) draws the labels from `game.json`, supplies fallback fonts and shows reload or animation errors. Run the game, move with WASD, then try 2, 3 and 1 while narrowing the window. Portrait mode puts movement and material controls on separate lines. Below a 3:5 aspect ratio the camera widens its vertical field so the turning character stays visible. Wait for the Japanese, Chinese and Korean greetings to check the second font. Very small windows and unusually wide poses can still crop content.

Use `./dev build` or `./dev build --web` to check a replacement without launching. The build hashes the GLBs, imports changed models under the build folder and waits for the full set before installing it. A rejected import leaves the last successful player usable. Correct the named GLB or move it outside `models/`, then run again. A successful export without a usable clip can still replace motion with a static pose. Check the printed clip names.

If an edit does not show up after restoring files from an archive or a backup, their dates are older than the last build. Run `./dev build --clean`.

If the Windows window stops for several seconds right after it opens, look at the program's file name. Windows starts its Game Bar for a program called `game.exe`. On the test computer the window then stopped for about 12 s in every second start, with any renderer. Under another name the same file never did. New projects build `out/windows/player/playtest.exe` for this reason and `./dev package` names the program after your game. In a project made earlier, add `set_target_properties(game PROPERTIES OUTPUT_NAME playtest)` after `add_executable` in `CMakeLists.txt`. Do not call a game "Game". See the [measurements](../../docs/progress.md#start-without-a-twelve-second-pause).

Run one build at a time per output directory. `./dev` does this for you while it follows your saves. A second `./dev` in the same project and for the same player would build into the same folder, so stop the first one before starting it. This protects against rejected imports. It does not provide crash-safe deployment.

## What you need

| Player | Install |
| --- | --- |
| Windows | Node.js 24, git and Visual Studio 2022 or newer with **Desktop development with C++**. It includes CMake and Ninja |
| Browser | Node.js 24, git, CMake 3.28, Ninja and Emscripten 7.0.5. Open it in desktop Chrome or Edge with WebGPU. See [what was run](../../docs/devices.md) |

`./dev` finds Visual Studio on its own, so any terminal works. It finds Emscripten when `EMSDK` names its folder, or when an `emsdk` folder sits in your home folder. If something is missing it prints the install step. `./dev doctor` lists everything it found.

## Link an installed C++ SDK

The starter normally builds the pinned renderer from source. For a direct CMake build with an installed SDK, enable `RAYSYNAPSE_USE_PACKAGE` in a separate build directory. This leaves `./dev` and `./dev package` on their usual settings. For a standalone application with no checkout or asset tools, see [the first draw](../installed/README.md).

Install the SDK with `device`, `stage` and `text`. Building the SDK from source for this example requires `RAYSYNAPSE_BUILD_DEVICE`, `RAYSYNAPSE_BUILD_ASSETS`, `RAYSYNAPSE_BUILD_ANIMATION` and `RAYSYNAPSE_BUILD_TEXT` enabled. Keep the matching renderer checkout for the model importer and publisher. Run `pnpm install --frozen-lockfile` there and put `slangc` on PATH for the game's custom materials. Stock shaders come from the SDK.

Run from the generated game in a developer PowerShell with Ninja. Set `$tools` to the checkout reported by `./dev.cmd doctor --json` and `$sdk` to the Windows installation. If dependencies are in a different prefix, append it to the path list with a semicolon.

```powershell
$tools = 'C:/src/raysynapse'
$sdk = 'C:/sdk/windows'
cmake -S . -B out/sdk-win -G Ninja -DCMAKE_BUILD_TYPE=Release -DRAYSYNAPSE_USE_PACKAGE=ON "-DRAYSYNAPSE_ROOT=$tools" "-DCMAKE_PREFIX_PATH=$sdk" -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL
cmake --build out/sdk-win
./out/sdk-win/player/playtest.exe
```

The game opens with the same controllable robot. Match the Release MSVC runtime to the SDK and its dependencies. Use `MultiThreadedDLL` for `/MD` (the default with vcpkg `x64-windows`), or `MultiThreaded` for `/MT`. A build using `/MD` needs the matching Visual C++ runtime on the player's machine. If linking reports a runtime mismatch, correct the setting and start in a fresh build directory.

For WebGPU activate Emscripten and select an SDK built for that toolchain. Keep `$tools` set as above. The local server uses Python 3.

```powershell
$wasm = 'C:/sdk/wasm'
emcmake cmake -S . -B out/sdk-web -G Ninja -DCMAKE_BUILD_TYPE=Release -DRAYSYNAPSE_USE_PACKAGE=ON "-DRAYSYNAPSE_ROOT=$tools" "-DCMAKE_FIND_ROOT_PATH=$wasm"
cmake --build out/sdk-web
python -m http.server 8080 --bind 127.0.0.1 --directory out/sdk-web/player
```

Open [the local game](http://127.0.0.1:8080/) in a WebGPU browser. Both commands use fast textures. To use `-DGAME_TEXTURES=compressed`, run `node raysynapse/assets/basis.mjs --fetch` in the renderer checkout and install an SDK built with `RAYSYNAPSE_BASIS_TRANSCODER=ON`. The game checks the installed device at configure time. If support is missing, install that SDK or reconfigure with `-DGAME_TEXTURES=fast`.

## Files

[template/main.cpp](template/main.cpp) is the game and [actions.hpp](template/actions.hpp) names its controls. Window and loading code sits in [template/host](template/host). `dev`, `dev.cmd` and [dev.mjs](template/dev.mjs) start the tools. `dev.mjs` only restores the pinned renderer and hands over to [run.mjs](run.mjs) inside it, so the build and package steps always match the renderer in use.

See [surface shaders](../../docs/shaders.md), [text](../../docs/text.md) and [drawing meshes from code](../../docs/meshes.md) for the next step. [author.mjs](author.mjs) generates the sample robot.

## Run the launcher after a clone

On macOS or Linux, `./dev` can answer `Permission denied` in a game that was cloned. This happens when the game was first committed on Windows, where git records `dev` as an ordinary file with mode 100644. Run `sh ./dev` or `node dev.mjs` to carry on. To fix it for everyone who clones the game, run this once on any system, Windows included, and push the commit.

```sh
git update-index --chmod=+x dev
git commit -m "Make dev executable"
```

## Check the package

`create-raysynapse` creates the same project without a checkout and pins the commit it was assembled from.

```sh
node packages/create-raysynapse/build.mjs out/create-raysynapse --pack
cd ..
npm exec --package=./raysynapse/out/create-raysynapse/create-raysynapse-0.1.0-alpha.14.tgz -- create-raysynapse my-game
```

Assemble it from a commit that is on the public repository. A game cannot fetch a pin that exists only on your computer.

Choose a fresh or empty directory. Inside a checkout, use a subdirectory of `out/`. To refresh an existing assembly, repeat the command including `--pack`. It verifies the files against `.raysynapse-assembly.json`, builds the new package beside them and replaces the old one only after packing succeeds. The receipt stays out of the npm archive.

If you changed a file or have an older folder without a receipt, keep it and choose a new directory. The archive includes the MIT license and template credits. Each generated project carries them in `RAYSYNAPSE.md`.

## Limits

The template has no physics. [Add it](../../docs/physics.md) with two lines of CMake. Clips play in place, so export walks without forward movement. Animated vertices are computed on the CPU each frame. For a crowd [let the stage pose them on the GPU](../../docs/stage.md#pose-crowds-on-the-gpu). Live editing replaces whole models. A saved shader rebuilds the renderer, which took about 0.25 s here. A new shader name still needs `CMakeLists.txt` and `Quality::shaders`, which is a restart. The browser player needs WebGPU. Touch was tested with emulated fingers. Real phones and tablets remain unverified. The Windows package has no installer, icon or code signature, so Windows may ask before the first start.
